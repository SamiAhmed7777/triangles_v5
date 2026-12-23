// Distributed under the MIT/X11 software license; see COPYING.
#include "windows_update_coordinator.h"
#ifdef _WIN32
#include <QDir>
#include <QFileInfo>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
namespace update {
namespace {
class Handle {
public:
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE value;
};
std::wstring quote(const std::wstring& value)
{
    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (const auto c : value) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            result.append(backslashes * 2 + 1, L'\\');
            result += c; backslashes = 0;
        } else {
            result.append(backslashes, L'\\');
            result += c; backslashes = 0;
        }
    }
    result.append(backslashes * 2, L'\\');
    return result + L"\"";
}
constexpr auto readyPrefix = "-tri-update-ready=";
enum class Launch { Healthy, NotStarted, Exited, Unknown };
Launch relaunch(const QString& exe, const QStringList& args, DWORD timeout, bool requireReady)
{
    if (timeout == 0 || timeout > 120000) return Launch::NotStarted;
    const auto path = QDir::toNativeSeparators(exe).toStdWString();
    auto command = quote(path);
    for (const auto& arg : args) {
        if (arg.contains(QChar(0)) || arg.startsWith(readyPrefix, Qt::CaseInsensitive)
            || arg.startsWith("--tri-update-ready", Qt::CaseInsensitive))
            return Launch::NotStarted;
        command += L" " + quote(arg.toStdWString());
    }
    if (!requireReady) {
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE,
                            0, nullptr, nullptr, &startup, &child))
            return Launch::NotStarted;
        Handle process(child.hProcess), thread(child.hThread);
        return Launch::Unknown; // Old release start requested, not proven ready.
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle event(CreateEventW(&sa, TRUE, FALSE, nullptr));
    if (!event.value) return Launch::NotStarted;
    command += L" " + quote(L"-tri-update-ready=" +
        std::to_wstring(reinterpret_cast<std::uintptr_t>(event.value)));
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size) return Launch::NotStarted;
    std::vector<unsigned char> buffer(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
        return Launch::NotStarted;
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  &event.value, sizeof(event.value), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(list);
        return Launch::NotStarted;
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = list;
    PROCESS_INFORMATION child{};
    const BOOL launched = CreateProcessW(path.c_str(), command.data(), nullptr, nullptr,
        TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &child);
    DeleteProcThreadAttributeList(list);
    if (!launched) return Launch::NotStarted;
    Handle process(child.hProcess), thread(child.hThread);
    HANDLE waited[] = {process.value, event.value};
    const DWORD result = WaitForMultipleObjects(2, waited, FALSE, timeout);
    if (result == WAIT_OBJECT_0) return Launch::Exited;
    if (result == WAIT_OBJECT_0 + 1 && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT)
        return Launch::Healthy;
    if (WaitForSingleObject(process.value, 0) == WAIT_OBJECT_0) return Launch::Exited;
    // A process may still be opening a wallet. Never force terminate it or
    // move files while it could still be using the new installation.
    return Launch::Unknown;
}
}
bool notifyManagedUpdateReady(const QString& arg)
{
    if (!arg.startsWith(readyPrefix)) return false;
    const QString raw = arg.mid(QString::fromLatin1(readyPrefix).size());
    bool ok = false;
    const qulonglong value = raw.toULongLong(&ok);
    if (!ok || raw != QString::number(value) || value == 0
        || value >= std::numeric_limits<std::uintptr_t>::max()) return false;
    HANDLE rawHandle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
    DWORD flags = 0;
    if (!GetHandleInformation(rawHandle, &flags) || !(flags & HANDLE_FLAG_INHERIT)) return false;
    if (!SetEvent(rawHandle)) return false;
    CloseHandle(rawHandle);
    return true;
}

ManagedUpdateResult runManagedWindowsUpdate(const ManagedDirectoryPlan& plan,
    HANDLE parent, HANDLE pipe, HANDLE ready, const ShutdownNonce& receipt,
    const QStringList& args, DWORD shutdownTimeout, DWORD startupTimeout, QString* error)
{
    auto fail = [&](ManagedUpdateResult outcome, const char* message) {
        if (error) *error = QString::fromLatin1(message);
        return outcome;
    };
    // The image is fixed by the exact authenticated inventory, not by an
    // arbitrary path in the command line. Process-handle proof precedes
    // mutations of the application tree.
    const QString exe = plan.installedDirectory + "/triangles-qt.exe";
    if (!waitForVerifiedShutdown(parent, pipe, ready, exe.toStdWString(), receipt, shutdownTimeout))
        return fail(ManagedUpdateResult::Refused, "wallet did not complete verified shutdown");
    WindowsManagedTransaction transaction(plan);
    if (!transaction.prepare(error))
        return ManagedUpdateResult::Refused;
    if (!transaction.activatePrepared(error)) {
        if (transaction.recoverOrRollback(error)) {
            relaunch(exe, args, startupTimeout, false);
            return ManagedUpdateResult::RolledBack;
        }
        return ManagedUpdateResult::RecoveryRequired;
    }
    const auto launch = relaunch(exe, args, startupTimeout, true);
    if (launch == Launch::Healthy)
        return transaction.confirm(error) ? ManagedUpdateResult::Installed
                                          : ManagedUpdateResult::RecoveryRequired;
    if (launch == Launch::Unknown || launch == Launch::Exited)
        return fail(ManagedUpdateResult::RecoveryRequired, "new wallet started without readiness; backup retained (wallet schema compatibility not established)");
    if (!transaction.recoverOrRollback(error)) return ManagedUpdateResult::RecoveryRequired;
    relaunch(exe, args, startupTimeout, false);
    return ManagedUpdateResult::RolledBack;
}
}
#endif
