// Offline tests for the classic Triangles authenticated updater.
// Synthetic TUF fixtures + synthetic payloads only; no real wallets, keys or
// network. The verifier helper binary path comes from TRI_UPDATE_VERIFIER.

#include "updateclient.h"
#include "updatepolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QEventLoop>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>
#include <filesystem>

using namespace update;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                                 \
    do {                                                                                            \
        ++g_checks;                                                                                 \
        if (!(cond)) {                                                                              \
            ++g_failures;                                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
        }                                                                                           \
    } while (0)

#define CHECK_MSG(cond, msg)                                                                        \
    do {                                                                                            \
        ++g_checks;                                                                                 \
        if (!(cond)) {                                                                              \
            ++g_failures;                                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #cond,                \
                         qPrintable(QString(msg)));                                                 \
        }                                                                                           \
    } while (0)

static QString fixturesDir()
{
    return QStringLiteral(TRI_FIXTURES_DIR);
}

static QString verifierPath()
{
    const QString env = qEnvironmentVariable("TRI_UPDATE_VERIFIER");
    if (!env.isEmpty())
        return env;
    return QStringLiteral(TRI_DEFAULT_VERIFIER);
}

static QString fileUrl(const QString &dir)
{
    QString u = QUrl::fromLocalFile(QDir(dir).absolutePath()).toString();
    if (!u.endsWith('/'))
        u += '/';
    return u;
}

static bool copyTree(const QString &from, const QString &to)
{
    std::error_code ec;
    std::filesystem::copy(QFile::encodeName(from).toStdString(),
                          QFile::encodeName(to).toStdString(),
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing,
                          ec);
    return !ec;
}

static QByteArray readAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

static void writeAll(const QString &path, const QByteArray &data)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(data);
    f.close();
}

static UpdateManager::SafetyStateProvider safetyState(bool broadcastBusy = false,
                                                     bool stakingTransition = false,
                                                     bool walletWriting = false,
                                                     bool dbShuttingDown = false)
{
    return [=]() {
        UpdateManager::SafetyState state;
        state.broadcastBusy = broadcastBusy;
        state.stakingTransition = stakingTransition;
        state.walletWriting = walletWriting;
        state.dbShuttingDown = dbShuttingDown;
        return state;
    };
}

static UpdateManager::Config fixtureConfig(const QString &profileDir, const QString &caseName)
{
    const QString repo = fixturesDir() + "/" + caseName;
    UpdateManager::Config cfg;
    cfg.profileDir = profileDir;
    cfg.appDir = profileDir;
    cfg.verifierPath = verifierPath();
    cfg.trustRoot = repo + "/root.json";
    cfg.metadataUrl = fileUrl(repo + "/metadata");
    cfg.targetsUrl = fileUrl(repo + "/targets");
    cfg.platform = QStringLiteral("linux-x64");
    cfg.package = QStringLiteral("package");
    cfg.installed = QStringLiteral("6.2.6.8");
    return cfg;
}

static QJsonObject customObj(const QString &product = QStringLiteral("triangles_v5"),
                             const QString &version = QStringLiteral("6.2.6.9"),
                             const QString &channel = QStringLiteral("stable"),
                             const QString &platform = QStringLiteral("linux-x64"),
                             const QString &package = QStringLiteral("package"),
                             const QJsonValue &schema = QJsonValue(1))
{
    QJsonObject o;
    o.insert(QStringLiteral("schema"), schema);
    o.insert(QStringLiteral("product"), product);
    o.insert(QStringLiteral("channel"), channel);
    o.insert(QStringLiteral("version"), version);
    o.insert(QStringLiteral("platform"), platform);
    o.insert(QStringLiteral("package"), package);
    return o;
}

static LocalPolicy localPolicy()
{
    LocalPolicy l;
    l.product = QStringLiteral("triangles_v5");
    l.channel = QStringLiteral("stable");
    l.platform = QStringLiteral("linux-x64");
    l.package = QStringLiteral("package");
    l.installed = QStringLiteral("6.2.6.8");
    l.highWater = QStringLiteral("6.2.6.8");
    return l;
}

static const QByteArray PAYLOAD = QByteArrayLiteral("TRI synthetic release test fixture, not an executable");

static void testPolicy()
{
    const QString sha = sha256Hex(PAYLOAD);
    TargetCustom c;
    QString err;
    CHECK(parseCustom(customObj(), c, &err));
    CHECK(checkTargetMetadata(localPolicy(), c, PAYLOAD.size(), sha, &err));
    CHECK(checkPayloadIntegrity(PAYLOAD.size(), sha, PAYLOAD, &err));

    // numeric order (4th component)
    CHECK(parseCustom(customObj(QStringLiteral("triangles_v5"), QStringLiteral("6.2.6.10")), c, &err));
    CHECK(checkTargetMetadata(localPolicy(), c, PAYLOAD.size(), sha, &err));

    // wrong product/channel/platform/package
    for (int i = 0; i < 4; ++i) {
        QJsonObject o = customObj();
        const char *key = i == 0 ? "product" : i == 1 ? "channel" : i == 2 ? "platform" : "package";
        o.insert(QString::fromLatin1(key), QStringLiteral("wrong"));
        CHECK(parseCustom(o, c, &err));
        CHECK(!checkTargetMetadata(localPolicy(), c, PAYLOAD.size(), sha, &err));
    }

    // same / older installed, high-water after rollback
    for (const QString &ver : {QStringLiteral("6.2.6.8"), QStringLiteral("6.2.6.7")}) {
        CHECK(parseCustom(customObj(QStringLiteral("triangles_v5"), ver), c, &err));
        CHECK(!checkTargetMetadata(localPolicy(), c, PAYLOAD.size(), sha, &err));
    }
    LocalPolicy hw = localPolicy();
    hw.highWater = QStringLiteral("6.2.6.12");
    CHECK(parseCustom(customObj(QStringLiteral("triangles_v5"), QStringLiteral("6.2.6.11")), c, &err));
    CHECK(!checkTargetMetadata(hw, c, PAYLOAD.size(), sha, &err));

    // malformed versions
    for (const QString &ver : {QStringLiteral("v6.2.6.9"), QStringLiteral("6.02.6.9"),
                               QStringLiteral("6.2.6.9-rc1"), QStringLiteral("6.2.6"),
                               QStringLiteral("6.2.6.1000000000")}) {
        CHECK(parseCustom(customObj(QStringLiteral("triangles_v5"), ver), c, &err));
        CHECK(!checkTargetMetadata(localPolicy(), c, PAYLOAD.size(), sha, &err));
    }
    // wrong schema types
    CHECK(!parseCustom(customObj(QStringLiteral("triangles_v5"), QStringLiteral("6.2.6.9"),
                                 QStringLiteral("stable"), QStringLiteral("linux-x64"),
                                 QStringLiteral("package"), QJsonValue(true)), c, &err));
    CHECK(!parseCustom(customObj(QStringLiteral("triangles_v5"), QStringLiteral("6.2.6.9"),
                                 QStringLiteral("stable"), QStringLiteral("linux-x64"),
                                 QStringLiteral("package"), QJsonValue(2)), c, &err));
    // missing/extra fields
    QJsonObject missing = customObj();
    missing.remove(QStringLiteral("version"));
    CHECK(!parseCustom(missing, c, &err));
    QJsonObject extra = customObj();
    extra.insert(QStringLiteral("unexpected"), true);
    CHECK(!parseCustom(extra, c, &err));
    // payload integrity
    CHECK(!checkPayloadIntegrity(PAYLOAD.size() + 1, sha, PAYLOAD, &err));
    CHECK(!checkPayloadIntegrity(PAYLOAD.size(), QString(64, '0'), PAYLOAD, &err));
    CHECK(!checkPayloadIntegrity(PAYLOAD.size(), QStringLiteral("not-hex"), PAYLOAD, &err));
    QByteArray tampered = PAYLOAD;
    tampered[0] = 'X';
    CHECK(!checkPayloadIntegrity(PAYLOAD.size(), sha, tampered, &err));
}

static void testTufScenarios()
{
    // valid + durable high-water + download
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(mgr.loadState());
        Release rel;
        bool available = false;
        QString err;
        CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
        CHECK(available);
        CHECK(rel.versionString == QStringLiteral("6.2.6.9"));
        CHECK(rel.length > 0);
        CHECK(mgr.highWater() == QStringLiteral("6.2.6.9"));
        // persisted state readable by a fresh manager
        UpdateManager mgr2(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(mgr2.loadState());
        CHECK(mgr2.highWater() == QStringLiteral("6.2.6.9"));

        QString staged;
        quint64 lastProgress = 0;
        CHECK_MSG(mgr.downloadUpdate(rel, &staged, &err,
                                     [&](quint64 r, quint64) { lastProgress = r; }),
                  err);
        CHECK(QFileInfo::exists(staged));
        CHECK(readAll(staged).size() == (int)rel.length);
        CHECK(sha256Hex(readAll(staged)) == rel.sha256);
        CHECK(lastProgress == rel.length);
    }
    // expired metadata
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("expired")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
        CHECK_MSG(err.contains(QStringLiteral("TUF metadata verification failed")), err);
    }
    // bad root rotation (missing old signature)
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("bad-rotation")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
    }
    // root threshold not met
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("bad-threshold")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
    }
    // valid root rotation accepted
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("rotated")));
        Release rel;
        bool available = false;
        QString err;
        CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
        CHECK(available);
        CHECK(rel.versionString == QStringLiteral("6.2.6.9"));
    }
    // metadata rollback using the durable datastore
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(mgr.checkForUpdates(&rel, &available, &err));
        UpdateManager old(fixtureConfig(tmp.path(), QStringLiteral("rollback-old")));
        CHECK(!old.checkForUpdates(&rel, &available, &err));
        CHECK_MSG(err.contains(QStringLiteral("TUF metadata verification failed")), err);
    }
    // tampered metadata signature
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString copy = tmp.path() + "/repo";
        CHECK(copyTree(fixturesDir() + "/valid", copy));
        const QString ts = copy + "/metadata/timestamp.json";
        QJsonObject o = QJsonDocument::fromJson(readAll(ts)).object();
        QJsonArray sigs = o.value(QStringLiteral("signatures")).toArray();
        QJsonObject s0 = sigs.at(0).toObject();
        QString sig = s0.value(QStringLiteral("sig")).toString();
        if (!sig.isEmpty())
            sig[0] = sig[0] == 'a' ? 'b' : 'a';
        s0.insert(QStringLiteral("sig"), sig);
        sigs.replace(0, s0);
        o.insert(QStringLiteral("signatures"), sigs);
        writeAll(ts, QJsonDocument(o).toJson());
        UpdateManager::Config cfg = fixtureConfig(tmp.path(), QStringLiteral("valid"));
        cfg.trustRoot = copy + "/root.json";
        cfg.metadataUrl = fileUrl(copy + "/metadata");
        cfg.targetsUrl = fileUrl(copy + "/targets");
        UpdateManager mgr(cfg);
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
    }
    // tampered payload: rejected, no partial retained
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString copy = tmp.path() + "/repo";
        CHECK(copyTree(fixturesDir() + "/valid", copy));
        const QString target = copy + "/targets/triangles_v5-6.2.6.9-linux-x64-package.bin";
        QByteArray bytes = readAll(target);
        bytes[0] = bytes[0] ^ 0xff;
        writeAll(target, bytes);
        UpdateManager::Config cfg = fixtureConfig(tmp.path(), QStringLiteral("valid"));
        cfg.trustRoot = copy + "/root.json";
        cfg.metadataUrl = fileUrl(copy + "/metadata");
        cfg.targetsUrl = fileUrl(copy + "/targets");
        UpdateManager mgr(cfg);
        Release rel;
        bool available = false;
        QString err;
        CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
        QString staged;
        CHECK(!mgr.downloadUpdate(rel, &staged, &err));
        const QStringList leftovers = QDir(mgr.stagingDir()).entryList(QDir::Files | QDir::Hidden);
        CHECK(leftovers.isEmpty());
    }
}

static void testForegroundStagingGuards()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    auto cfg = fixtureConfig(tmp.path(), QStringLiteral("valid"));
    UpdateManager mgr(cfg);
    Release rel;
    bool available = false;
    QString err;
    CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
    CHECK(available);
    if (!available)
        return;

    // Matching hash and filename alone cannot authorize modified metadata.
    Release altered = rel;
    altered.package = "nsis";
    QString path;
    CHECK(!mgr.downloadUpdate(altered, &path, &err));

    // A cached offer from another local package/platform is not reusable.
    auto other = cfg;
    other.platform = "windows-x64";
    other.package = "nsis";
    UpdateManager otherMgr(other);
    CHECK(otherMgr.loadState());
    CHECK(!otherMgr.hasPendingRelease());

    // If the helper disappeared after the check, the foreground async
    // transfer must report failure and release the UI busy state.
    auto missing = cfg;
    missing.verifierPath = tmp.filePath("absent-verifier");
    UpdateManager missingMgr(missing);
    CHECK(missingMgr.loadState());
    CHECK(missingMgr.hasPendingRelease());
    if (!missingMgr.hasPendingRelease())
        return;
    QEventLoop loop;
    bool finished = false;
    bool succeeded = true;
    QObject::connect(&missingMgr, &UpdateManager::downloadFinished, &loop,
        [&](bool ok, const QString &) {
            finished = true;
            succeeded = ok;
            loop.quit();
        });
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    missingMgr.startDownload(missingMgr.pendingRelease());
    if (!finished)
        loop.exec();
    CHECK(finished);
    CHECK(!succeeded);
    CHECK(!missingMgr.isDownloading());
}

static void testSchemeGating()
{
    QString err;

    // This suite explicitly defines TRIANGLES_UPDATE_INSECURE_TESTING
    // (see CMakeLists.txt) so the file:// fixtures remain usable.
    CHECK(UpdateManager::allowInsecureUpdateConfig());

    // Release rule (allowInsecure=false): https only.
    CHECK(UpdateManager::repositorySchemeAllowed(
        QStringLiteral("https://updates.cryptographic-triangles.org/triangles_v5/metadata/"),
        QStringLiteral("https://updates.cryptographic-triangles.org/triangles_v5/targets/"),
        false, &err));
    CHECK(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("file:///tmp/fixture-metadata/"),
        QStringLiteral("file:///tmp/fixture-targets/"), false, &err));
    CHECK_MSG(err.contains(QStringLiteral("refusing non-https update repository")), err);
    CHECK(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("http://updates.cryptographic-triangles.org/metadata/"),
        QStringLiteral("https://updates.cryptographic-triangles.org/targets/"), false, &err));
    CHECK(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("https://updates.cryptographic-triangles.org/metadata/"),
        QStringLiteral(""), false, &err));

    // Debug/test allowance: file:// fixtures accepted.
    CHECK(UpdateManager::repositorySchemeAllowed(
        QStringLiteral("file:///tmp/fixture-metadata/"),
        QStringLiteral("file:///tmp/fixture-targets/"), true, &err));
    // Even debug builds refuse http/other schemes.
    CHECK(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("http://updates.cryptographic-triangles.org/metadata/"),
        QStringLiteral("https://updates.cryptographic-triangles.org/targets/"), true, &err));
    CHECK(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("ftp://example.invalid/metadata/"),
        QStringLiteral("file:///tmp/fixture-targets/"), true, &err));
}

static void testStateAndGuards()
{
    // A failed refresh revokes a previously authenticated download offer.
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        auto cfg = fixtureConfig(tmp.path(), QStringLiteral("valid"));
        const QString copy = tmp.filePath(QStringLiteral("temporary-root.json"));
        CHECK(QFile::copy(cfg.trustRoot, copy));
        cfg.trustRoot = copy;
        UpdateManager mgr(cfg);
        CHECK(mgr.loadState());
        Release oldOffer, refreshed;
        bool available = false;
        QString err, staged;
        CHECK_MSG(mgr.checkForUpdates(&oldOffer, &available, &err), err);
        CHECK(available);
        CHECK(QFile::remove(copy));
        CHECK(!mgr.checkForUpdates(&refreshed, &available, &err));
        CHECK(!available);
        err.clear();
        CHECK(!mgr.downloadUpdate(oldOffer, &staged, &err));
        CHECK(err.contains(QStringLiteral("no authenticated release")));
    }
    // no trust root -> managed updates unavailable
    {
        QTemporaryDir tmp;
        UpdateManager::Config cfg = fixtureConfig(tmp.path(), QStringLiteral("valid"));
        cfg.trustRoot = tmp.path() + "/missing-root.json";
        UpdateManager mgr(cfg);
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
        CHECK_MSG(err.contains(QStringLiteral("managed updates unavailable")), err);
    }
    // corrupt state fails closed
    {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.path() + "/updates");
        writeAll(tmp.path() + "/updates/state.json", "not json");
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        QString err;
        CHECK(!mgr.loadState(&err));
        CHECK(mgr.stateCorrupt());
        Release rel;
        bool available = false;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
    }
    // The manager must refuse the active test process before any file operation.
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        const QString running = QCoreApplication::applicationFilePath();
        QString err;
        CHECK(!mgr.installUpdate(QString(), running, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("running application")));
        err.clear();
        CHECK(!mgr.rollback(running, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("running application")));
#if !defined(Q_OS_WIN)
        // A symlink to the running executable resolves to the same forbidden target.
        const QString alias = tmp.path() + "/running-alias";
        CHECK(QFile::link(running, alias));
        err.clear();
        CHECK(!mgr.installUpdate(QString(), alias, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("running application")));
#endif
    }
    // Install and rollback never touch a binary outside the install directory.
    {
        QTemporaryDir app;
        QTemporaryDir outside;
        const QString exe = outside.path() + "/triangles-qt";
        writeAll(exe, "keep-outside-binary");
        UpdateManager mgr(fixtureConfig(app.path(), QStringLiteral("valid")));
        QString err;
        CHECK(!mgr.installUpdate(QString(), exe, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("outside the install directory")));
        err.clear();
        CHECK(!mgr.rollback(exe, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("outside the install directory")));
        CHECK(readAll(exe) == "keep-outside-binary");
    }
    // Only a string (including the initial empty string) is valid here.
    for (const QByteArray &data : {
             QByteArrayLiteral(R"({"product":"triangles_v5"})"),
             QByteArrayLiteral(R"({"product":"triangles_v5","highest_verified_version":null})"),
             QByteArrayLiteral(R"({"product":"triangles_v5","highest_verified_version":42})"),
             QByteArrayLiteral(R"({"product":"triangles_v5","highest_verified_version":"","skipped_version":42})"),
             QByteArrayLiteral(R"({"product":"triangles_v5","highest_verified_version":"","skipped_version":"6.2"})")}) {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.path() + "/updates");
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        writeAll(mgr.statePath(), data);
        CHECK(!mgr.loadState());
        CHECK(mgr.stateCorrupt());
        CHECK(!mgr.setBackgroundDownload(true));
        CHECK(readAll(mgr.statePath()) == data);
    }
    // high-water save failure blocks staging
    {
        QTemporaryDir tmp;
        // make `updates` a regular file so creating updates/state.json fails
        writeAll(tmp.path() + "/updates", "blocker");
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(!mgr.setBackgroundDownload(true));
        CHECK(!mgr.backgroundDownload());
        Release rel;
        bool available = false;
        QString err;
        CHECK(!mgr.checkForUpdates(&rel, &available, &err));
        CHECK(!available);
    }
    // background download preference persists; restart-install stays disabled
    {
        QTemporaryDir tmp;
        {
            UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
            QString err;
            CHECK(mgr.loadState(&err));
            CHECK(!mgr.backgroundDownload());
            CHECK(mgr.setBackgroundDownload(true, &err));
            CHECK(!mgr.setInstallOnRestart(true, &err));
            CHECK_MSG(err.contains(QStringLiteral("disabled")), err);
        }
        UpdateManager mgr2(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(mgr2.loadState());
        CHECK(mgr2.backgroundDownload());
    }
    // Gate-off build: the restart-install hook fails closed, and a stale
    // install_on_restart=true in durable state is clamped to false. The
    // compiled gate — never the persisted value — is the sole authority.
    {
        QTemporaryDir tmp;
        {
            UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
            QString err;
            CHECK(!UpdateManager::allowRestartInstall());
            CHECK(!mgr.applyPendingRestartInstall(QString(), QString(), safetyState(), &err));
            CHECK_MSG(err.contains(QStringLiteral("reviewed")), err);
            CHECK(!mgr.installOnRestartEnabled());
        }
        // A stale true written by a gate-on build must not survive a reload on
        // this gate-off build, and re-saving persists false.
        QTemporaryDir tmp2;
        QDir().mkpath(tmp2.path() + "/updates");
        UpdateManager stale(fixtureConfig(tmp2.path(), QStringLiteral("valid")));
        const QByteArray staleState = QByteArrayLiteral(
            R"({"product":"triangles_v5","highest_verified_version":"","skipped_version":"",)"
            R"("last_check_epoch":0,"background_download":false,"install_on_restart":true})");
        writeAll(stale.statePath(), staleState);
        QString err;
        CHECK(stale.loadState(&err));
        CHECK(!stale.installOnRestartEnabled());
        CHECK(stale.saveState(&err));
        const QJsonDocument saved = QJsonDocument::fromJson(readAll(stale.statePath()));
        CHECK(saved.isObject());
        const QJsonValue iv = saved.object().value(QStringLiteral("install_on_restart"));
        CHECK(iv.isBool());
        CHECK(!iv.toBool(false));
    }
    // A skipped release is hidden and cannot be staged until explicitly cleared.
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(mgr.checkForUpdates(&rel, &available, &err));
        CHECK(available);
        const QString offeredVersion = rel.versionString;
        CHECK(!mgr.setSkippedVersion(QStringLiteral("6.2"), &err));
        CHECK(mgr.skippedVersion().isEmpty());
        CHECK(mgr.setSkippedVersion(offeredVersion, &err));
        CHECK(mgr.skippedVersion() == offeredVersion);
        QString staged;
        CHECK(!mgr.downloadUpdate(rel, &staged, &err));
        CHECK(err.contains(QStringLiteral("skipped")));
        err.clear();
        CHECK(mgr.checkForUpdates(&rel, &available, &err));
        CHECK(!available);
        UpdateManager persisted(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(persisted.loadState(&err));
        CHECK(persisted.skippedVersion() == offeredVersion);
        available = true;
        CHECK(persisted.checkForUpdates(&rel, &available, &err));
        CHECK(!available);
        CHECK(persisted.setSkippedVersion(QString(), &err));
        available = false;
        CHECK(persisted.checkForUpdates(&rel, &available, &err));
        CHECK(available);
    }

    // install preserves wallet/chain data, keeps a verified backup, rollback
    // restores and does NOT reset the high-water mark
    {
        QTemporaryDir tmp;
        const QString app = tmp.path() + "/app";
        QDir().mkpath(app + "/chainstate");
        const QString exe = app + "/triangles-qt";
        writeAll(exe, "old-binary");
        writeAll(app + "/wallet.dat", "seed-keys-do-not-touch");
        writeAll(app + "/chainstate/0000000000.ldb", "blocks");
        writeAll(app + "/settings.json", "{\"keep\":true}");

        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        Release rel;
        bool available = false;
        QString err;
        CHECK(mgr.checkForUpdates(&rel, &available, &err));
        QString staged;
        CHECK(mgr.downloadUpdate(rel, &staged, &err));

        // tampering the staged payload after download verification must be
        // refused at install time; restoring the verified bytes succeeds.
        const QByteArray goodStaged = readAll(staged);
        QByteArray badStaged = goodStaged;
        badStaged[0] = badStaged[0] ^ 0xff;
        writeAll(staged, badStaged);
        CHECK(!mgr.installUpdate(staged, exe, safetyState(), &err));
        CHECK(readAll(exe) == "old-binary");
        writeAll(staged, goodStaged);

        // safety guards
        CHECK(!mgr.installUpdate(staged, exe, safetyState(true), &err));
        CHECK(!mgr.installUpdate(staged, exe, safetyState(false, true), &err));
        CHECK(!mgr.installUpdate(staged, exe, safetyState(false, false, true), &err));
        CHECK(!mgr.installUpdate(staged, exe, safetyState(false, false, false, true), &err));
        CHECK(readAll(exe) == "old-binary");

        // Failure to create the trusted backup digest must abort installation
        // without replacing the current executable.
        const QString blockedSidecar = UpdateManager::backupDigestPath(UpdateManager::backupPath(exe));
        CHECK(QDir().mkpath(blockedSidecar));
        CHECK(!mgr.installUpdate(staged, exe, safetyState(), &err));
        CHECK(err.contains(QStringLiteral("backup digest")));
        CHECK(readAll(exe) == "old-binary");
        CHECK(QDir(blockedSidecar).rmdir(blockedSidecar));

        CHECK_MSG(mgr.installUpdate(staged, exe, safetyState(), &err), err);
        CHECK(readAll(exe) != "old-binary");
        CHECK(sha256Hex(readAll(exe)) == rel.sha256);
        CHECK(readAll(UpdateManager::backupPath(exe)) == "old-binary");
        CHECK(QFileInfo::exists(UpdateManager::backupDigestPath(UpdateManager::backupPath(exe))));
        CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");
        CHECK(readAll(app + "/chainstate/0000000000.ldb") == "blocks");
        CHECK(readAll(app + "/settings.json") == "{\"keep\":true}");

        CHECK_MSG(mgr.rollback(exe, safetyState(), &err), err);
        CHECK(readAll(exe) == "old-binary");

        // Rollback queries the same live safety state and also fails closed
        // when no provider has been wired.
        CHECK(!mgr.rollback(exe, safetyState(true), &err));
        CHECK(!mgr.rollback(exe, safetyState(false, true), &err));
        CHECK(!mgr.rollback(exe, safetyState(false, false, true), &err));
        CHECK(!mgr.rollback(exe, safetyState(false, false, false, true), &err));
        CHECK(!mgr.rollback(exe, UpdateManager::SafetyStateProvider{}, &err));
        CHECK(err.contains(QStringLiteral("provider")));
        CHECK(readAll(exe) == "old-binary");

        // A backup without its SHA256 sidecar is refused (verified-rollback contract).
        const QString sidecar = UpdateManager::backupDigestPath(UpdateManager::backupPath(exe));
        const QByteArray savedSidecar = readAll(sidecar);
        QFile::remove(sidecar);
        CHECK(!mgr.rollback(exe, safetyState(), &err));
        writeAll(sidecar, savedSidecar);
        CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");
        CHECK(readAll(app + "/chainstate/0000000000.ldb") == "blocks");

        UpdateManager mgr2(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(mgr2.loadState());
        CHECK(mgr2.highWater() == QStringLiteral("6.2.6.9"));
    }
}


static void testAuthenticatedManagedInventory()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    auto cfg = fixtureConfig(tmp.path(), QStringLiteral("managed-inventory"));
    cfg.platform = QStringLiteral("windows-x64");
    cfg.package = QStringLiteral("nsis");
    UpdateManager mgr(cfg);
    QString error;
    Release release;
    bool available = false;
    CHECK_MSG(mgr.checkForUpdates(&release, &available, &error), error);
    CHECK(available && release.versionString == QStringLiteral("6.2.6.9"));
    const QString root = fixturesDir() + "/managed-inventory/targets/";
    const QString oldName = QStringLiteral("Cryptographic-Triangles-6.2.6.8-win-x64-setup.exe");
    const QString cached = tmp.filePath("old.managed.json");
    CHECK(!QFileInfo::exists(root + oldName)); // no old installer to download
    CHECK(QFile::copy(root + oldName + ".managed.json", cached));
    QByteArray verified, next;
    CHECK_MSG(mgr.authenticateWindowsManagedInventory(cfg.installed, cached, &verified, &error), error);
    CHECK(!verified.isEmpty() && verified == readAll(cached));
    CHECK_MSG(mgr.authenticateWindowsManagedInventory(release.versionString, QString(), &next, &error), error);
    CHECK(!next.isEmpty() && next != verified);
    CHECK(QJsonDocument::fromJson(next).object().value("installer_sha256").toString() == release.sha256);
#ifdef _WIN32
    ManagedDirectoryPlan plan;
    QByteArray retained;
    CHECK_MSG(mgr.prepareWindowsManagedPlan(&plan, cached, QString(), &retained, &error), error);
    CHECK(plan.installedInventory.size() == 2 && plan.stagedInventory.size() == 2);
    CHECK(retained == next);
    CHECK(plan.installedInventory[0].sha256 != plan.stagedInventory[0].sha256);
#endif
    QByteArray bad = verified;
    if (!bad.isEmpty()) bad[0] = '[';
    writeAll(cached, bad);
    CHECK(!mgr.authenticateWindowsManagedInventory(cfg.installed, cached, &verified, &error));
    CHECK(verified.isEmpty());
    CHECK(!mgr.authenticateWindowsManagedInventory(QStringLiteral("6.2.6.7"), QString(), &verified, &error));
    CHECK(!mgr.authenticateWindowsManagedInventory(release.versionString, root + oldName + ".managed.json",
                                                    &verified, &error));
    CHECK(verified.isEmpty());
    CHECK(mgr.highWater() == release.versionString);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (!QFileInfo::exists(verifierPath())) {
        std::fprintf(stderr, "verifier helper not found: %s\n", qPrintable(verifierPath()));
        return 2;
    }
    testPolicy();
    std::printf("section policy: %d checks, %d failures\n", g_checks, g_failures);
    testSchemeGating();
    std::printf("section scheme gating: %d checks, %d failures\n", g_checks, g_failures);
    testTufScenarios();
    testForegroundStagingGuards();
    testAuthenticatedManagedInventory();
    std::printf("section tuf scenarios: %d checks, %d failures\n", g_checks, g_failures);
    testStateAndGuards();
    std::printf("section state/guards/install: %d checks, %d failures\n", g_checks, g_failures);
    std::printf("tri_update_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
