// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_WINDOWS_SHUTDOWN_HANDOFF_H
#define TRIANGLES_WINDOWS_SHUTDOWN_HANDOFF_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <string>
#include <vector>

namespace update {
using ShutdownNonce = std::array<unsigned char, 32>;

/// Private, one-shot Windows shutdown proof transport. The helper receives an
/// inherited kernel process handle, not a PID to reopen, and the read end of
/// a pipe, and a readiness event. The wallet retains the only write end. The parent must complete
/// all core shutdown work before emitting the receipt. This transport alone
/// does not authorize installing a release or replacing wallet files.
class WindowsShutdownHandoff
{
public:
    WindowsShutdownHandoff() = default;
    ~WindowsShutdownHandoff();
    WindowsShutdownHandoff(const WindowsShutdownHandoff&) = delete;
    WindowsShutdownHandoff& operator=(const WindowsShutdownHandoff&) = delete;

    // executable must be the caller's trusted installed helper, never a
    // downloaded path. Arguments are passed directly to CreateProcessW.
    bool launchReceiver(const std::wstring& executable,
                        const std::vector<std::wstring>& extraArguments = {},
                        DWORD readinessTimeoutMs = 5000);
    // Called exactly once by the parent after positively verified shutdown.
    // A false outcome closes the channel without writing a receipt.
    bool finish(bool cleanShutdown);
    bool isArmed() const { return m_write != nullptr; }
private:
    HANDLE m_write = nullptr;
    ShutdownNonce m_nonce{};
    bool m_started = false;
};

// The GUI owns this session across dialog/model destruction and completes it
// only at normal process return. No active session means no receipt. Future
// reviewed package installer code may arm it; current builds do not.
WindowsShutdownHandoff& classicWindowsUpdateHandoff();

// Decode inherited handles and nonce from the receiver's fixed command-line
// prefix; there is no alternate PID lookup or unauthenticated fallback.
bool decodeShutdownReceiver(const std::string& process, const std::string& pipe,
                            const std::string& ready, const std::string& nonce,
                            HANDLE& processHandle, HANDLE& readPipe, HANDLE& readyEvent,
                            ShutdownNonce& expected);

// Enforce a bounded wait on the exact inherited process object, success exit
// code, and exactly one matching nonce on the private pipe followed by EOF.
// This closes the inherited handles on every return path.
// Signal the inherited relaunch event only from a fully initialized GUI.
// No effect on ordinary launches; missing/invalid handles are refused.
bool signalManagedUpdateReady(const std::string& inheritedHandle);

bool waitForVerifiedShutdown(HANDLE processHandle, HANDLE readPipe, HANDLE readyEvent,
                             const std::wstring& expectedParentImage,
                             const ShutdownNonce& expected, DWORD timeoutMs);
} // namespace update
#endif // _WIN32
#endif
