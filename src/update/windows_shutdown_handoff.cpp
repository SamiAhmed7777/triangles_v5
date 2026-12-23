// Distributed under the MIT/X11 software license; see COPYING.
#include "windows_shutdown_handoff.h"

#ifdef _WIN32
#include <bcrypt.h>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <utility>

namespace update {
namespace {
class Handle
{
public:
    explicit Handle(HANDLE handle = nullptr) : m_handle(handle) {}
    ~Handle() { if (valid()) CloseHandle(m_handle); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const { return m_handle && m_handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return m_handle; }
    HANDLE release() { return std::exchange(m_handle, nullptr); }
private:
    HANDLE m_handle;
};

std::wstring quoteArgument(const std::wstring& argument)
{
    // Windows argv quoting, including trailing backslashes and embedded quotes.
    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
        } else {
            if (c == L'"') {
                result.append(backslashes * 2 + 1, L'\\');
            } else {
                result.append(backslashes, L'\\');
            }
            result += c;
            backslashes = 0;
        }
    }
    result.append(backslashes * 2, L'\\');
    result += L'"';
    return result;
}

std::wstring nonceHex(const ShutdownNonce& nonce)
{
    constexpr wchar_t alphabet[] = L"0123456789abcdef";
    std::wstring result;
    for (unsigned char byte : nonce) {
        result += alphabet[byte >> 4];
        result += alphabet[byte & 15];
    }
    return result;
}

bool decodeHandle(const std::string& value, HANDLE& out)
{
    std::uintptr_t raw = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), raw);
    if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size()
        || raw == 0 || raw == std::numeric_limits<std::uintptr_t>::max())
        return false;
    out = reinterpret_cast<HANDLE>(raw);
    return true;
}

bool sameImage(HANDLE process, const std::wstring& expected)
{
    // Read the image path from the exact inherited process object, not a PID.
    // The caller derives the expected installed wallet path, not user input.
    std::wstring image(32768, L'\0');
    DWORD size = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process, 0, image.data(), &size))
        return false;
    image.resize(size);
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    Handle actual(CreateFileW(image.c_str(), FILE_READ_ATTRIBUTES, share, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    Handle trusted(CreateFileW(expected.c_str(), FILE_READ_ATTRIBUTES, share, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    BY_HANDLE_FILE_INFORMATION a{}, b{};
    return actual.valid() && trusted.valid()
        && GetFileInformationByHandle(actual.get(), &a)
        && GetFileInformationByHandle(trusted.get(), &b)
        && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber
        && a.nFileIndexHigh == b.nFileIndexHigh
        && a.nFileIndexLow == b.nFileIndexLow;
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
} // namespace

WindowsShutdownHandoff::~WindowsShutdownHandoff()
{
    if (m_write)
        CloseHandle(m_write);
}

WindowsShutdownHandoff& classicWindowsUpdateHandoff()
{
    static WindowsShutdownHandoff session;
    return session;
}

bool WindowsShutdownHandoff::launchReceiver(const std::wstring& executable,
                                              const std::vector<std::wstring>& extraArguments,
                                              DWORD readinessTimeoutMs)
{
    if (!readinessTimeoutMs || readinessTimeoutMs > 120000 || m_started || executable.empty() || !std::filesystem::path(executable).is_absolute()
        || executable.find(L'\0') != std::wstring::npos)
        return false;
    for (const auto& arg : extraArguments) {
        if (arg.find(L'\0') != std::wstring::npos)
            return false;
    }

    // Never disclose the write handle to the receiver. Duplicate an actual
    // process object before launch; a PID-reuse race is impossible.
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    HANDLE readRaw = nullptr, writeRaw = nullptr;
    if (!CreatePipe(&readRaw, &writeRaw, &attributes, 4096))
        return false;
    Handle read(readRaw), write(writeRaw);
    if (!SetHandleInformation(write.get(), HANDLE_FLAG_INHERIT, 0))
        return false;
    HANDLE parentRaw = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(),
                         &parentRaw, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                         TRUE, 0))
        return false;
    Handle parent(parentRaw);
    Handle ready(CreateEventW(&attributes, TRUE, FALSE, nullptr));
    if (!ready.valid())
        return false;
    if (BCryptGenRandom(nullptr, m_nonce.data(), static_cast<ULONG>(m_nonce.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return false;

    // Only the three intended handles are inherited; no wallet or other
    // inheritable process handles are transferred.
    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    if (attributeSize == 0)
        return false;
    std::vector<unsigned char> storage(attributeSize);
    auto* attributesList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributesList, 1, 0, &attributeSize))
        return false;
    HANDLE inherited[] = {parent.get(), read.get(), ready.get()};
    if (!UpdateProcThreadAttribute(attributesList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attributesList);
        return false;
    }

    std::wstring command = quoteArgument(executable) + L" --update-shutdown-receiver "
        + std::to_wstring(reinterpret_cast<std::uintptr_t>(parent.get())) + L" "
        + std::to_wstring(reinterpret_cast<std::uintptr_t>(read.get())) + L" "
        + std::to_wstring(reinterpret_cast<std::uintptr_t>(ready.get())) + L" "
        + nonceHex(m_nonce);
    for (const auto& arg : extraArguments)
        command += L" " + quoteArgument(arg);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributesList;
    PROCESS_INFORMATION process{};
    const BOOL launched = CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr,
        TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
        &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(attributesList);
    if (!launched)
        return false;
    Handle startedProcess(process.hProcess), startedThread(process.hThread);
    // A successful process launch is not readiness: require the receiver to
    // inspect the exact parent image and handles before permitting shutdown.
    HANDLE waitHandles[] = {ready.get(), startedProcess.get()};
    if (WaitForMultipleObjects(2, waitHandles, FALSE, readinessTimeoutMs) != WAIT_OBJECT_0
        || WaitForSingleObject(startedProcess.get(), 0) != WAIT_TIMEOUT)
        return false;
    m_started = true;
    m_write = write.release();
    // Parent read/process/event duplicates close here; helper holds its copies.
    return true;
}

bool WindowsShutdownHandoff::finish(bool cleanShutdown)
{
    Handle write(std::exchange(m_write, nullptr));
    if (!write.valid() || !cleanShutdown)
        return false;
    DWORD written = 0;
    return WriteFile(write.get(), m_nonce.data(), static_cast<DWORD>(m_nonce.size()),
                     &written, nullptr) && written == m_nonce.size();
}

bool decodeShutdownReceiver(const std::string& process, const std::string& pipe,
                            const std::string& ready, const std::string& nonce,
                            HANDLE& processHandle, HANDLE& readPipe, HANDLE& readyEvent,
                            ShutdownNonce& expected)
{
    HANDLE proc = nullptr, read = nullptr, event = nullptr;
    if (!decodeHandle(process, proc) || !decodeHandle(pipe, read)
        || !decodeHandle(ready, event) || proc == read || proc == event || read == event
        || nonce.size() != expected.size() * 2)
        return false;
    ShutdownNonce parsed{};
    for (size_t i = 0; i < parsed.size(); ++i) {
        const int hi = hexDigit(nonce[2 * i]);
        const int lo = hexDigit(nonce[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        parsed[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    processHandle = proc;
    readPipe = read;
    readyEvent = event;
    expected = parsed;
    return true;
}

bool signalManagedUpdateReady(const std::string& inheritedHandle)
{
    HANDLE event = nullptr;
    DWORD flags = 0;
    if (!decodeHandle(inheritedHandle, event)
        || !GetHandleInformation(event, &flags)
        || !(flags & HANDLE_FLAG_INHERIT) || !SetEvent(event))
        return false;
    CloseHandle(event);
    return true;
}

bool waitForVerifiedShutdown(HANDLE processHandle, HANDLE readPipe, HANDLE readyEvent,
                             const std::wstring& expectedParentImage,
                             const ShutdownNonce& expected, DWORD timeoutMs)
{
    if (!processHandle || !readPipe || !readyEvent || processHandle == readPipe
        || processHandle == readyEvent || readPipe == readyEvent)
        return false;
    Handle parent(processHandle), read(readPipe), ready(readyEvent);
    const DWORD pid = GetProcessId(parent.get());
    if (!pid || pid == GetCurrentProcessId() || GetFileType(read.get()) != FILE_TYPE_PIPE
        || timeoutMs == 0 || timeoutMs > 120000
        || !sameImage(parent.get(), expectedParentImage) || !SetEvent(ready.get()))
        return false;
    if (WaitForSingleObject(parent.get(), timeoutMs) != WAIT_OBJECT_0)
        return false;
    DWORD exitCode = 1;
    if (!GetExitCodeProcess(parent.get(), &exitCode) || exitCode != 0)
        return false;
    // The parent has exited. Do not wait on an unbounded pipe read or accept
    // additional bytes/another open writer. The receipt is fixed-sized.
    DWORD available = 0;
    if (!PeekNamedPipe(read.get(), nullptr, 0, nullptr, &available, nullptr)
        || available != expected.size())
        return false;
    ShutdownNonce received{};
    DWORD bytesRead = 0;
    if (!ReadFile(read.get(), received.data(), static_cast<DWORD>(received.size()),
                  &bytesRead, nullptr) || bytesRead != received.size()
        || received != expected)
        return false;
    available = 0;
    if (PeekNamedPipe(read.get(), nullptr, 0, nullptr, &available, nullptr))
        return false;
    return GetLastError() == ERROR_BROKEN_PIPE;
}
} // namespace update
#endif
