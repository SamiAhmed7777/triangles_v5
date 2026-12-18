// Restart-install gate tests. This target defines
// TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED, so UpdateManager::allowRestartInstall()
// is true here and false in the production/main suites. Synthetic TUF fixtures +
// synthetic payloads only; no real wallets, keys or network.
//
// These tests prove the opt-in restart-install mode is a real implementation
// behind the reviewed gate (not a bare refusal) and that it is wired to the live
// wallet safety state: a busy state defers the install, a clear state performs
// it through the same guarded installUpdate path, and wallet/chain data is never
// touched.
#include "updateclient.h"
#include "updatepolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>

#include <cstdio>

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

static void testRestartInstallGate()
{
    // The reviewed gate is compiled into this target.
    CHECK(UpdateManager::allowRestartInstall());

    // Opt-in is accepted and persisted only behind the gate, and survives a
    // reload from durable state. Disabling is accepted and persisted too.
    {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.path() + "/updates");
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        QString err;
        CHECK(mgr.loadState(&err));
        CHECK(!mgr.installOnRestartEnabled());
        CHECK_MSG(mgr.setInstallOnRestart(true, &err), err);
        CHECK(mgr.installOnRestartEnabled());

        UpdateManager reloaded(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        CHECK(reloaded.loadState(&err));
        CHECK(reloaded.installOnRestartEnabled());

        CHECK_MSG(reloaded.setInstallOnRestart(false, &err), err);
        CHECK(!reloaded.installOnRestartEnabled());
    }

    // Restart-install installs the staged verified payload only when the live
    // wallet safety state is clear. Every busy state (and a missing provider)
    // defers it, leaving the executable and wallet data untouched.
    {
        QTemporaryDir tmp;
        const QString app = tmp.path() + "/app";
        QDir().mkpath(app + "/chainstate");
        const QString exe = app + "/triangles-qt";
        writeAll(exe, "old-binary");
        writeAll(app + "/wallet.dat", "seed-keys-do-not-touch");
        writeAll(app + "/chainstate/0000000000.ldb", "blocks");

        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        QString err;
        CHECK(mgr.loadState(&err));
        CHECK(mgr.setInstallOnRestart(true, &err));

        Release rel;
        bool available = false;
        CHECK(mgr.checkForUpdates(&rel, &available, &err));
        CHECK(available);
        QString staged;
        CHECK(mgr.downloadUpdate(rel, &staged, &err));

        // Wired to live wallet state: each busy state defers the restart-install.
        CHECK(!mgr.applyPendingRestartInstall(staged, exe, safetyState(true), &err));
        CHECK_MSG(err.contains(QStringLiteral("deferred")), err);
        CHECK(!mgr.applyPendingRestartInstall(staged, exe, safetyState(false, true), &err));
        CHECK(!mgr.applyPendingRestartInstall(staged, exe, safetyState(false, false, true), &err));
        CHECK(!mgr.applyPendingRestartInstall(staged, exe, safetyState(false, false, false, true), &err));
        CHECK(!mgr.applyPendingRestartInstall(staged, exe, UpdateManager::SafetyStateProvider{}, &err));
        CHECK_MSG(err.contains(QStringLiteral("provider")), err);
        CHECK(readAll(exe) == "old-binary");
        CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");

        // Clear state installs through the guarded path; data is preserved and
        // a verified backup of the previous executable is kept.
        CHECK_MSG(mgr.applyPendingRestartInstall(staged, exe, safetyState(), &err), err);
        CHECK(readAll(exe) != "old-binary");
        CHECK(sha256Hex(readAll(exe)) == rel.sha256);
        CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");
        CHECK(readAll(app + "/chainstate/0000000000.ldb") == "blocks");
        CHECK(readAll(UpdateManager::backupPath(exe)) == "old-binary");
        CHECK(QFileInfo::exists(UpdateManager::backupDigestPath(UpdateManager::backupPath(exe))));
    }

    // With the gate compiled in but no pending preference, the hook refuses
    // without touching anything.
    {
        QTemporaryDir tmp;
        UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        QString err;
        CHECK(mgr.loadState(&err));
        CHECK(!mgr.installOnRestartEnabled());
        CHECK(!mgr.applyPendingRestartInstall(QString(), QString(), safetyState(), &err));
        CHECK_MSG(err.contains(QStringLiteral("pending")), err);
    }

    // The persisted release came back from a mutable state file. A tampered
    // digest must not authorize a restart install: the hook re-authenticates
    // against the current TUF metadata and refuses.
    {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.path() + "/updates");
        const QString exe = tmp.path() + "/triangles-qt";
        writeAll(exe, "old-binary");
        {
            UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
            QString err;
            CHECK(mgr.loadState(&err));
            CHECK_MSG(mgr.setInstallOnRestart(true, &err), err);
            Release rel;
            bool available = false;
            CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
            CHECK(available);
            QString staged0;
            CHECK_MSG(mgr.downloadUpdate(rel, &staged0, &err), err);
        }
        // Tamper the durable record of the offered release.
        const QString statePath = tmp.path() + "/updates/state.json";
        QFile sf(statePath);
        CHECK(sf.open(QIODevice::ReadOnly));
        QJsonObject state = QJsonDocument::fromJson(sf.readAll()).object();
        sf.close();
        QJsonObject pr = state.value(QStringLiteral("pending_release")).toObject();
        CHECK(!pr.isEmpty());
        pr.insert(QStringLiteral("sha256"),
                  QString(64, QLatin1Char('0')));
        state.insert(QStringLiteral("pending_release"), pr);
        writeAll(statePath, QJsonDocument(state).toJson(QJsonDocument::Compact));

        UpdateManager reloaded(fixtureConfig(tmp.path(), QStringLiteral("valid")));
        QString err;
        CHECK(reloaded.loadState(&err));
        CHECK(reloaded.hasPendingRelease());
        CHECK(!reloaded.applyPendingRestartInstall(QString(), exe, safetyState(), &err));
        CHECK_MSG(err.contains(QStringLiteral("no longer matches")), err);
        // Nothing was replaced by the refused install.
        CHECK(readAll(exe) == "old-binary");
    }
}

// A restart lands in a fresh process. The parent stages a release, opts in,
// then the child finishes the install from durable state alone.
static void testRestartInstallSurvivesProcessRestart()
{
    QTemporaryDir tmp;
    const QString app = tmp.path() + "/app";
    QDir().mkpath(app + "/chainstate");
    const QString exe = app + "/triangles-qt";
    writeAll(exe, "old-binary");
    writeAll(app + "/wallet.dat", "seed-keys-do-not-touch");

    const QString caseName = QStringLiteral("valid");
    QString expectedVersion;
    QString expectedSha256;
    {
        UpdateManager mgr(fixtureConfig(tmp.path(), caseName));
        QString err;
        CHECK(mgr.loadState(&err));
        CHECK_MSG(mgr.setInstallOnRestart(true, &err), err);
        Release rel;
        bool available = false;
        CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
        CHECK(available);
        QString staged;
        CHECK_MSG(mgr.downloadUpdate(rel, &staged, &err), err);
        // The offered release must be durable, not just in memory.
        CHECK(mgr.hasPendingRelease());
        CHECK(mgr.pendingRelease().versionString == rel.versionString);
        expectedVersion = rel.versionString;
        expectedSha256 = rel.sha256;
    }

    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                QStringList{QStringLiteral("--child-restart-install"), tmp.path(), caseName, exe,
                            expectedVersion, expectedSha256});
    CHECK(child.waitForFinished(30000));
    CHECK(child.exitStatus() == QProcess::NormalExit);
    CHECK(child.exitCode() == 0);
    if (child.exitCode() != 0) {
        std::fprintf(stderr, "child output: %s\n%s\n", qPrintable(QString::fromUtf8(child.readAllStandardOutput())),
                     qPrintable(QString::fromUtf8(child.readAllStandardError())));
    }
    // The child installed the verified payload into the parent's exe.
    CHECK(readAll(exe) != "old-binary");
    CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");
}

// Two branches that only the restart hook can reach, both of which must fail
// closed rather than replace anything:
//   - the staged payload is gone after the restart (staging dir was cleaned)
//   - a caller supplies its own staged path while the persisted release is no
//     longer authenticated (re-authentication is unconditional now)
static void testRestartInstallFailsClosed()
{
    QTemporaryDir tmp;
    const QString app = tmp.path() + "/app";
    QDir().mkpath(app + "/chainstate");
    const QString exe = app + "/triangles-qt";
    writeAll(exe, "old-binary");
    writeAll(app + "/wallet.dat", "seed-keys-do-not-touch");

    UpdateManager mgr(fixtureConfig(tmp.path(), QStringLiteral("valid")));
    QString err;
    CHECK(mgr.loadState(&err));
    CHECK_MSG(mgr.setInstallOnRestart(true, &err), err);
    Release rel;
    bool available = false;
    CHECK_MSG(mgr.checkForUpdates(&rel, &available, &err), err);
    CHECK(available);
    QString staged;
    CHECK_MSG(mgr.downloadUpdate(rel, &staged, &err), err);
    CHECK(QFile::exists(staged));

    // Vanished payload: the recovered path does not exist, so the hook reports
    // it instead of installing over nothing.
    CHECK(QFile::remove(staged));
    CHECK(!QFile::exists(staged));
    CHECK(!mgr.applyPendingRestartInstall(QString(), exe, safetyState(), &err));
    CHECK_MSG(err.contains(QStringLiteral("staged payload is gone")), err);
    CHECK(readAll(exe) == "old-binary");

    // Re-stage, then tamper the durable record of the release. A caller that
    // hands in a staged path must still be re-authenticated, not trusted.
    CHECK_MSG(mgr.downloadUpdate(rel, &staged, &err), err);
    const QString statePath = tmp.path() + "/updates/state.json";
    QFile sf(statePath);
    CHECK(sf.open(QIODevice::ReadOnly));
    QJsonObject state = QJsonDocument::fromJson(sf.readAll()).object();
    sf.close();
    QJsonObject pr = state.value(QStringLiteral("pending_release")).toObject();
    CHECK(!pr.isEmpty());
    pr.insert(QStringLiteral("sha256"), QString(64, QLatin1Char('0')));
    state.insert(QStringLiteral("pending_release"), pr);
    writeAll(statePath, QJsonDocument(state).toJson(QJsonDocument::Compact));

    UpdateManager reloaded(fixtureConfig(tmp.path(), QStringLiteral("valid")));
    CHECK(reloaded.loadState(&err));
    CHECK(reloaded.hasPendingRelease());
    CHECK(!reloaded.applyPendingRestartInstall(staged, exe, safetyState(), &err));
    CHECK_MSG(err.contains(QStringLiteral("no longer matches")), err);
    CHECK(readAll(exe) == "old-binary");
    CHECK(readAll(app + "/wallet.dat") == "seed-keys-do-not-touch");
}

// A genuine process boundary: the child carries nothing over except durable
// state, so the restart hook must finish the install from the persisted
// pending release alone.
static int childRestartInstall(const QStringList &args)
{
    // args: [0]=program [1]=flag [2]=profileDir [3]=caseName [4]=exePath
    //       [5]=expectedVersion [6]=expectedSha256
    if (args.size() < 7) {
        std::fprintf(stderr, "child: expected 5 arguments after --child-restart-install\n");
        return 2;
    }
    UpdateManager mgr(fixtureConfig(args.at(2), args.at(3)));
    QString err;
    if (!mgr.loadState(&err)) {
        std::fprintf(stderr, "child: loadState failed: %s\n", qPrintable(err));
        return 1;
    }
    if (!mgr.installOnRestartEnabled()) {
        std::fprintf(stderr, "child: install-on-restart preference did not survive the restart\n");
        return 1;
    }
    if (!mgr.hasPendingRelease()) {
        std::fprintf(stderr, "child: pending release did not survive the restart\n");
        return 1;
    }
    const Release rel = mgr.pendingRelease();
    if (rel.versionString != args.at(5) || rel.sha256 != args.at(6)) {
        std::fprintf(stderr, "child: persisted release identity mismatch\n");
        return 1;
    }
    // No staged path handed in: the hook must recover it from state.
    if (!mgr.applyPendingRestartInstall(QString(), args.at(4), safetyState(), &err)) {
        std::fprintf(stderr, "child: applyPendingRestartInstall failed: %s\n", qPrintable(err));
        return 1;
    }
    std::printf("child: restart install completed from durable state only\n");
    std::printf("child-restart-install: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.value(1) == QLatin1String("--child-restart-install"))
        return childRestartInstall(args);
    if (!QFileInfo::exists(verifierPath())) {
        std::fprintf(stderr, "verifier helper not found: %s\n", qPrintable(verifierPath()));
        return 2;
    }
    testRestartInstallGate();
    testRestartInstallFailsClosed();
    testRestartInstallSurvivesProcessRestart();
    std::printf("restart-install gate: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}