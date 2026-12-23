// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_WINDOWS_MANAGED_TRANSACTION_H
#define TRIANGLES_WINDOWS_MANAGED_TRANSACTION_H
#ifdef _WIN32
#include <QList>
#include <QString>
#include <QStringList>

namespace update {
struct ManagedFile {
    QString relativePath;
    QString sha256;
    quint64 length;
};
struct ManagedDirectoryPlan {
    QString installedDirectory;
    QString stagedDirectory;
    QString nonce; // 64 lowercase hexadecimal characters from the trusted coordinator
    QStringList protectedDataDirectories;
    QList<ManagedFile> installedInventory;
    QList<ManagedFile> stagedInventory;
};

// Staging uses the same exact inventory and path validation, but does not
// require the foreground wallet to execute outside the installed app.
bool validateManagedStagingPlan(const ManagedDirectoryPlan& plan, QString* error = nullptr);
bool verifyManagedDirectory(const QString& directory, const QList<ManagedFile>& inventory);

// Application-only same-volume transaction. The coordinator must supply
// independently authenticated inventories from the existing managed install
// and the verified package, and secure clean-shutdown proof. This component
// never creates or reads a wallet, never launches a program, and never deletes
// an application directory. Old/failed copies are retained for recovery.
class WindowsManagedTransaction {
public:
    explicit WindowsManagedTransaction(const ManagedDirectoryPlan& plan);
    QString backupDirectory() const;
    QString failedDirectory() const;
    bool prepare(QString* error = nullptr) const;
    bool activatePrepared(QString* error = nullptr) const;
    bool confirm(QString* error = nullptr) const;
    bool recoverOrRollback(QString* error = nullptr) const;
private:
    ManagedDirectoryPlan m_plan;
};
}
#endif
#endif
