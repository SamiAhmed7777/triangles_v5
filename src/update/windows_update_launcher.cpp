// Distributed under the MIT/X11 software license; see COPYING.
#include "windows_update_launcher.h"
#include "windows_package_staging.h"
#include "windows_shutdown_handoff.h"
#ifdef _WIN32
#include <bcrypt.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
namespace update {
namespace {
QString canonicalDir(const QString& path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).canonicalFilePath()));
}
std::wstring native(const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); }
bool saveNewCache(const QString& location,const QByteArray& bytes,QString* error) {
    if (!QDir().mkpath(QFileInfo(location).absolutePath())) {
        if (error) *error="cannot create protected inventory cache directory";
        return false;
    }
    HANDLE file=CreateFileW(native(location).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (file==INVALID_HANDLE_VALUE) {
        if (error) *error="cannot create exclusive signed inventory cache";
        return false;
    }
    DWORD written=0;
    const bool ok=bytes.size()>0 && bytes.size()<=1024*1024
        && WriteFile(file,bytes.constData(),DWORD(bytes.size()),&written,nullptr)
        && written==DWORD(bytes.size()) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok && error) *error="cannot durably write signed inventory cache";
    return ok;
}
}
QString managedInventoryCachePath(const QString& profile,const QString& version) {
    Version parsed;
    if (!parseVersion(4,version,parsed)) return {};
    return QDir(profile).filePath("updates/managed-"+version+".json");
}
QList<ManagedFile> managedCoordinatorRuntime(const QList<ManagedFile>& installed) {
    QList<ManagedFile> files;
    bool coordinator=false,verifier=false;
    for (const auto& file:installed) {
        if (file.relativePath.contains('/')) continue;
        const auto name=file.relativePath.toLower();
        if (name=="tri-update-coordinator.exe") coordinator=true;
        else if (name=="tri-update-verifier.exe") verifier=true;
        else if (!name.endsWith(".dll")) continue;
        files.append(file);
    }
    if (!coordinator || !verifier) files.clear();
    return files;
}
bool armWindowsManagedUpdate(UpdateManager& manager,
    const UpdateManager::Config& config,const QString& installer,
    const QStringList& protectedDirectories,const QStringList& originalArguments,
    const UpdateManager::SafetyStateProvider& safety,QString* error)
{
    auto refuse=[&](const char* why) {if (error) *error=why; return false;};
    if (!UpdateManager::allowRestartInstall()) return refuse("managed installation is not enabled in this build");
    if (!manager.canInstall(safety,error) || !manager.hasPendingRelease()) return false;
    const auto rel=manager.pendingRelease();
    const QString profile=canonicalDir(config.profileDir);
    const QString app=canonicalDir(config.appDir);
    if (profile.isEmpty() || app.isEmpty()
        || QCoreApplication::applicationDirPath().compare(app,Qt::CaseInsensitive)!=0)
        return refuse("wallet application/profile path cannot be identified");
    ManagedDirectoryPlan plan;
    plan.installedDirectory=app;
    for (const auto& path:protectedDirectories) {
        const auto canonical=canonicalDir(path);
        if (canonical.isEmpty()) return refuse("protected wallet data path unavailable");
        if (!plan.protectedDataDirectories.contains(canonical,Qt::CaseInsensitive))
            plan.protectedDataDirectories.append(canonical);
    }
    if (!plan.protectedDataDirectories.contains(profile,Qt::CaseInsensitive))
        plan.protectedDataDirectories.append(profile);
    ShutdownNonce nonce{};
    if (BCryptGenRandom(nullptr,nonce.data(),ULONG(nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
        return refuse("cannot create update transaction nonce");
    const QByteArray nonceBytes(reinterpret_cast<const char*>(nonce.data()),int(nonce.size()));
    plan.nonce=QString::fromLatin1(nonceBytes.toHex());
    plan.stagedDirectory=app+".tri-stage-"+plan.nonce;
    const QString oldCache=managedInventoryCachePath(profile,config.installed);
    const QString nextCache=managedInventoryCachePath(profile,rel.versionString);
    if (oldCache.isEmpty() || nextCache.isEmpty()) return refuse("invalid update version");
    if (!QFileInfo::exists(oldCache)) {
        QByteArray authenticated;
        if (!manager.authenticateWindowsManagedInventory(config.installed,QString(),&authenticated,error)
            || !saveNewCache(oldCache,authenticated,error)) return false;
    }
    const bool nextPresent=QFileInfo::exists(nextCache);
    QByteArray next;
    if (!manager.prepareWindowsManagedPlan(&plan,oldCache,nextPresent?nextCache:QString(),&next,error))
        return false;
    if (!nextPresent && !saveNewCache(nextCache,next,error)) return false;
    if (!validateManagedStagingPlan(plan,error)
        || !verifyManagedDirectory(app,plan.installedInventory))
        return refuse("installed application no longer matches its signed inventory");
    const auto runtime=managedCoordinatorRuntime(plan.installedInventory);
    if (runtime.isEmpty()) return refuse("installed release lacks authenticated coordinator runtime");
    if (!stageWindowsInstaller(rel,installer,plan,error)) return false;
    // The receiver cannot execute from an application directory it will
    // rename. Copy only authenticated managed runtime files into a fresh
    // sibling; never overwrite a previous coordinator or wallet directory.
    const QString helper=app+".tri-coordinator-"+plan.nonce;
    if (!CreateDirectoryW(native(helper).c_str(),nullptr))
        return refuse("cannot create exclusive detached coordinator directory");
    for (const auto& file:runtime) {
        if (!CopyFileW(native(app+'/'+file.relativePath).c_str(),
                       native(helper+'/'+file.relativePath).c_str(),TRUE))
            return refuse("cannot copy authenticated coordinator runtime");
    }
    if (!verifyManagedDirectory(helper,runtime))
        return refuse("detached coordinator runtime differs from signed inventory");
    // Repeat live busy check immediately before arming shutdown.
    if (!manager.canInstall(safety,error)) return false;
    QJsonArray data,arguments;
    for (const auto& path:plan.protectedDataDirectories) data.append(path);
    for (const auto& arg:originalArguments) {
        if (arg.startsWith("-tri-update-ready",Qt::CaseInsensitive)
            || arg.startsWith("--tri-update-ready",Qt::CaseInsensitive)) continue;
        arguments.append(arg);
    }
    const auto request=QJsonDocument(QJsonObject{{"schema",1},{"app",app},{"profile",profile},
        {"nonce",plan.nonce},{"protected",data},{"arguments",arguments}}).toJson(QJsonDocument::Compact);
    if (request.size()>16000) return refuse("wallet launch arguments exceed safe relaunch bound");
    auto& session=classicWindowsUpdateHandoff();
    if (!session.launchReceiver(native(helper+"/tri-update-coordinator.exe"),
        {QString::fromUtf8(request).toStdWString()},120000))
        return refuse("authenticated update coordinator did not become ready");
    return true;
}
}
#endif
