#ifndef TRIANGLES_UPDATE_CLIENT_H
#define TRIANGLES_UPDATE_CLIENT_H

#include "updatepolicy.h"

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
        QString package = QStringLiteral("package");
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

    /// True when metadata/targets URLs satisfy the build's transport policy:
    /// https always; file: only when allowInsecure (explicit insecure-testing opt-in).
    static bool repositorySchemeAllowed(const QString &metadataUrl, const QString &targetsUrl,
                                        bool allowInsecure, QString *err = nullptr);

    QString statePath() const;
    QString stagingDir() const;
    QString highWater() const { return m_highWater; }
    bool stateCorrupt() const { return m_corrupt; }
    bool backgroundDownload() const { return m_background; }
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

    /// Async download for the GUI; emits downloadProgress/downloadFinished.
    void startDownload(const Release &rel);
    Release lastRelease() const { return m_release; }

    bool canInstall(const SafetyStateProvider &state, QString *err = nullptr) const;
    bool installUpdate(const QString &stagedPath, const QString &exePath,
                       const SafetyStateProvider &state, QString *err = nullptr);
    bool rollback(const QString &exePath, const SafetyStateProvider &state,
                  QString *err = nullptr);

signals:
    void downloadProgress(quint64 received, quint64 total);
    void downloadFinished(bool ok, const QString &pathOrError);

private:
    bool runVerifier(const QStringList &args, QJsonObject *out, QString *err,
                     const std::function<void(quint64, quint64)> &progress = {});
    bool verifyStagedFile(const QString &path, const Release &rel, QString *err) const;
    bool writeStateDurable(const QJsonObject &obj, QString *err);
    QString effectiveHighWater() const;
    QString verifierPath() const;
    QStringList baseArgs() const;
    bool requireReadyForStaging(const Release &rel, QString *err) const;

    Config m_cfg;
    QString m_statePath;
    QString m_stagingDir;
    QString m_datastoreDir;
    QString m_highWater;
    QString m_skipped;
    quint64 m_lastCheck = 0;
    bool m_background = false;
    bool m_corrupt = false;
    Release m_release;
    bool m_haveRelease = false;
    QProcess *m_proc = nullptr;
    QString m_pendingPath;
    QByteArray m_stderrBuf;
};

} // namespace update

#endif // TRIANGLES_UPDATE_CLIENT_H
