// Distributed under the MIT/X11 software license; see COPYING.
#ifdef _WIN32
#include "windows_update_launcher.h"
#include "windows_update_coordinator.h"
#include "clientversion.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>
#include <cstdio>

using namespace update;
namespace {
QString canonical(const QString& path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).canonicalFilePath()));
}
bool strings(const QJsonValue& value,QStringList& out) {
    if (!value.isArray() || value.toArray().size()>64) return false;
    for (const auto& row:value.toArray()) {
        if (!row.isString() || row.toString().contains(QChar(0))) return false;
        out.append(row.toString());
    }
    return true;
}
void report(const QString& profile,ManagedUpdateResult result,const QString& message) {
    QSaveFile file(QDir(profile).filePath("updates/last-managed-update.json"));
    if (!file.open(QIODevice::WriteOnly)) return;
    const QByteArray bytes=QJsonDocument(QJsonObject{{"result",int(result)},{"message",message}})
        .toJson(QJsonDocument::Compact);
    if (file.write(bytes)==bytes.size()) file.commit();
}
}
int main(int argc,char** argv)
{
    QCoreApplication qapp(argc,argv);
    // Shipping a coordinator does not enable installation; the same reviewed
    // compiled gate must be present in both the GUI and detached receiver.
    if (!UpdateManager::allowRestartInstall()) return 2;
    const auto args=qapp.arguments();
    if (args.size()!=7 || args[1]!="--update-shutdown-receiver") return 2;
    HANDLE parent=nullptr,pipe=nullptr,ready=nullptr;
    ShutdownNonce receipt{};
    if (!decodeShutdownReceiver(args[2].toStdString(),args[3].toStdString(),args[4].toStdString(),
                                args[5].toStdString(),parent,pipe,ready,receipt)) return 2;
    const auto request=QJsonDocument::fromJson(args[6].toUtf8());
    const auto obj=request.object();
    if (!request.isObject() || obj.size()!=6 || obj.value("schema").toInt()!=1) return 2;
    const QString app=obj.value("app").toString();
    const QString profile=obj.value("profile").toString();
    const QString nonce=obj.value("nonce").toString();
    const QString helper=canonical(qapp.applicationDirPath());
    if (app.isEmpty() || profile.isEmpty() || canonical(app)!=app || canonical(profile)!=profile
        || !isHex64(nonce) || helper.compare(app+".tri-coordinator-"+nonce,Qt::CaseInsensitive)!=0)
        return 2;
    ManagedDirectoryPlan plan;
    plan.installedDirectory=app;
    plan.nonce=nonce;
    plan.stagedDirectory=app+".tri-stage-"+nonce;
    QStringList relaunchArguments;
    if (!strings(obj.value("protected"),plan.protectedDataDirectories) ||
        !strings(obj.value("arguments"),relaunchArguments)
        || !plan.protectedDataDirectories.contains(profile,Qt::CaseInsensitive))
        return 2;
    const QString installed=QString("%1.%2.%3.%4").arg(CLIENT_VERSION_MAJOR)
        .arg(CLIENT_VERSION_MINOR).arg(CLIENT_VERSION_REVISION).arg(CLIENT_VERSION_BUILD);
    auto config=UpdateManager::defaultConfig(profile,app,installed);
    config.verifierPath=helper+"/tri-update-verifier.exe";
#if defined(TRIANGLES_UPDATE_INSECURE_TESTING)
    // Only the disposable test coordinator may use its local synthetic TUF repo.
    const QString fixture=qEnvironmentVariable("TRI_REAL_NSIS_REPO");
    if (!fixture.isEmpty()) {
        config.metadataUrl=QUrl::fromLocalFile(fixture+"/metadata/").toString();
        config.targetsUrl=QUrl::fromLocalFile(fixture+"/targets/").toString();
    }
#endif
    UpdateManager manager(config);
    QString error;
    if (!manager.loadState(&error) || !manager.hasPendingRelease()) return 3;
    const QString oldCache=managedInventoryCachePath(profile,installed);
    const QString newCache=managedInventoryCachePath(profile,manager.pendingRelease().versionString);
    if (oldCache.isEmpty() || newCache.isEmpty() ||
        !manager.prepareWindowsManagedPlan(&plan,oldCache,newCache,nullptr,&error)
        || !validateManagedStagingPlan(plan,&error)
        || !verifyManagedDirectory(plan.installedDirectory,plan.installedInventory)
        || !verifyManagedDirectory(plan.stagedDirectory,plan.stagedInventory))
        return 3;
    const auto runtime=managedCoordinatorRuntime(plan.installedInventory);
    if (runtime.isEmpty() || !verifyManagedDirectory(helper,runtime)) return 3;
    // Only now signal the exact inherited parent object ready to shut down.
    // The old process must then provide its positive nonce-bound receipt.
    const auto result=runManagedWindowsUpdate(plan,parent,pipe,ready,receipt,relaunchArguments,
                                               120000,120000,&error);
    report(profile,result,error);
    return result==ManagedUpdateResult::Installed ? 0 : 4;
}
#endif
