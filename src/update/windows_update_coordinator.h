// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_WINDOWS_UPDATE_COORDINATOR_H
#define TRIANGLES_WINDOWS_UPDATE_COORDINATOR_H
#ifdef _WIN32
#include "windows_managed_transaction.h"
#include "windows_shutdown_handoff.h"
#include <QStringList>
namespace update {
enum class ManagedUpdateResult { Refused, Installed, RolledBack, RecoveryRequired };

// Invoked only by the trusted detached coordinator after independent
// release, package and installed-inventory authentication. Consumes the
// inherited shutdown handles. No production caller is enabled until
// packaging, signing and launch-argument policy are reviewed.
ManagedUpdateResult runManagedWindowsUpdate(const ManagedDirectoryPlan& plan,
    HANDLE parent, HANDLE pipe, HANDLE ready, const ShutdownNonce& receipt,
    const QStringList& relaunchArguments, DWORD shutdownTimeout,
    DWORD startupTimeout, QString* error = nullptr);

// Called by the actual relaunched GUI only after opening its wallet and
// constructing the normal wallet window. The handle is inherited solely
// from the detached helper; this changes no wallet state.
bool notifyManagedUpdateReady(const QString& handleArgument);
}
#endif
#endif
