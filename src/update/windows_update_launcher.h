// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_WINDOWS_UPDATE_LAUNCHER_H
#define TRIANGLES_WINDOWS_UPDATE_LAUNCHER_H
#ifdef _WIN32
#include "updateclient.h"
#include "windows_managed_transaction.h"
#include <QStringList>
namespace update {
QString managedInventoryCachePath(const QString& profile,const QString& version);
QList<ManagedFile> managedCoordinatorRuntime(const QList<ManagedFile>& installed);
bool armWindowsManagedUpdate(UpdateManager& manager,
    const UpdateManager::Config& config,const QString& installer,
    const QStringList& protectedDirectories,const QStringList& originalArguments,
    const UpdateManager::SafetyStateProvider& safety,QString* error=nullptr);
}
#endif
#endif
