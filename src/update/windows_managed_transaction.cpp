// Distributed under the MIT/X11 software license; see COPYING.
#include "windows_managed_transaction.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

namespace update {
namespace {
bool refuse(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
QString path(const QString& s) { return QDir::cleanPath(QDir::fromNativeSeparators(s)); }
std::wstring win(const QString& s) { return QDir::toNativeSeparators(s).toStdWString(); }
bool equal(const QString& a, const QString& b) {
    return a.compare(b, Qt::CaseInsensitive) == 0;
}
bool inside(const QString& item, const QString& root) {
    return equal(item, root) || item.startsWith(root.endsWith('/') ? root : root + '/', Qt::CaseInsensitive);
}
bool overlap(const QString& a, const QString& b) { return inside(a,b) || inside(b,a); }
bool hex64(const QString& s) {
    return QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(s).hasMatch();
}
bool localAbsolute(const QString& p) {
    return QRegularExpression(QStringLiteral("^[A-Za-z]:/")).match(p).hasMatch()
        && p == path(p) && !p.mid(2).contains(':'); 
}
// Windows absence must distinguish an actual missing path from denied access.
bool absent(const QString& p) {
    if (GetFileAttributesW(win(p).c_str()) != INVALID_FILE_ATTRIBUTES)
        return false;
    const DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}
bool safeExistingDirectory(const QString& p)
{
    QString current = p;
    while (true) {
        const DWORD attrs = GetFileAttributesW(win(current).c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)
            || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        const QString parent = path(QFileInfo(current).absolutePath());
        if (equal(parent, current))
            break;
        current = parent;
    }
    return equal(path(QFileInfo(p).canonicalFilePath()), p);
}
bool safeRelative(const QString& rel)
{
    if (rel.isEmpty() || rel != path(rel) || QDir::isAbsolutePath(rel) || rel.contains('\\'))
        return false;
    for (const QString& component : rel.split('/')) {
        if (component.isEmpty() || component == "." || component == ".."
            || component.endsWith('.') || component.endsWith(' ')
            || !QRegularExpression(QStringLiteral("^[A-Za-z0-9._ -]+$")).match(component).hasMatch())
            return false;
        const QString stem = component.section('.', 0, 0).toUpper();
        if (QRegularExpression(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$")).match(stem).hasMatch())
            return false;
    }
    return true;
}
bool validInventory(const QList<ManagedFile>& inventory, QMap<QString, ManagedFile>& files,
                    QSet<QString>& dirs)
{
    if (inventory.isEmpty())
        return false;
    QSet<QString> folded;
    for (const auto& f : inventory) {
        if (!safeRelative(f.relativePath) || !hex64(f.sha256)
            || folded.contains(f.relativePath.toCaseFolded()))
            return false;
        folded.insert(f.relativePath.toCaseFolded());
        files.insert(f.relativePath, f);
        QString parent = f.relativePath.section('/', 0, -2);
        while (!parent.isEmpty() && parent != f.relativePath) {
            dirs.insert(parent);
            if (!parent.contains('/')) break;
            parent = parent.section('/', 0, -2);
        }
    }
    for (const auto& d : dirs)
        if (folded.contains(d.toCaseFolded()))
            return false;
    return true;
}
bool checkFile(const QString& p, const ManagedFile& file)
{
    const DWORD attrs = GetFileAttributesW(win(p).c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
        || (attrs & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    QFile in(p);
    if (!in.open(QIODevice::ReadOnly) || static_cast<quint64>(in.size()) != file.length)
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&in) && QString::fromLatin1(hash.result().toHex()) == file.sha256;
}
// Native enumeration distinguishes empty directories from I/O/permission
// failures and rejects reparse points rather than following them.
bool enumerate(const QString& root, const QString& relative, const QMap<QString,ManagedFile>& files,
               const QSet<QString>& dirs, QSet<QString>& observed)
{
    const QString dir = relative.isEmpty() ? root : root + '/' + relative;
    WIN32_FIND_DATAW item{};
    HANDLE handle = FindFirstFileW(win(dir + "/*").c_str(), &item);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    bool ok = true;
    do {
        const QString name = QString::fromWCharArray(item.cFileName);
        if (name == "." || name == "..")
            continue;
        const QString child = relative.isEmpty() ? name : relative + '/' + name;
        if (item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            ok = false;
        } else if (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = dirs.contains(child) && enumerate(root, child, files, dirs, observed);
        } else {
            const auto it = files.constFind(child);
            ok = it != files.constEnd() && !observed.contains(child)
                && checkFile(root + '/' + child, it.value());
            if (ok) observed.insert(child);
        }
        if (!ok) break;
    } while (FindNextFileW(handle, &item));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES)
        ok = false;
    FindClose(handle);
    return ok;
}
bool managedTree(const QString& root, const QList<ManagedFile>& inventory)
{
    QMap<QString,ManagedFile> files;
    QSet<QString> dirs, observed;
    return safeExistingDirectory(root) && validInventory(inventory, files, dirs)
        && enumerate(root, QString(), files, dirs, observed)
        && observed.size() == files.size();
}
QString parentOf(const ManagedDirectoryPlan& p) {
    return path(QFileInfo(p.installedDirectory).absolutePath());
}
QString backup(const ManagedDirectoryPlan& p) { return p.installedDirectory + ".rollback-" + p.nonce; }
QString failed(const ManagedDirectoryPlan& p) { return p.installedDirectory + ".failed-" + p.nonce; }
QString marker(const ManagedDirectoryPlan& p, const QString& name) {
    return parentOf(p) + "/.tri-update-" + p.nonce + "-" + name + ".json";
}
bool validPlanPaths(const ManagedDirectoryPlan& p, QString* error, bool helperOutside = true)
{
    const QString parent = parentOf(p);
    if (!hex64(p.nonce) || !localAbsolute(p.installedDirectory) || !localAbsolute(p.stagedDirectory)
        || !safeExistingDirectory(parent)
        || !equal(parentOf(p), path(QFileInfo(p.stagedDirectory).absolutePath()))
        || overlap(p.installedDirectory, p.stagedDirectory)
        || p.protectedDataDirectories.isEmpty())
        return refuse(error, "invalid application transaction paths");
    const QStringList roots{p.installedDirectory, p.stagedDirectory, backup(p), failed(p)};
    const QString helper = path(QCoreApplication::applicationFilePath());
    if (!localAbsolute(helper))
        return refuse(error, "cannot identify transaction helper path");
    for (int i = 0; i < roots.size(); ++i) {
        if (helperOutside && inside(helper, roots[i]))
            return refuse(error, "transaction helper must run outside application directories");
        for (int j = i+1; j < roots.size(); ++j)
            if (overlap(roots[i], roots[j])) return refuse(error,"application paths overlap");
        if (!absent(roots[i]) && !safeExistingDirectory(roots[i]))
            return refuse(error,"unsafe or inaccessible application directory");
    }
    for (const QString& data : p.protectedDataDirectories) {
        if (!localAbsolute(data) || !safeExistingDirectory(data))
            return refuse(error, "invalid protected data directory");
        for (const QString& root : roots)
            if (overlap(root, data)) return refuse(error,"application overlaps protected data");
        if (inside(parent, data))
            return refuse(error,"transaction journal would be inside protected data");
    }
    QMap<QString,ManagedFile> files;
    QSet<QString> dirs;
    if (!validInventory(p.installedInventory, files, dirs))
        return refuse(error,"invalid installed-file inventory");
    files.clear(); dirs.clear();
    if (!validInventory(p.stagedInventory, files, dirs))
        return refuse(error,"invalid staged-file inventory");
    return true;
}
QJsonArray inventoryJson(const QList<ManagedFile>& list) {
    QMap<QString,ManagedFile> sorted;
    for (const auto& f : list) sorted.insert(f.relativePath,f);
    QJsonArray result;
    for (const auto& f : sorted)
        result.append(QJsonObject{{"path",f.relativePath},{"sha256",f.sha256},
                                  {"length",QString::number(f.length)}});
    return result;
}
QByteArray planRecord(const ManagedDirectoryPlan& p, const QString& phase)
{
    QJsonArray data;
    for (const auto& d : p.protectedDataDirectories) data.append(d);
    return QJsonDocument(QJsonObject{{"schema",1},{"phase",phase},{"nonce",p.nonce},
        {"installed",p.installedDirectory},{"staged",p.stagedDirectory},
        {"protected",data},{"old",inventoryJson(p.installedInventory)},
        {"new",inventoryJson(p.stagedInventory)}}).toJson(QJsonDocument::Compact);
}
bool markerMatches(const ManagedDirectoryPlan& p, const QString& phase)
{
    const QString m = marker(p,phase);
    const DWORD attrs = GetFileAttributesW(win(m).c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))
        return false;
    const QByteArray expected = planRecord(p,phase);
    QFile file(m);
    return file.open(QIODevice::ReadOnly) && file.size() == expected.size()
        && file.readAll() == expected;
}
bool createMarker(const ManagedDirectoryPlan& p, const QString& phase)
{
    const QByteArray bytes = planRecord(p,phase);
    HANDLE h = CreateFileW(win(marker(p,phase)).c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h,bytes.constData(),static_cast<DWORD>(bytes.size()),&written,nullptr)
        && written == static_cast<DWORD>(bytes.size()) && FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}
class TransactionLock {
public:
    explicit TransactionLock(const ManagedDirectoryPlan& p) {
        const QString filename = p.installedDirectory + ".tri-update-lock";
        m_handle = CreateFileW(win(filename).c_str(), GENERIC_READ|GENERIC_WRITE, 0,nullptr,
                    OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (m_handle != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(m_handle,&info)
                || info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) {
                CloseHandle(m_handle); m_handle = INVALID_HANDLE_VALUE;
            }
        }
    }
    ~TransactionLock() { if (valid()) CloseHandle(m_handle); }
    bool valid() const { return m_handle != INVALID_HANDLE_VALUE; }
private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
};
bool renameExclusive(const QString& source, const QString& destination)
{
    return safeExistingDirectory(source) && absent(destination)
        && MoveFileExW(win(source).c_str(),win(destination).c_str(),MOVEFILE_WRITE_THROUGH);
}
} // namespace
bool validateManagedStagingPlan(const ManagedDirectoryPlan& plan, QString* error)
{
    return validPlanPaths(plan,error,false);
}
bool verifyManagedDirectory(const QString& directory, const QList<ManagedFile>& inventory)
{
    return managedTree(directory,inventory);
}
WindowsManagedTransaction::WindowsManagedTransaction(const ManagedDirectoryPlan& plan)
    : m_plan(plan) {}
QString WindowsManagedTransaction::backupDirectory() const { return backup(m_plan); }
QString WindowsManagedTransaction::failedDirectory() const { return failed(m_plan); }

bool WindowsManagedTransaction::prepare(QString* error) const
{
    const auto& p = m_plan;
    if (!validPlanPaths(p,error)) return false;
    TransactionLock lock(p);
    if (!lock.valid()) return refuse(error,"another transaction is active");
    if (!absent(backup(p)) || !absent(failed(p))
        || !managedTree(p.installedDirectory,p.installedInventory)
        || !managedTree(p.stagedDirectory,p.stagedInventory))
        return refuse(error,"unexpected application files or transaction destination");
    return createMarker(p,"prepared") || refuse(error,"cannot create durable transaction journal");
}

bool WindowsManagedTransaction::activatePrepared(QString* error) const
{
    const auto& p = m_plan;
    if (!validPlanPaths(p,error)) return false;
    TransactionLock lock(p);
    if (!lock.valid()) return refuse(error,"another transaction is active");
    if (!markerMatches(p,"prepared") || !absent(marker(p,"committed"))
        || !absent(backup(p)) || !absent(failed(p))
        || !managedTree(p.installedDirectory,p.installedInventory)
        || !managedTree(p.stagedDirectory,p.stagedInventory))
        return refuse(error,"transaction state or managed inventory changed");
    if (!renameExclusive(p.installedDirectory,backup(p)))
        return refuse(error,"cannot move existing application; unchanged");
    if (!managedTree(backup(p),p.installedInventory))
        return refuse(error,"backup verification failed; both trees retained for recovery");
    if (!renameExclusive(p.stagedDirectory,p.installedDirectory)) {
        if (managedTree(backup(p),p.installedInventory) && absent(p.installedDirectory))
            renameExclusive(backup(p),p.installedDirectory);
        return refuse(error,"cannot activate staged app; recovery may be required");
    }
    if (!managedTree(p.installedDirectory,p.stagedInventory)
        || !managedTree(backup(p),p.installedInventory))
        return refuse(error,"post-activation inventory failed; do not launch");
    return createMarker(p,"activated") || refuse(error,"cannot persist activation; recover before launch");
}

bool WindowsManagedTransaction::confirm(QString* error) const
{
    const auto& p = m_plan;
    if (!validPlanPaths(p,error)) return false;
    TransactionLock lock(p);
    if (!lock.valid()) return refuse(error,"another transaction is active");
    if (!markerMatches(p,"prepared") || !markerMatches(p,"activated")
        || !absent(p.stagedDirectory) || !absent(failed(p))
        || !managedTree(p.installedDirectory,p.stagedInventory)
        || !managedTree(backup(p),p.installedInventory))
        return refuse(error,"cannot confirm an unverified activation");
    // The caller additionally requires actual verified relaunch/health.
    // Keep the independently verified old installation; no deletion.
    return markerMatches(p,"committed") || createMarker(p,"committed")
        || refuse(error,"cannot persist confirmation");
}

bool WindowsManagedTransaction::recoverOrRollback(QString* error) const
{
    const auto& p = m_plan;
    if (!validPlanPaths(p,error)) return false;
    TransactionLock lock(p);
    if (!lock.valid()) return refuse(error,"another transaction is active");
    if (!markerMatches(p,"prepared")) return refuse(error,"transaction journal missing or changed");
    if (!absent(marker(p,"committed"))) {
        if (markerMatches(p,"committed") && managedTree(p.installedDirectory,p.stagedInventory)
            && managedTree(backup(p),p.installedInventory) && absent(p.stagedDirectory) && absent(failed(p)))
            return true;
        return refuse(error,"committed transaction state is ambiguous");
    }
    // A crash can occur between renames and markers. Infer only from exact
    // inventory and exclusive path presence; never overwrite or delete.
    if (managedTree(p.installedDirectory,p.installedInventory) && absent(backup(p))) {
        if ((managedTree(p.stagedDirectory,p.stagedInventory) && absent(failed(p)))
            || (absent(p.stagedDirectory) && managedTree(failed(p),p.stagedInventory)))
            return true;
        return refuse(error,"old application restored but alternate state is ambiguous");
    }
    if (!managedTree(backup(p),p.installedInventory))
        return refuse(error,"verified old application backup unavailable");
    if (managedTree(p.installedDirectory,p.stagedInventory) && absent(p.stagedDirectory) && absent(failed(p))) {
        if (!renameExclusive(p.installedDirectory,failed(p))
            || !managedTree(failed(p),p.stagedInventory))
            return refuse(error,"cannot preserve unconfirmed application for rollback");
    }
    if (absent(p.installedDirectory)
        && ((managedTree(p.stagedDirectory,p.stagedInventory) && absent(failed(p)))
            || (absent(p.stagedDirectory) && managedTree(failed(p),p.stagedInventory)))) {
        if (renameExclusive(backup(p),p.installedDirectory)
            && managedTree(p.installedDirectory,p.installedInventory))
            return true;
        return refuse(error,"rollback incomplete; retained copies");

    }
    return refuse(error,"ambiguous recovery state; no overwrite or deletion");
}
} // namespace update
#endif
