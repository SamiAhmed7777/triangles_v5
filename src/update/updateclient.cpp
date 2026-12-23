#include "updateclient.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonValue>
#include <QUrl>

#include <cstdio>
#include <filesystem>
#if !defined(Q_OS_WIN)
#include <fcntl.h>
#endif

#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace update {

namespace {

bool syncFileHandle(QFile &f)
{
    if (!f.flush())
        return false;
#if defined(Q_OS_WIN)
    // QFile::handle() is not a reliable Win32 HANDLE for FlushFileBuffers;
    // reopen the written file by path and flush that handle.
    const QString native = QDir::toNativeSeparators(f.fileName());
    HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    return ::fsync(f.handle()) == 0;
#endif
}

bool atomicReplace(const QString &src, const QString &dst)
{
#if defined(Q_OS_WIN)
    return MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(src).utf16()),
                       reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(dst).utf16()),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return ::rename(QFile::encodeName(src).constData(), QFile::encodeName(dst).constData()) == 0;
#endif
}

bool copyFileDurable(const QString &src, const QString &dst, QString *err)
{
    QFile in(src);
    if (!in.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("read %1: %2").arg(src, in.errorString());
        return false;
    }
    QFile out(dst);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("write %1: %2").arg(dst, out.errorString());
        return false;
    }
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(256 * 1024);
        if (chunk.isEmpty() && in.error() != QFileDevice::NoError) {
            if (err) *err = QStringLiteral("read %1: %2").arg(src, in.errorString());
            return false;
        }
        if (out.write(chunk) != chunk.size()) {
            if (err) *err = QStringLiteral("write %1: %2").arg(dst, out.errorString());
            return false;
        }
    }
    if (!syncFileHandle(out)) {
        if (err) *err = QStringLiteral("sync %1").arg(dst);
        return false;
    }
    return true;
}

bool parseProgressLine(const QByteArray &line, quint64 *received, quint64 *total)
{
    const QList<QByteArray> parts = line.trimmed().split(' ');
    if (parts.size() == 3 && parts[0] == "progress") {
        bool ok1 = false, ok2 = false;
        const quint64 r = parts[1].toULongLong(&ok1);
        const quint64 t = parts[2].toULongLong(&ok2);
        if (ok1 && ok2) {
            *received = r;
            *total = t;
            return true;
        }
    }
    return false;
}

} // namespace

UpdateManager::Config UpdateManager::defaultConfig(const QString &profileDir,
                                                   const QString &appDir,
                                                   const QString &installedVersion)
{
    Config c;
    c.profileDir = profileDir;
    c.appDir = appDir;
    c.installed = installedVersion;
    c.platform = currentPlatform();
    c.package = productionPackageForPlatform(c.platform);
    c.trustRoot = QDir(appDir).filePath(QStringLiteral("trust/triangles_v5-update-root.json"));
    c.metadataUrl = QStringLiteral("https://updates.cryptographic-triangles.org/triangles_v5/metadata/");
    c.targetsUrl = QStringLiteral("https://updates.cryptographic-triangles.org/triangles_v5/targets/");
    return c;
}

UpdateManager::UpdateManager(const Config &cfg, QObject *parent)
    : QObject(parent), m_cfg(cfg)
{
    m_statePath = QDir(cfg.profileDir).filePath(QStringLiteral("updates/state.json"));
    m_stagingDir = QDir(cfg.profileDir).filePath(QStringLiteral("updates/staging"));
    m_datastoreDir = QDir(cfg.profileDir).filePath(QStringLiteral("updates/tuf"));
}

UpdateManager::~UpdateManager()
{
    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->kill();
        m_proc->waitForFinished(2000);
        delete m_proc;
        m_proc = nullptr;
    }
}

QString UpdateManager::statePath() const { return m_statePath; }
QString UpdateManager::stagingDir() const { return m_stagingDir; }

QString UpdateManager::backupPath(const QString &exePath)
{
    return exePath + QStringLiteral(".bak");
}

QString UpdateManager::backupDigestPath(const QString &backupPath)
{
    return backupPath + QStringLiteral(".sha256");
}

QString UpdateManager::verifierPath() const
{
    // LOCAL TRUST BOUNDARY: production packaging must make appDir writable
    // only by the administrator/package manager. The native helper is not
    // independently authenticated; anyone able to modify appDir can already
    // replace the wallet itself. TUF protects the network update path, not a
    // previously compromised local installation. A future signed-package
    // format may additionally pin the helper SHA256 in the wallet package.
    if (!m_cfg.verifierPath.isEmpty())
        return m_cfg.verifierPath;
#if defined(TRIANGLES_UPDATE_INSECURE_TESTING)
    // Test/ops override; honoured only when the test target explicitly opts
    // in, so a release binary cannot be redirected to an arbitrary helper.
    const QString env = qEnvironmentVariable("TRIANGLES_UPDATE_VERIFIER");
    if (!env.isEmpty())
        return env;
#endif
#if defined(Q_OS_WIN)
    return QDir(m_cfg.appDir).filePath(QStringLiteral("tri-update-verifier.exe"));
#else
    return QDir(m_cfg.appDir).filePath(QStringLiteral("tri-update-verifier"));
#endif
}

bool UpdateManager::repositorySchemeAllowed(const QString &metadataUrl, const QString &targetsUrl,
                                            bool allowInsecure, QString *err)
{
    const QString metaScheme = QUrl(metadataUrl).scheme().toLower();
    const QString targetsScheme = QUrl(targetsUrl).scheme().toLower();
    auto ok = [allowInsecure](const QString &scheme) {
        // https is the production transport; file:// is permitted only
        // for explicitly opted-in local synthetic fixtures. All other
        // schemes (http, ftp, ...) are refused in every build mode.
        return scheme == QStringLiteral("https") ||
               (allowInsecure && scheme == QStringLiteral("file"));
    };
    if (!ok(metaScheme) || !ok(targetsScheme)) {
        if (err) *err = QStringLiteral("refusing non-https update repository");
        return false;
    }
    return true;
}

QString UpdateManager::effectiveHighWater() const
{
    const QString installed = m_cfg.installed;
    if (m_highWater.isEmpty())
        return installed;
    Version hw, inst;
    if (!parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), m_highWater, hw))
        return installed;
    if (!parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), installed, inst))
        return m_highWater;
    return (inst > hw) ? installed : m_highWater;
}

bool UpdateManager::loadState(QString *err)
{
    m_corrupt = false;
    m_haveRelease = false;
    m_release = Release{};
    QFile f(m_statePath);
    if (!f.exists())
        return true;
    if (!f.open(QIODevice::ReadOnly)) {
        m_corrupt = true;
        if (err) *err = QStringLiteral("update state is unreadable: %1").arg(f.errorString());
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        m_corrupt = true;
        if (err) *err = QStringLiteral("update state is unreadable");
        return false;
    }
    const QJsonObject o = doc.object();
    if (o.value(QStringLiteral("product")).toString() != QStringLiteral("triangles_v5")) {
        m_corrupt = true;
        if (err) *err = QStringLiteral("update state belongs to another product");
        return false;
    }
    const QJsonValue versionValue = o.value(QStringLiteral("highest_verified_version"));
    if (!versionValue.isString()) {
        m_corrupt = true;
        if (err) *err = QStringLiteral("update state has a missing or invalid high-water mark");
        return false;
    }
    const QString hw = versionValue.toString();
    if (!hw.isEmpty()) {
        Version v;
        if (!parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), hw, v)) {
            m_corrupt = true;
            if (err) *err = QStringLiteral("update state has a malformed high-water mark");
            return false;
        }
        m_highWater = hw;
    }
    const QJsonValue skippedValue = o.value(QStringLiteral("skipped_version"));
    if (!skippedValue.isUndefined() && !skippedValue.isString()) {
        m_corrupt = true;
        if (err) *err = QStringLiteral("update state has an invalid skipped version");
        return false;
    }
    const QString skipped = skippedValue.toString();
    if (!skipped.isEmpty()) {
        Version v;
        if (!parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), skipped, v)) {
            m_corrupt = true;
            if (err) *err = QStringLiteral("update state has a malformed skipped version");
            return false;
        }
    }
    m_skipped = skipped;
    m_lastCheck = (quint64)o.value(QStringLiteral("last_check_epoch")).toDouble();
    m_background = o.value(QStringLiteral("background_download")).toBool(false);
    // The install-on-restart preference is honored only when the build opted
    // into the independently-reviewed restart-install gate. A stale true in the
    // state file is clamped to false on gate-off builds (defense in depth: the
    // compiled gate is the sole authority, never the persisted value alone).
    m_installOnRestart = o.value(QStringLiteral("install_on_restart")).toBool(false) && allowRestartInstall();
    // The pending release is revalidated field by field; a malformed entry is
    // not fatal to the rest of the state, it simply leaves nothing pending.
    if (o.contains(QStringLiteral("pending_release"))) {
        const QJsonValue pendingValue = o.value(QStringLiteral("pending_release"));
        Release rel;
        if (pendingValue.isObject() && releaseFromJson(pendingValue.toObject(), &rel, nullptr)
            && releaseMatchesConfig(rel, nullptr)) {
            m_release = rel;
            m_haveRelease = true;
        }
    }
    return true;
}

bool UpdateManager::writeStateDurable(const QJsonObject &obj, QString *err)
{
    const QFileInfo fi(m_statePath);
    QDir dir(fi.absolutePath());
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) {
        if (err) *err = QStringLiteral("create update state dir failed");
        return false;
    }
    const QString tmp = m_statePath + QStringLiteral(".tmp.%1").arg(QCoreApplication::applicationPid());
    QFile::remove(tmp);
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("create update state temp: %1").arg(f.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size()) {
        if (err) *err = QStringLiteral("write update state: %1").arg(f.errorString());
        f.close();
        QFile::remove(tmp);
        return false;
    }
    if (!syncFileHandle(f)) {
        if (err) *err = QStringLiteral("sync update state failed");
        f.close();
        QFile::remove(tmp);
        return false;
    }
    f.close();
    // MoveFileExW already replaces the destination. Keep the old state if replacement fails.
    if (!atomicReplace(tmp, m_statePath)) {
        QFile::remove(tmp);
        if (err) *err = QStringLiteral("replace update state failed");
        return false;
    }
#if !defined(Q_OS_WIN)
    // fsync the parent directory so the rename itself is durable; a failure
    // here must block staging (same contract as the file sync above).
    {
        const QByteArray dirPath = QFile::encodeName(dir.absolutePath());
        const int fd = ::open(dirPath.constData(), O_RDONLY);
        if (fd < 0) {
            if (err) *err = QStringLiteral("open update state dir for sync failed");
            return false;
        }
        const bool synced = ::fsync(fd) == 0;
        ::close(fd);
        if (!synced) {
            if (err) *err = QStringLiteral("sync update state dir failed");
            return false;
        }
    }
#endif
    return true;
}

QJsonObject UpdateManager::releaseToJson(const Release &rel)
{
    QJsonObject obj;
    obj.insert("product", rel.product);
    obj.insert("channel", rel.channel);
    obj.insert("platform", rel.platform);
    obj.insert("package", rel.package);
    obj.insert("version", rel.versionString);
    obj.insert("target_name", rel.targetName);
    obj.insert("sha256", rel.sha256);
    obj.insert("length", static_cast<double>(rel.length));
    return obj;
}

bool UpdateManager::releaseFromJson(const QJsonObject &obj, Release *out, QString *err)
{
    auto fail = [&err](const QString &why) {
        if (err)
            *err = why;
        return false;
    };
    auto field = [](const QJsonObject &o, const char *key, QString *dst) {
        const QJsonValue value = o.value(QLatin1String(key));
        if (!value.isString() || value.toString().isEmpty())
            return false;
        *dst = value.toString();
        return true;
    };

    Release rel;
    if (!field(obj, "product", &rel.product) || !field(obj, "channel", &rel.channel)
        || !field(obj, "platform", &rel.platform) || !field(obj, "package", &rel.package)
        || !field(obj, "version", &rel.versionString)
        || !field(obj, "target_name", &rel.targetName) || !field(obj, "sha256", &rel.sha256))
        return fail(QStringLiteral("persisted release is missing or malformed a required field"));

    // The state file is a cache, not authority: re-derive every field instead
    // of trusting what was written.
    const int components = componentsForProduct(rel.product);
    if (components <= 0)
        return fail(QStringLiteral("persisted release names an unknown product"));
    if (!parseVersion(components, rel.versionString, rel.version))
        return fail(QStringLiteral("persisted release version does not parse"));
    if (!isHex64(rel.sha256))
        return fail(QStringLiteral("persisted release sha256 is not a 64-character hex digest"));
    // target_name is joined onto the staging directory, so it must stay a
    // single safe component — a traversal segment would escape that directory.
    if (rel.targetName == QLatin1String(".") || rel.targetName == QLatin1String("..")
        || rel.targetName.contains(QLatin1Char('/'))
        || rel.targetName.contains(QLatin1Char('\\'))
        || QFileInfo(rel.targetName).fileName() != rel.targetName)
        return fail(QStringLiteral("persisted release target name is not a single path component"));

    const QJsonValue lengthValue = obj.value(QStringLiteral("length"));
    if (!lengthValue.isDouble())
        return fail(QStringLiteral("persisted release length is missing or not a number"));
    bool lengthOk = false;
    const quint64 length = lengthValue.toVariant().toULongLong(&lengthOk);
    if (!lengthOk || lengthValue.toDouble() < 0.0)
        return fail(QStringLiteral("persisted release length is not a non-negative integer"));
    // A length of 0 or beyond the size cap can never describe a real target,
    // so it must not be able to authorize one. This is the same bound the
    // verifier enforces on --length, and the same bound the Rust twin
    // (tri7) applies when it loads a persisted release.
    if (length == 0 || length > kMaxTargetBytes)
        return fail(QStringLiteral("persisted release length is outside the allowed range"));
    rel.length = length;

    if (out)
        *out = rel;
    return true;
}

bool UpdateManager::saveState(QString *err)
{
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable; refusing to overwrite");
        return false;
    }
    QJsonObject o;
    o.insert(QStringLiteral("product"), QStringLiteral("triangles_v5"));
    o.insert(QStringLiteral("highest_verified_version"), m_highWater);
    o.insert(QStringLiteral("skipped_version"), m_skipped);
    o.insert(QStringLiteral("last_check_epoch"), (double)QDateTime::currentSecsSinceEpoch());
    o.insert(QStringLiteral("background_download"), m_background);
    // Persist the actual preference. On gate-off builds m_installOnRestart is
    // always false (setInstallOnRestart refuses to enable it and loadState
    // clamps any stale value), so production state keeps writing false.
    o.insert(QStringLiteral("install_on_restart"), m_installOnRestart);
    // The pending release is part of the durable record: a restart lands in a
    // fresh process that must be able to finish the install from state alone.
    if (m_haveRelease)
        o.insert(QStringLiteral("pending_release"), releaseToJson(m_release));
    else
        o.remove(QStringLiteral("pending_release"));
    return writeStateDurable(o, err);
}

bool UpdateManager::setSkippedVersion(const QString &version, QString *err)
{
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable");
        return false;
    }
    if (!version.isEmpty()) {
        Version parsed;
        if (!parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), version, parsed, err))
            return false;
    }
    const QString previous = m_skipped;
    m_skipped = version;
    if (saveState(err))
        return true;
    m_skipped = previous;
    return false;
}

bool UpdateManager::setBackgroundDownload(bool enabled, QString *err)
{
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable");
        return false;
    }
    const bool previous = m_background;
    m_background = enabled;
    if (saveState(err))
        return true;
    m_background = previous;
    return false;
}

bool UpdateManager::setInstallOnRestart(bool enabled, QString *err)
{
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable");
        return false;
    }
    if (enabled && !allowRestartInstall()) {
        if (err)
            *err = QStringLiteral(
                "install-on-restart is disabled until signing, packaging and clean-shutdown "
                "behavior are independently reviewed and validated");
        return false;
    }
    const bool previous = m_installOnRestart;
    m_installOnRestart = enabled;
    if (saveState(err))
        return true;
    m_installOnRestart = previous;
    return false;
}

QStringList UpdateManager::baseArgs() const
{
    return {
        QStringLiteral("--trust-root"), m_cfg.trustRoot,
        QStringLiteral("--metadata-url"), m_cfg.metadataUrl,
        QStringLiteral("--targets-url"), m_cfg.targetsUrl,
        QStringLiteral("--datastore"), m_datastoreDir
    };
}

bool UpdateManager::runVerifier(const QStringList &args, QJsonObject *out, QString *err,
                                const std::function<void(quint64, quint64)> &progress)
{
    const QString vp = verifierPath();
    if (!QFileInfo::exists(vp)) {
        if (err) *err = QStringLiteral("update verifier helper is not installed");
        return false;
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::SeparateChannels);
    QByteArray errBuf;
    auto drain = [&]() {
        errBuf += proc.readAllStandardError();
        int idx;
        while ((idx = errBuf.indexOf('\n')) >= 0) {
            const QByteArray line = errBuf.left(idx);
            errBuf.remove(0, idx + 1);
            quint64 r = 0, t = 0;
            if (progress && parseProgressLine(line, &r, &t))
                progress(r, t);
        }
    };
    proc.start(vp, args);
    if (!proc.waitForStarted(5000)) {
        if (err) *err = QStringLiteral("start update verifier: %1").arg(proc.errorString());
        return false;
    }
    QElapsedTimer timer;
    timer.start();
    while (proc.state() != QProcess::NotRunning && timer.elapsed() < 120000) {
        proc.waitForFinished(50);
        drain();
    }
    if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished(2000);
        if (err) *err = QStringLiteral("update verifier timed out");
        return false;
    }
    drain();
    const QByteArray outBytes = proc.readAllStandardOutput();
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(outBytes, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (err) *err = QStringLiteral("update verifier returned malformed output");
        return false;
    }
    const QJsonObject obj = doc.object();
    if (proc.exitCode() != 0 || !obj.value(QStringLiteral("ok")).toBool(false)) {
        const QString msg = obj.value(QStringLiteral("error")).toString(
            QStringLiteral("update verification failed"));
        if (err) *err = msg;
        return false;
    }
    if (out) *out = obj;
    return true;
}

bool UpdateManager::checkForUpdates(Release *out, bool *available, QString *err)
{
    if (available) *available = false;
    if (isDownloading()) {
        if (err) *err = QStringLiteral("an update download is already in progress");
        return false;
    }
    // A failed refresh must not leave the previous offer usable.
    m_haveRelease = false;
    m_release = Release{};
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable; refusing managed updates");
        return false;
    }
    if (m_cfg.trustRoot.isEmpty() || !QFileInfo::exists(m_cfg.trustRoot)) {
        if (err) *err = QStringLiteral(
            "managed updates unavailable: no trusted update root installed in this build");
        return false;
    }
    if (m_cfg.platform.isEmpty() || m_cfg.package.isEmpty()) {
        if (err) *err = QStringLiteral("managed updates unavailable: unsupported platform or package");
        return false;
    }
    if (m_cfg.metadataUrl.isEmpty() || m_cfg.targetsUrl.isEmpty()) {
        if (err) *err = QStringLiteral("managed updates unavailable: no update repository configured");
        return false;
    }
    if (!repositorySchemeAllowed(m_cfg.metadataUrl, m_cfg.targetsUrl, allowInsecureUpdateConfig(), err))
        return false;
    QStringList args = {QStringLiteral("check")};
    args << baseArgs();
    args << QStringLiteral("--product") << QStringLiteral("triangles_v5")
         << QStringLiteral("--channel") << QStringLiteral("stable")
         << QStringLiteral("--platform") << (m_cfg.platform.isEmpty() ? currentPlatform() : m_cfg.platform)
         << QStringLiteral("--package") << m_cfg.package
         << QStringLiteral("--installed") << m_cfg.installed
         << QStringLiteral("--high-water") << effectiveHighWater();
    QJsonObject obj;
    if (!runVerifier(args, &obj, err))
        return false;
    if (!obj.value(QStringLiteral("available")).toBool(false)) {
        m_lastCheck = (quint64)QDateTime::currentSecsSinceEpoch();
        QString ignored;
        saveState(&ignored);
        if (available) *available = false;
        return true;
    }
    const QJsonObject t = obj.value(QStringLiteral("target")).toObject();
    TargetCustom custom;
    QJsonObject customObj;
    customObj.insert(QStringLiteral("schema"), 1);
    customObj.insert(QStringLiteral("product"), t.value(QStringLiteral("product")).toString());
    customObj.insert(QStringLiteral("channel"), t.value(QStringLiteral("channel")).toString());
    customObj.insert(QStringLiteral("version"), t.value(QStringLiteral("version")).toString());
    customObj.insert(QStringLiteral("platform"), t.value(QStringLiteral("platform")).toString());
    customObj.insert(QStringLiteral("package"), t.value(QStringLiteral("package")).toString());
    if (!parseCustom(customObj, custom, err))
        return false;
    const quint64 length = (quint64)t.value(QStringLiteral("length")).toDouble();
    const QString sha = t.value(QStringLiteral("sha256")).toString().toLower();
    LocalPolicy local;
    local.product = QStringLiteral("triangles_v5");
    local.channel = QStringLiteral("stable");
    local.platform = m_cfg.platform.isEmpty() ? currentPlatform() : m_cfg.platform;
    local.package = m_cfg.package;
    local.installed = m_cfg.installed;
    local.highWater = effectiveHighWater();
    if (!checkTargetMetadata(local, custom, length, sha, err))
        return false;

    Release rel;
    parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), custom.version, rel.version);
    rel.versionString = custom.version;
    rel.targetName = t.value(QStringLiteral("target_name")).toString();
    rel.sha256 = sha;
    rel.product = custom.product;
    rel.channel = custom.channel;
    rel.platform = custom.platform;
    rel.package = custom.package;
    rel.length = length;
    if (!releaseMatchesConfig(rel, err))
        return false;

    if (!m_skipped.isEmpty() && m_skipped == rel.versionString) {
        // A skipped release must not survive as pending: a restart would
        // otherwise install what the user just hid.
        m_lastCheck = (quint64)QDateTime::currentSecsSinceEpoch();
        m_release = Release{};
        m_haveRelease = false;
        if (!saveState(err))
            return false;
        if (out) *out = Release{};
        if (available) *available = false;
        return true;
    }

    // Durable high-water mark AND pending release BEFORE any staging. One
    // save persists both, so a restart can finish the install from state
    // alone; a failed save blocks the update and restores both.
    const QString prevHighWater = m_highWater;
    const bool prevHaveRelease = m_haveRelease;
    const Release prevRelease = m_release;
    Version currentHw;
    const bool haveHw = parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), effectiveHighWater(), currentHw);
    m_release = rel;
    m_haveRelease = true;
    if (!haveHw || rel.version > currentHw)
        m_highWater = custom.version;
    if (!saveState(err)) {
        m_highWater = prevHighWater;
        m_haveRelease = prevHaveRelease;
        m_release = prevRelease;
        return false;
    }
    m_lastCheck = (quint64)QDateTime::currentSecsSinceEpoch();
    if (out) *out = rel;
    if (available) *available = true;
    return true;
}

bool UpdateManager::releaseMatchesConfig(const Release &rel, QString *err) const
{
    const LocalPolicy local{QStringLiteral("triangles_v5"), QStringLiteral("stable"),
                            m_cfg.platform, m_cfg.package, m_cfg.installed, effectiveHighWater()};
    const TargetCustom custom{1, rel.product, rel.channel, rel.versionString,
                              rel.platform, rel.package};
    if (rel.version.canonical() != rel.versionString) {
        if (err) *err = QStringLiteral("release version fields disagree");
        return false;
    }
    return checkTargetMetadata(local, custom, rel.length, rel.sha256, err)
        && checkPackageTargetName(rel.platform, rel.package, rel.versionString, rel.targetName,
                                  allowInsecureUpdateConfig(), err);
}

bool UpdateManager::requireReadyForStaging(const Release &rel, QString *err) const
{
    if (m_corrupt) {
        if (err) *err = QStringLiteral("update state is unreadable; refusing to stage");
        return false;
    }
    if (!m_haveRelease || m_release.targetName != rel.targetName || m_release.sha256 != rel.sha256) {
        if (err) *err = QStringLiteral("no authenticated release is staged for this target");
        return false;
    }
    if (releaseToJson(rel) != releaseToJson(m_release)) {
        if (err) *err = QStringLiteral("release metadata differs from the authenticated offer");
        return false;
    }
    if (!releaseMatchesConfig(rel, err))
        return false;
    Version hw;
    if (m_highWater.isEmpty() || !parseVersion(componentsForProduct(QStringLiteral("triangles_v5")), m_highWater, hw)) {
        if (err) *err = QStringLiteral("high-water mark is not durably recorded; refusing to stage");
        return false;
    }
    if (rel.version < hw) {
        if (err) *err = QStringLiteral("target is below the durable high-water mark");
        return false;
    }
    if (!m_skipped.isEmpty() && rel.versionString == m_skipped) {
        if (err) *err = QStringLiteral("target version was skipped by the user");
        return false;
    }
    return true;
}

bool UpdateManager::verifyStagedFile(const QString &path, const Release &rel, QString *err) const
{
    QFile f(path);
    if (!f.exists()) {
        if (err) *err = QStringLiteral("staged payload is missing");
        return false;
    }
    if ((quint64)f.size() != rel.length) {
        if (err) *err = QStringLiteral("staged payload length mismatch");
        return false;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("open staged payload: %1").arg(f.errorString());
        return false;
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) {
        if (err) *err = QStringLiteral("hash staged payload failed");
        return false;
    }
    if (QString::fromLatin1(h.result().toHex()) != rel.sha256.toLower()) {
        if (err) *err = QStringLiteral("staged payload SHA256 mismatch");
        return false;
    }
    return true;
}

bool UpdateManager::downloadUpdate(const Release &rel, QString *stagedPath, QString *err,
                                   const std::function<void(quint64, quint64)> &progress)
{
    if (!repositorySchemeAllowed(m_cfg.metadataUrl, m_cfg.targetsUrl, allowInsecureUpdateConfig(), err))
        return false;
    if (!requireReadyForStaging(rel, err))
        return false;
    if (!QDir().mkpath(m_stagingDir)) {
        if (err) *err = QStringLiteral("create staging dir failed");
        return false;
    }
#if !defined(Q_OS_WIN)
    if (!QFile::setPermissions(m_stagingDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ExeOwner)) {
        if (err) *err = QStringLiteral("set staging dir permissions failed");
        return false;
    }
#endif
    QStringList args = {QStringLiteral("download")};
    args << baseArgs()
         << QStringLiteral("--product") << rel.product
         << QStringLiteral("--channel") << rel.channel
         << QStringLiteral("--platform") << rel.platform
         << QStringLiteral("--package") << rel.package
         << QStringLiteral("--version") << rel.versionString
         << QStringLiteral("--target-name") << rel.targetName
         << QStringLiteral("--length") << QString::number(rel.length)
         << QStringLiteral("--sha256") << rel.sha256
         << QStringLiteral("--staging") << m_stagingDir;
    QJsonObject obj;
    if (!runVerifier(args, &obj, err, progress)) {
        // No failed partial payload is retained.
        QDir(m_stagingDir).remove(rel.targetName);
        QDir(m_stagingDir).remove(QStringLiteral(".%1.part").arg(rel.targetName));
        return false;
    }
    const QString path = obj.value(QStringLiteral("path")).toString();
    if (path.isEmpty()) {
        if (err) *err = QStringLiteral("update verifier returned no staged path");
        return false;
    }
    if (!verifyStagedFile(path, rel, err)) {
        QFile::remove(path);
        return false;
    }
    if (stagedPath) *stagedPath = path;
    return true;
}

void UpdateManager::startDownload(const Release &rel)
{
    if (isDownloading()) {
        emit downloadFinished(false, QStringLiteral("a download is already running"));
        return;
    }
    QString err;
    if (!repositorySchemeAllowed(m_cfg.metadataUrl, m_cfg.targetsUrl, allowInsecureUpdateConfig(), &err)) {
        emit downloadFinished(false, err);
        return;
    }
    if (!requireReadyForStaging(rel, &err)) {
        emit downloadFinished(false, err);
        return;
    }
    if (!QDir().mkpath(m_stagingDir)) {
        emit downloadFinished(false, QStringLiteral("create staging dir failed"));
        return;
    }
#if !defined(Q_OS_WIN)
    if (!QFile::setPermissions(m_stagingDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ExeOwner)) {
        emit downloadFinished(false, QStringLiteral("set staging dir permissions failed"));
        return;
    }
#endif
    QStringList args = {QStringLiteral("download")};
    args << baseArgs()
         << QStringLiteral("--product") << rel.product
         << QStringLiteral("--channel") << rel.channel
         << QStringLiteral("--platform") << rel.platform
         << QStringLiteral("--package") << rel.package
         << QStringLiteral("--version") << rel.versionString
         << QStringLiteral("--target-name") << rel.targetName
         << QStringLiteral("--length") << QString::number(rel.length)
         << QStringLiteral("--sha256") << rel.sha256
         << QStringLiteral("--staging") << m_stagingDir;
    m_stderrBuf.clear();
    m_pendingPath.clear();
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !m_proc)
            return;
        const QString message = m_proc->errorString();
        m_proc->disconnect(this);
        m_proc->deleteLater();
        m_proc = nullptr;
        emit downloadFinished(false, message);
    });
    connect(m_proc, &QProcess::readyReadStandardError, this, [this]() {
        m_stderrBuf += m_proc->readAllStandardError();
        int idx;
        while ((idx = m_stderrBuf.indexOf('\n')) >= 0) {
            const QByteArray line = m_stderrBuf.left(idx);
            m_stderrBuf.remove(0, idx + 1);
            quint64 r = 0, t = 0;
            if (parseProgressLine(line, &r, &t))
                emit downloadProgress(r, t);
        }
    });
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, rel](int code, QProcess::ExitStatus status) {
        m_stderrBuf += m_proc->readAllStandardError();
        const QByteArray outBytes = m_proc->readAllStandardOutput();
        m_proc->deleteLater();
        m_proc = nullptr;
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(outBytes, &pe);
        if (status != QProcess::NormalExit || code != 0 || pe.error != QJsonParseError::NoError ||
            !doc.isObject() || !doc.object().value(QStringLiteral("ok")).toBool(false)) {
            const QString msg = doc.isObject()
                ? doc.object().value(QStringLiteral("error")).toString(
                      QStringLiteral("update verification failed"))
                : QStringLiteral("update verifier returned malformed output");
            QDir(m_stagingDir).remove(rel.targetName);
            QDir(m_stagingDir).remove(QStringLiteral(".%1.part").arg(rel.targetName));
            emit downloadFinished(false, msg);
            return;
        }
        const QString path = doc.object().value(QStringLiteral("path")).toString();
        QString err;
        if (path.isEmpty() || !verifyStagedFile(path, rel, &err)) {
            if (!path.isEmpty())
                QFile::remove(path);
            emit downloadFinished(false, err.isEmpty() ? QStringLiteral("staged payload missing") : err);
            return;
        }
        emit downloadFinished(true, path);
    });
    m_proc->start(verifierPath(), args);
}

bool UpdateManager::canInstall(const SafetyStateProvider &state, QString *err) const
{
    if (!state) {
        if (err) *err = QStringLiteral("wallet safety-state provider is missing — update deferred");
        return false;
    }
    const SafetyState current = state();
    if (current.broadcastBusy) {
        if (err) *err = QStringLiteral("a send/broadcast is in flight — update deferred");
        return false;
    }
    if (current.stakingTransition) {
        if (err) *err = QStringLiteral("staking transition in progress — update deferred");
        return false;
    }
    if (current.walletWriting) {
        if (err) *err = QStringLiteral("wallet write in progress — update deferred");
        return false;
    }
    if (current.dbShuttingDown) {
        if (err) *err = QStringLiteral("database shutdown in progress — update deferred");
        return false;
    }
    return true;
}

static bool sameRunningApplication(const QString &exePath)
{
    const QFileInfo a(exePath);
    const QFileInfo b(QCoreApplication::applicationFilePath());
    const QString ca = a.canonicalFilePath();
    const QString cb = b.canonicalFilePath();
    // Canonicalize both sides so a symlinked launcher cannot hide the real
    // executable from the running-process guard.
    if (!ca.isEmpty() && !cb.isEmpty())
        return ca == cb;
    return a.absoluteFilePath() == b.absoluteFilePath();
}

static bool targetInsideAppDir(const QString &exePath, const QString &appDir)
{
    const QString canonicalExe = QFileInfo(exePath).canonicalFilePath();
    const QString canonicalAppDir = QFileInfo(appDir).canonicalFilePath();
    if (canonicalExe.isEmpty() || canonicalAppDir.isEmpty())
        return false;
    QString prefix = QDir::cleanPath(canonicalAppDir);
    if (!prefix.endsWith(QLatin1Char('/')))
        prefix += QLatin1Char('/');
#if defined(Q_OS_WIN)
    return QDir::cleanPath(canonicalExe).startsWith(prefix, Qt::CaseInsensitive);
#else
    return QDir::cleanPath(canonicalExe).startsWith(prefix);
#endif
}

bool UpdateManager::installUpdate(const QString &stagedPath, const QString &exePath,
                                  const SafetyStateProvider &state, QString *err)
{
    if (!canInstall(state, err))
        return false;
    if (sameRunningApplication(exePath)) {
        if (err) *err = QStringLiteral("cannot replace the running application");
        return false;
    }
    if (!targetInsideAppDir(exePath, m_cfg.appDir)) {
        if (err) *err = QStringLiteral("refusing to replace an executable outside the install directory");
        return false;
    }
    if (!m_haveRelease) {
        if (err) *err = QStringLiteral("no authenticated update is ready to install");
        return false;
    }
    const Release rel = m_release;
    // The replacement routine is only a synthetic single-file rehearsal;
    // NSIS, DEB and DMG packages must never replace the wallet executable.
    if (!allowInsecureUpdateConfig() || rel.package != QStringLiteral("package")) {
        if (err) *err = QStringLiteral("package installation requires the reviewed external installer");
        return false;
    }
    if (!releaseMatchesConfig(rel, err))
        return false;
    if (QFileInfo(stagedPath).fileName() != rel.targetName) {
        if (err) *err = QStringLiteral("staged payload name does not match the authenticated target");
        return false;
    }
    if (!verifyStagedFile(stagedPath, rel, err)) {
        return false;
    }
    const QFileInfo exeFi(exePath);
    if (!exeFi.exists()) {
        if (err) *err = QStringLiteral("target executable does not exist");
        return false;
    }
    const QString backup = backupPath(exePath);
    if (!copyFileDurable(exePath, backup, err))
        return false;
    QFile bf(backup);
    if (!bf.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("read backup failed");
        return false;
    }
    const QString backupSha =
        QString::fromLatin1(QCryptographicHash::hash(bf.readAll(), QCryptographicHash::Sha256).toHex());
    bf.close();
    QFile sidecar(backupDigestPath(backup));
    if (!sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("write backup digest failed");
        return false;
    }
    const QByteArray digestLine = (backupSha + QStringLiteral("\n")).toUtf8();
    if (sidecar.write(digestLine) != digestLine.size()) {
        sidecar.close();
        QFile::remove(backupDigestPath(backup));
        if (err) *err = QStringLiteral("write backup digest failed");
        return false;
    }
    if (!syncFileHandle(sidecar)) {
        sidecar.close();
        QFile::remove(backupDigestPath(backup));
        if (err) *err = QStringLiteral("sync backup digest failed");
        return false;
    }
    sidecar.close();

    const QString stagedNew = exeFi.absolutePath() + QStringLiteral("/.") +
                              exeFi.fileName() + QStringLiteral(".new");
    QFile::remove(stagedNew);
    if (!copyFileDurable(stagedPath, stagedNew, err))
        return false;
#if !defined(Q_OS_WIN)
    if (!QFile::setPermissions(stagedNew, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ExeOwner)) {
        QFile::remove(stagedNew);
        if (err) *err = QStringLiteral("set replacement executable permissions failed");
        return false;
    }
#endif
    // The replacement is about to become durable. Clear the pending release
    // BEFORE the replace, and write that durable state to disk, so a later
    // startup cannot reinstall the same release and overwrite the rollback
    // backup with the already-installed binary.
    //
    // Clearing first matters: if the state write failed AFTER the replace,
    // the stale pending release would still be on disk and a later restart
    // could reinstall over the freshly installed binary and destroy the
    // rollback backup. With the clear up front, a failure here aborts the
    // install BEFORE anything was replaced.
    m_release = Release{};
    m_haveRelease = false;
    QString clearErr;
    if (!saveState(&clearErr)) {
        if (err)
            *err = QStringLiteral("cannot clear the pending release; refusing to replace the "
                                   "executable: ") + clearErr;
        return false;
    }
    if (!atomicReplace(stagedNew, exePath)) {
        QFile::remove(stagedNew);
        if (err) *err = QStringLiteral("replace executable failed");
        return false;
    }
#if !defined(Q_OS_WIN)
    {
        const QByteArray dirPath = QFile::encodeName(exeFi.absolutePath());
        const int fd = ::open(dirPath.constData(), O_RDONLY);
        bool ok = fd >= 0;
        if (ok) {
            ok = ::fsync(fd) == 0;
            ::close(fd);
        }
        if (!ok) {
            if (err) *err = QStringLiteral("sync executable dir failed");
            return false;
        }
    }
#endif
    return true;
}

bool UpdateManager::rollback(const QString &exePath, const SafetyStateProvider &state, QString *err)
{
    if (!canInstall(state, err))
        return false;
    if (sameRunningApplication(exePath)) {
        if (err) *err = QStringLiteral("cannot restore the running application");
        return false;
    }
    if (!targetInsideAppDir(exePath, m_cfg.appDir)) {
        if (err) *err = QStringLiteral("refusing to restore an executable outside the install directory");
        return false;
    }
    const QString backup = backupPath(exePath);
    if (!QFileInfo::exists(backup)) {
        if (err) *err = QStringLiteral("no previous version kept at %1").arg(backup);
        return false;
    }
    const QString side = backupDigestPath(backup);
    if (!QFileInfo::exists(side)) {
        if (err) *err = QStringLiteral("previous executable backup has no verified SHA256 sidecar");
        return false;
    }
    {
        QFile sf(side);
        if (!sf.open(QIODevice::ReadOnly)) {
            if (err) *err = QStringLiteral("read backup digest failed");
            return false;
        }
        const QString expected = QString::fromUtf8(sf.readAll()).trimmed().toLower();
        sf.close();
        QFile bf(backup);
        if (!bf.open(QIODevice::ReadOnly)) {
            if (err) *err = QStringLiteral("read backup failed");
            return false;
        }
        const QString actual =
            QString::fromLatin1(QCryptographicHash::hash(bf.readAll(), QCryptographicHash::Sha256).toHex());
        bf.close();
        if (expected.isEmpty() || actual != expected) {
            if (err) *err = QStringLiteral("previous executable backup failed its SHA256 check");
            return false;
        }
    }
    const QFileInfo exeFi(exePath);
    const QString staged = exeFi.absolutePath() + QStringLiteral("/.") + exeFi.fileName() +
                           QStringLiteral(".restore");
    QFile::remove(staged);
    if (!copyFileDurable(backup, staged, err))
        return false;
#if !defined(Q_OS_WIN)
    if (!QFile::setPermissions(staged, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                       QFileDevice::ExeOwner)) {
        QFile::remove(staged);
        if (err) *err = QStringLiteral("set restored executable permissions failed");
        return false;
    }
#endif
    if (!atomicReplace(staged, exePath)) {
        QFile::remove(staged);
        if (err) *err = QStringLiteral("restore executable failed");
        return false;
    }
#if !defined(Q_OS_WIN)
    {
        const QByteArray dirPath = QFile::encodeName(exeFi.absolutePath());
        const int fd = ::open(dirPath.constData(), O_RDONLY);
        bool ok = fd >= 0;
        if (ok) {
            ok = ::fsync(fd) == 0;
            ::close(fd);
        }
        if (!ok) {
            if (err) *err = QStringLiteral("sync executable dir failed");
            return false;
        }
    }
#endif
    // Deliberately do NOT reset the update high-water mark on local rollback.
    return true;
}

bool UpdateManager::applyPendingRestartInstall(const QString &stagedPath, const QString &exePath,
                                               const SafetyStateProvider &state, QString *err)
{
    if (!allowRestartInstall()) {
        if (err)
            *err = QStringLiteral(
                "restart-install gate has not been independently reviewed and validated");
        return false;
    }
    if (!m_installOnRestart) {
        if (err) *err = QStringLiteral("no restart-install pending");
        return false;
    }
    QString resolved = stagedPath;
    if (resolved.isEmpty()) {
        // A restart lands in a fresh process: nothing is carried over except
        // the durable state, so recover the staged payload from the persisted
        // release instead of trusting a caller that is gone.
        if (!m_haveRelease) {
            if (err) *err = QStringLiteral("no pending release survived the restart");
            return false;
        }
        resolved = QDir(m_stagingDir).filePath(m_release.targetName);
        if (!QFile::exists(resolved)) {
            if (err) *err = QStringLiteral("staged payload is gone after the restart");
            return false;
        }
    }
    // The release in hand came back from a mutable state file, whatever handed
    // it to us. Re-run TUF authentication against the current metadata before
    // anything is replaced, so neither a tampered state file nor a caller that
    // supplies its own staged path can authorize an install the authenticated
    // repository no longer backs.
    if (!reAuthenticatePendingRelease(err))
        return false;
    // installUpdate re-checks the live safety state (canInstall), the
    // running-application guard, install-dir containment, the authenticated
    // release, staged-payload verification, and the verified backup before it
    // replaces anything — so this hook adds no new replacement path.
    return installUpdate(resolved, exePath, state, err);
}


bool UpdateManager::authenticateWindowsManagedInventory(const QString &version,
    const QString &cachedManifest, QByteArray *manifest, QString *err)
{
    if (manifest) manifest->clear();
    if (!manifest || m_corrupt || isDownloading()
        || m_cfg.platform != QStringLiteral("windows-x64")
        || m_cfg.package != QStringLiteral("nsis")
        || m_cfg.trustRoot.isEmpty() || !QFileInfo::exists(m_cfg.trustRoot)) {
        if (err) *err = QStringLiteral("managed Windows inventory unavailable");
        return false;
    }
    if (!repositorySchemeAllowed(m_cfg.metadataUrl, m_cfg.targetsUrl, allowInsecureUpdateConfig(), err))
        return false;
    const bool installed = version == m_cfg.installed;
    if (!installed && (!m_haveRelease || version != m_release.versionString ||
                      !reAuthenticatePendingRelease(err))) {
        if (err && err->isEmpty()) *err = QStringLiteral("no authenticated matching pending package");
        return false;
    }
    QStringList args{QStringLiteral("managed-inventory")};
    args << baseArgs()
         << QStringLiteral("--product") << QStringLiteral("triangles_v5")
         << QStringLiteral("--channel") << QStringLiteral("stable")
         << QStringLiteral("--platform") << m_cfg.platform
         << QStringLiteral("--package") << m_cfg.package
         << QStringLiteral("--installed") << m_cfg.installed
         << QStringLiteral("--high-water") << effectiveHighWater()
         << QStringLiteral("--version") << version;
    if (!cachedManifest.isEmpty())
        args << QStringLiteral("--manifest-file") << cachedManifest;
    QJsonObject proof;
    if (!runVerifier(args, &proof, err)) return false;
    const QByteArray bytes = proof.value(QStringLiteral("manifest")).toString().toUtf8();
    const QString digest = proof.value(QStringLiteral("sha256")).toString();
    const QJsonDocument parsed = QJsonDocument::fromJson(bytes);
    const QJsonObject doc = parsed.object();
    if (!proof.value(QStringLiteral("authenticated")).toBool(false)
        || bytes.isEmpty() || bytes.size() > 1024*1024 || sha256Hex(bytes) != digest
        || !parsed.isObject() || doc.value(QStringLiteral("version")).toString() != version
        || (!installed && (doc.value(QStringLiteral("installer")).toString() != m_release.targetName
            || doc.value(QStringLiteral("installer_sha256")).toString() != m_release.sha256
            || doc.value(QStringLiteral("installer_length")).toDouble(-1) != double(m_release.length)))) {
        if (err) *err = QStringLiteral("authenticated inventory is not bound to the selected package");
        return false;
    }
    *manifest = bytes;
    return true;
}


#ifdef _WIN32
bool UpdateManager::prepareWindowsManagedPlan(ManagedDirectoryPlan *plan,
    const QString &installedManifestCache, const QString &pendingManifestCache,
    QByteArray *pendingManifest, QString *err)
{
    if (pendingManifest) pendingManifest->clear();
    if (!plan || !m_haveRelease || installedManifestCache.isEmpty()) {
        if (err) *err = QStringLiteral("managed application inventory bootstrap or pending release missing");
        return false;
    }
    plan->installedInventory.clear();
    plan->stagedInventory.clear();
    QByteArray oldBytes, newBytes;
    if (!authenticateWindowsManagedInventory(m_cfg.installed, installedManifestCache, &oldBytes, err)
        || !authenticateWindowsManagedInventory(m_release.versionString, pendingManifestCache, &newBytes, err))
        return false;
    auto decode = [](const QByteArray &bytes, QList<ManagedFile> &out) {
        const auto doc = QJsonDocument::fromJson(bytes).object();
        const auto rows = doc.value(QStringLiteral("files")).toArray();
        if (rows.isEmpty() || rows.size() > 4096) return false;
        for (const auto &row : rows) {
            if (!row.isObject()) return false;
            const auto o = row.toObject();
            const QString path = o.value(QStringLiteral("path")).toString();
            const QString hash = o.value(QStringLiteral("sha256")).toString();
            const double length = o.value(QStringLiteral("length")).toDouble(-1);
            if (path.isEmpty() || !isHex64(hash) || length < 0 ||
                length > double(kMaxTargetBytes) || double(quint64(length)) != length)
                return false;
            out.append({path, hash, quint64(length)});
        }
        return true;
    };
    QList<ManagedFile> oldFiles, newFiles;
    if (!decode(oldBytes, oldFiles) || !decode(newBytes, newFiles)) {
        if (err) *err = QStringLiteral("authenticated managed inventory has invalid entries");
        return false;
    }
    // The transaction independently validates safe relative path spelling,
    // exact inventories/no unexpected files, lengths and SHA256 before use.
    plan->installedInventory = oldFiles;
    plan->stagedInventory = newFiles;
    if (pendingManifest) *pendingManifest = newBytes;
    return true;
}
#endif

bool UpdateManager::reAuthenticatePendingRelease(QString *err)
{
    if (!m_haveRelease) {
        if (err) *err = QStringLiteral("no pending release to re-authenticate");
        return false;
    }
    if (!releaseMatchesConfig(m_release, err))
        return false;
    QStringList args = {QStringLiteral("verify-target")};
    args << baseArgs();
    args << QStringLiteral("--product") << m_release.product
         << QStringLiteral("--channel") << m_release.channel
         << QStringLiteral("--platform") << m_release.platform
         << QStringLiteral("--package") << m_release.package
         << QStringLiteral("--version") << m_release.versionString
         << QStringLiteral("--target-name") << m_release.targetName
         << QStringLiteral("--sha256") << m_release.sha256
         << QStringLiteral("--length") << QString::number(m_release.length);
    QJsonObject obj;
    if (!runVerifier(args, &obj, err))
        return false;
    if (!obj.value(QStringLiteral("authenticated")).toBool(false)) {
        if (err) *err = QStringLiteral("pending release is no longer authenticated");
        return false;
    }
    return true;
}

} // namespace update
