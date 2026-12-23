// Distributed under the MIT/X11 software license; see COPYING.
#include "windows_package_staging.h"
#ifdef _WIN32
#include "windows_shutdown_handoff.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <vector>
#include <memory>
namespace update {
namespace {
struct Handle {
    explicit Handle(HANDLE v) : value(v) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    HANDLE value;
};
std::wstring native(const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); }
bool lockAncestors(const QString& path,std::vector<std::unique_ptr<Handle>>& locks)
{
    QString dir=QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absolutePath()));
    while (!QDir(dir).isRoot()) {
        auto h=std::make_unique<Handle>(CreateFileW(native(dir).c_str(),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (h->value==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h->value,&info)
            || !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)
            || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        locks.push_back(std::move(h));
        const auto parent=QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(dir).absolutePath()));
        if (parent==dir) return false;
        dir=parent;
    }
    return true;
}
bool validHeldPackage(HANDLE file,const Release& release)
{
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    if (file==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file,&info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))
        || info.nNumberOfLinks!=1 || !GetFileSizeEx(file,&size) || size.QuadPart<=0
        || quint64(size.QuadPart)!=release.length)
        return false;
    QCryptographicHash sha(QCryptographicHash::Sha256);
    char buffer[65536];
    DWORD read=0;
    quint64 total=0;
    do {
        if (!ReadFile(file,buffer,sizeof(buffer),&read,nullptr)) return false;
        if (read) sha.addData(buffer,int(read));
        total+=read;
        if (total>release.length) return false;
    } while(read);
    return total==release.length && QString::fromLatin1(sha.result().toHex())==release.sha256;
}
bool missing(const QString& path) {
    if (GetFileAttributesW(native(path).c_str())!=INVALID_FILE_ATTRIBUTES) return false;
    const auto e=GetLastError();
    return e==ERROR_FILE_NOT_FOUND || e==ERROR_PATH_NOT_FOUND;
}
}
bool stageWindowsInstaller(const Release& release, const QString& installer,
    const ManagedDirectoryPlan& plan, QString* error)
{
    auto refuse=[&](const char* message) {
        if (error) *error=QString::fromLatin1(message);
        return false;
    };
    if (release.product!="triangles_v5" || release.channel!="stable" ||
        release.platform!="windows-x64" || release.package!="nsis"
        || !checkPackageTargetName(release.platform,release.package,release.versionString,release.targetName,false)
        || release.length==0 || release.length>kMaxTargetBytes || !isHex64(release.sha256)
        || QFileInfo(installer).fileName()!=release.targetName ||
        !QFileInfo(installer).isAbsolute() || installer.contains('"')
        || installer.mid(2).contains(':') || installer.size()<3 || installer[1]!=':')
        return refuse("stage input is not an authenticated Classic Windows package");
    if (!validateManagedStagingPlan(plan,error))
        return false;
    if (plan.stagedDirectory!=plan.installedDirectory+".tri-stage-"+plan.nonce
        || !missing(plan.stagedDirectory))
        return refuse("stage destination is not the fresh nonce-derived sibling");
    const QString tempRoot=QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(QDir::tempPath()).canonicalFilePath()));
    if (tempRoot.isEmpty()) return refuse("cannot identify temporary extraction root");
    const QString extracted=tempRoot+"/TRI-Classic-Stage-"+plan.nonce;
    for (const auto& protectedRoot:plan.protectedDataDirectories) {
        if (extracted.compare(protectedRoot,Qt::CaseInsensitive)==0
            || extracted.startsWith(protectedRoot+'/',Qt::CaseInsensitive)
            || protectedRoot.startsWith(extracted+'/',Qt::CaseInsensitive))
            return refuse("temporary extraction overlaps protected data");
    }
    if (!missing(extracted)) return refuse("temporary extraction destination already exists");
    // Hold this exact installer byte object across process launch and exit.
    // Denying write/delete means a downloaded-path race cannot swap it after
    // hashing. Only the signed package is executed, with the fixed stage
    // switch and no caller-controlled output path.
    std::vector<std::unique_ptr<Handle>> ancestorLocks;
    if (!lockAncestors(installer,ancestorLocks) || !lockAncestors(plan.stagedDirectory,ancestorLocks))
        return refuse("unsafe package or stage parent path");
    const auto exe=native(installer);
    Handle held(CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if (!validHeldPackage(held.value,release)) return refuse("installer bytes do not match signed release");
    std::wstring command=L"\""+exe+L"\" /S /TRI_STAGE_ONLY="+plan.nonce.toStdWString();
    STARTUPINFOW startup{}; startup.cb=sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                        nullptr,nullptr,&startup,&child))
        return refuse("cannot launch authenticated stage extraction");
    Handle process(child.hProcess), thread(child.hThread);
    if (WaitForSingleObject(process.value,120000)!=WAIT_OBJECT_0)
        return refuse("installer extraction did not complete; no application files changed");
    DWORD status=1;
    if (!GetExitCodeProcess(process.value,&status) || status!=0)
        return refuse("installer stage extraction refused");
    if (!verifyManagedDirectory(extracted,plan.stagedInventory))
        return refuse("extracted package does not match signed managed inventory");
    // TEMP may be on a different volume. Never move it over the installed
    // application: copy exact managed files into a freshly created sibling,
    // then revalidate the complete tree before allowing shutdown.
    if (!CreateDirectoryW(native(plan.stagedDirectory).c_str(),nullptr))
        return refuse("cannot create exclusive application staging sibling");
    QSet<QString> dirs;
    dirs.insert(QString());
    for (const auto& file:plan.stagedInventory) {
        const auto parts=file.relativePath.split('/');
        QString dir;
        for (int at=0;at+1<parts.size();++at) {
            dir=dir.isEmpty()?parts[at]:dir+'/'+parts[at];
            if (!dirs.contains(dir)) {
                if (!CreateDirectoryW(native(plan.stagedDirectory+'/'+dir).c_str(),nullptr))
                    return refuse("cannot create exclusive managed stage directory");
                dirs.insert(dir);
            }
        }
        if (!CopyFileW(native(extracted+'/'+file.relativePath).c_str(),
                       native(plan.stagedDirectory+'/'+file.relativePath).c_str(),TRUE))
            return refuse("cannot copy signed managed file to sibling stage");
    }
    if (!verifyManagedDirectory(plan.stagedDirectory,plan.stagedInventory))
        return refuse("same-volume stage does not match signed managed inventory");
    return true;
}
}
#endif
