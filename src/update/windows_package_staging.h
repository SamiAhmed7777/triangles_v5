// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_WINDOWS_PACKAGE_STAGING_H
#define TRIANGLES_WINDOWS_PACKAGE_STAGING_H
#ifdef _WIN32
#include "updateclient.h"
#include "windows_managed_transaction.h"

namespace update {
// Stage a previously authenticated exact release into the nonce-derived
// same-volume sibling. No installed app, registry, wallet or protected data
// changes. Caller must supply independently authenticated inventories.
bool stageWindowsInstaller(const Release& release, const QString& verifiedInstaller,
    const ManagedDirectoryPlan& plan, QString* error = nullptr);
}
#endif
#endif
