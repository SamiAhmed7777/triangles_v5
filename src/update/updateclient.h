#ifndef TRIANGLES_UPDATE_CLIENT_H
#define TRIANGLES_UPDATE_CLIENT_H

#include "updatepolicy.h"
#ifdef _WIN32
#include "windows_managed_transaction.h"
#endif

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <functional>

namespace update {

struct Release {
    Version version;
    QString versionString;
    QString targetName;
    QString sha256;
    QString product;
    QString channel;
    QString platform;
    QString package;
    quint64 length = 0;
};

/// Classic wallet update manager.
///
/// Authentication is performed by the native `tri-update-verifier` helper,
/// which embeds the maintained AWS Labs `tough` TUF 1.x client (there is no
/// maintained C++ TUF client). This class enforces the shared post-auth
/// policy, durable high-water mark, private staging, explicit install
/// approval, rollback and data preservation.
class UpdateManager : public QObject
{
    Q_OBJECT
public:
    struct Config {
        QString profileDir;   // app data/profile dir; updates/ lives here
        QString appDir;       // install dir (trust root / verifier lookup)
        QString verifierPath; // explicit helper path (tests/ops)
        QString trustRoot;    // installed trusted root metadata (out-of-band)
        QString metadataUrl;
        QString targetsUrl;
        QString platform;
        QString package;     // exact supported release format (synthetic tests configure package explicitly)
        QString installed;
    };

    explicit UpdateManager(const Config &cfg, QObject *parent = nullptr);
    ~UpdateManager() override;

    static Config defaultConfig(const QString &profileDir, const QString &appDir,
                                const QString &installedVersion);
    static QString backupPath(const QString &exePath);
    static QString backupDigestPath(const QString &backupPath);

    /// Live wallet state, queried through the provider at the moment an
    /// install/rollback decision is made. Callers must wire this to the core;
    /// a missing provider fails closed rather than silently disabling guards.
    struct SafetyState {
        bool broadcastBusy = false;
        bool stakingTransition = false;
        bool walletWriting = false;
        bool dbShuttingDown = false;
    };
    using SafetyStateProvider = std::function<SafetyState()>;

    /// True only when the build explicitly opted into test overrides
    /// (CMake test target defines TRIANGLES_UPDATE_INSECURE_TESTING).
    /// Explicitly opted-in test builds may point the updater at non-https
    /// (file:) fixture repositories and override the verifier path via
    /// TRIANGLES_UPDATE_VERIFIER; other builds are https-only and use only
    /// the installed helper, independent of QT_DEBUG/QT_NO_DEBUG quirks.
    static constexpr bool allowInsecureUpdateConfig()
    {
#if defined(TRIANGLES_UPDATE_INSECURE_TESTING)
        return true;
#else
        return false;
#endif
    }

    /// True only when the build explicitly opted into the independently-reviewed
    /// restart-install gate (the CMake test target defines
    /// TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED). Disabled by default: per the
    /// operator directive and UPDATE-SECURITY.md, unattended installation stays
    /// off until signing, platform packaging and clean-shutdown behavior are
    /// independently reviewed and validated. Production builds never define it.
    static constexpr bool allowRestartInstall()
    {
#if defined(TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED)
        return true;
#else
        return false;
#endif
    }

    /// True when metadata/targets URLs satisfy the build's transport policy:
    /// https always; file: only when allowInsecure (explicit insecure-testing opt-in).
    static bool repositorySchemeAllowed(const QString &metadataUrl, const QString &targetsUrl,
                                        bool allowInsecure, QString *err = nullptr);

    QString statePath() const;
    QString stagingDir() const;
    QString highWater() const { return m_highWater; }
    bool stateCorrupt() const { return m_corrupt; }
    bool backgroundDownload() const { return m_background; }
    bool installOnRestartEnabled() const { return m_installOnRestart; }
    /// True when an authenticated release is ready to install. Persisted
    /// (and revalidated on load), so it survives a real process restart.
    bool hasPendingRelease() const { return m_haveRelease; }
    Release pendingRelease() const { return m_release; }
    bool isDownloading() const { return m_proc != nullptr; }

    bool loadState(QString *err = nullptr);
    bool saveState(QString *err = nullptr);
    QString skippedVersion() const { return m_skipped; }
    bool setSkippedVersion(const QString &version, QString *err = nullptr);
    bool setBackgroundDownload(bool enabled, QString *err = nullptr);
    bool setInstallOnRestart(bool enabled, QString *err = nullptr);

    /// Authenticated check + policy + durable high-water record (before any
    /// staging). On success *available is true and *out is populated.
    bool checkForUpdates(Release *out, bool *available, QString *err = nullptr);

    /// Verified download into the private staging directory (synchronous).
    bool downloadUpdate(const Release &rel, QString *stagedPath, QString *err = nullptr,
                        const std::function<void(quint64, quint64)> &progress = {});

    /// Authenticate the exact installed or pending version inventory through
    /// current TUF metadata. Cache bytes remain untrusted until reverified.
    /// A missing cache can be fetched independently of the full installer.
    bool authenticateWindowsManagedInventory(const QString &version,
        const QString &cachedManifest, QByteArray *manifest, QString *err = nullptr);

#ifdef _WIN32
    /// Build both inventory lists for a trusted detached coordinator. The
    /// caller supplies only fixed installed/stage/protected paths and nonce;
    /// inventory bytes are independently authenticated by the verifier.
    bool prepareWindowsManagedPlan(ManagedDirectoryPlan *plan,
        const QString &installedManifestCache, const QString &pendingManifestCache,
        QByteArray *pendingManifest = nullptr, QString *err = nullptr);
#endif

    /// Async download for the GUI; emits downloadProgress/downloadFinished.
    void startDownload(const Release &rel);
    Release lastRelease() const { return m_release; }

    bool canInstall(const SafetyStateProvider &state, QString *err = nullptr) const;
    bool installUpdate(const QString &stagedPath, const QString &exePath,
                       const SafetyStateProvider &state, QString *err = nullptr);
    bool rollback(const QString &exePath, const SafetyStateProvider &state,
                  QString *err = nullptr);

    /// Startup hook for the opt-in restart-install mode. Installs the staged
    /// payload only when ALL of the following hold, else fails closed:
    ///   - the build opted into the reviewed gate (allowRestartInstall()),
    ///   - the persisted install_on_restart preference is enabled,
    ///   - an authenticated release is ready (hasPendingRelease()),
    ///   - installUpdate's live safety-state and replacement guards pass.
    /// The pending release is durable state: checkForUpdates() persists it and
    /// loadState() revalidates it, so a genuine process restart can finish the
    /// install instead of losing the authenticated release to memory.
    /// Disabled-by-default: production builds never define the gate, so this
    /// returns false with a clear reason and touches nothing.
    bool applyPendingRestartInstall(const QString &stagedPath, const QString &exePath,
                                    const SafetyStateProvider &state, QString *err = nullptr);

signals:
    void downloadProgress(quint64 received, quint64 total);
    void downloadFinished(bool ok, const QString &pathOrError);

private:
    bool runVerifier(const QStringList &args, QJsonObject *out, QString *err,
                     const std::function<void(quint64, quint64)> &progress = {});
    bool verifyStagedFile(const QString &path, const Release &rel, QString *err) const;
    bool writeStateDurable(const QJsonObject &obj, QString *err);
    /// Durable form of an authenticated release (persisted next to the
    /// high-water mark so a restart can finish the install).
    static QJsonObject releaseToJson(const Release &rel);
    /// Revalidates persisted release metadata field by field; any mismatch or
    /// missing field fails closed rather than trusting the file.
    static bool releaseFromJson(const QJsonObject &obj, Release *out, QString *err);
    QString effectiveHighWater() const;
    QString verifierPath() const;
    QStringList baseArgs() const;
    bool releaseMatchesConfig(const Release &rel, QString *err) const;
    bool requireReadyForStaging(const Release &rel, QString *err) const;
    /// Re-authenticates the persisted release against the CURRENT TUF metadata
    /// before a restart install touches anything. The persisted release came
    /// from a mutable state file; without this check a modified state file plus
    /// a staged payload could authorize an install the metadata no longer
    /// backs.
    bool reAuthenticatePendingRelease(QString *err);

    Config m_cfg;
    QString m_statePath;
    QString m_stagingDir;
    QString m_datastoreDir;
    QString m_highWater;
    QString m_skipped;
    quint64 m_lastCheck = 0;
    bool m_background = false;
    bool m_installOnRestart = false;
    bool m_corrupt = false;
    Release m_release;
    bool m_haveRelease = false;
    QProcess *m_proc = nullptr;
    QString m_pendingPath;
    QByteArray m_stderrBuf;
};

} // namespace update

#endif // TRIANGLES_UPDATE_CLIENT_H
