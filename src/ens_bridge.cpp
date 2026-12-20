// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's ENS resolver bridge.
//
// The wallet never speaks the resolver protocol. It runs an explicitly
// configured, trusted bridge process and validates the reply against the
// CURRENT chain state. This is the twin of tri7's bridge (src/gui/
// ens_flow.rs), with the same properties:
//
//   * The endpoint is configured explicitly. HTTPS only. Length-capped.
//   * The runtime and the bridge script are configured EXPLICITLY by the
//     operator, and both must be absolute paths. There is no bundled,
//     hash-pinned runtime in the classic: the operator is responsible for
//     the trust of the runtime they point this at.
//   * The reply is a bounded JSON document. An unexpected field is a
//     refusal, not a shrug (the check lives in rpcens.cpp).
//   * The reply is validated against the current chain rules, not trusted
//     because the resolver said so.
//   * The whole lookup is bounded: the reply size, the READ, and the child
//     reap. A bridge that prints its reply and then hangs must not block
//     the wallet.
//
// The bridge is a READ-ONLY helper: it is handed a name and returns a
// candidate. No wallet key or payment data goes to it.
//
// PORTABILITY: the POSIX implementation uses fork/exec with pipes and
// poll(2). Windows has neither fork nor poll: the child is started with
// CreateProcessA and the pipe is watched with WSAPoll.
// On Windows we need winsock2.h BEFORE windows.h, otherwise windows.h
// pulls in the legacy winsock.h with conflicting declarations. Define
// WIN32_LEAN_AND_MEAN at the very top so any header that includes
// windows.h (transitively or directly) skips the bloat. This must come
// before any project header that might pull in windows.h.
#ifdef WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "ens_bridge.h"

#include "util.h"

#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef WIN32
// Windows has no sys/wait.h, sys/types.h or unistd.h in the POSIX sense.
#else
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif

#ifndef WIN32
// Windows has no poll(2): the equivalent is WSAPoll, which lives in the
// Winsock header (included at the TOP of this file, before windows.h).
// The pipe handle is a SOCKET there.
#include <poll.h>
#endif

namespace triens {

namespace {

// The bridge reply is bounded. A resolver that streams more than this is
// refused rather than buffered.
constexpr size_t kMaxReply = 4096;
// The whole lookup is bounded, including the retries.
constexpr int kDeadlineSeconds = 70;

#ifdef WIN32

// Write the request to the child's stdin. A bridge that does not read it
// gets a broken pipe; that is not fatal on its own - the reply is what
// matters.
void WriteRequest(HANDLE pipe, const std::string& request)
{
    size_t written = 0;
    while (written < request.size()) {
        DWORD n = 0;
        if (!::WriteFile(pipe, request.data() + written,
                         static_cast<DWORD>(request.size() - written), &n, nullptr)) {
            break;
        }
        if (n == 0) break;
        written += static_cast<size_t>(n);
    }
}

#else // !WIN32

// Write the request to the child's stdin. A bridge that does not read it
// gets EPIPE; that is not fatal on its own - the reply is what matters.
void WriteRequest(int fd, const std::string& request)
{
    size_t written = 0;
    while (written < request.size()) {
        const ssize_t n = ::write(fd, request.data() + written, request.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        written += static_cast<size_t>(n);
    }
}

#endif // WIN32

#ifdef WIN32

// The Windows child, in a form both the wait and the kill can use.
struct Child {
    HANDLE process{nullptr};
    HANDLE thread{nullptr};
    DWORD pid{0};
    // The job object makes the KILL reach every descendant the bridge
    // spawned. Without it, a bridge that started a helper would leave
    // that helper running after the wallet gave up.
    HANDLE job{nullptr};
};

// Start the bridge with CreateProcessA, wiring its stdin and stdout to
// the pipes.
bool SpawnChild(const BridgeConfig& config, Child* child, HANDLE in_read, HANDLE in_write,
                HANDLE out_read, HANDLE out_write)
{
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    // The command line: the runtime, then the bridge script. The
    // endpoint travels in the ENVIRONMENT (Windows has no clearenv).
    std::string cmdLine = "\"" + config.node + "\" \"" + config.script + "\"";
    std::vector<char> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back('\0');

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    if (!::CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    child->process = pi.hProcess;
    child->thread = pi.hThread;
    child->pid = pi.dwProcessId;

    // The job object: the bridge and everything it spawns.
    child->job = ::CreateJobObjectA(nullptr, nullptr);
    if (child->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
        ZeroMemory(&limits, sizeof(limits));
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        ::SetInformationJobObject(child->job, JobObjectExtendedLimitInformation,
                                  &limits, sizeof(limits));
        ::AssignProcessToJobObject(child->job, pi.hProcess);
    }
    return true;
}

// True when the child has exited.
bool ChildExited(Child& child)
{
    if (!child.process) return true;
    return ::WaitForSingleObject(child.process, 0) == WAIT_OBJECT_0;
}

void KillChild(Child& child)
{
    if (child.job) {
        // The job kills the WHOLE tree.
        ::TerminateJobObject(child.job, 1);
    } else if (child.process) {
        ::TerminateProcess(child.process, 1);
    }
}

void CloseChild(Child& child)
{
    if (child.thread) ::CloseHandle(child.thread);
    if (child.process) ::CloseHandle(child.process);
    if (child.job) ::CloseHandle(child.job);
    child.thread = nullptr;
    child.process = nullptr;
    child.job = nullptr;
}

#else // !WIN32

struct Child {
    pid_t pid{-1};
    // True once the child has been REAPED. waitpid(WNOHANG) reaps it,
    // so a second call would return -1 (the pid is gone) and the reap
    // loop would spin until the deadline.
    bool reaped{false};
};

// Start the bridge with fork/exec.
bool SpawnChild(const BridgeConfig& config, Child* child, int in_read, int in_write,
                int out_read, int out_write)
{
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        // Child: put ourselves in our OWN process group, so the wallet
        // can kill the WHOLE tree when it gives up. Without this, a
        // bridge that spawned a helper leaves that helper running after
        // the wallet has moved on.
        ::setpgid(0, 0);
        // Wire the pipes, then exec the configured runtime.
        ::dup2(in_read, STDIN_FILENO);
        ::dup2(out_write, STDOUT_FILENO);
        ::close(in_read); ::close(in_write);
        ::close(out_read); ::close(out_write);
        // The environment is REPLACED, not inherited: the bridge sees
        // only the endpoint and a minimal PATH, so the wallet's
        // environment cannot leak into the resolver.
        //
        // execve with an explicit environment is used rather than
        // clearenv()+setenv(): clearenv is not in the global namespace
        // on every platform (macOS needs the POSIX feature macro), and
        // this form is both portable and atomic - the child never
        // exists with the wallet's environment.
        // A NUL-terminated char buffer holding the text.
        const auto cstr = [](const std::string& text) {
            std::vector<char> out(text.begin(), text.end());
            out.push_back('\0');
            return out;
        };
        auto nodePath = cstr(config.node);
        auto scriptPath = cstr(config.script);
        auto endpointEnv = cstr("TRI_ENS_RPC_URL=" + config.endpoint);
        auto pathEnv = cstr("PATH=/usr/bin:/bin");
        char* argv[] = {nodePath.data(), scriptPath.data(), nullptr};
        char* env[] = {endpointEnv.data(), pathEnv.data(), nullptr};
        ::execve(config.node.c_str(), argv, env);
        ::_exit(127);
    }
    child->pid = pid;
    // The parent puts the child in its own process group too, so it can
    // signal the group. setpgid can fail with EACCES if the child
    // already exec'd, and ESRCH if it already exited - both are
    // harmless here (the child set it too, and a dead child has no
    // descendants to leak).
    ::setpgid(pid, pid);
    return true;
}

// True when the child has exited.
bool ChildExited(Child& child)
{
    if (child.reaped) return true;
    int status = 0;
    const pid_t r = ::waitpid(child.pid, &status, WNOHANG);
    if (r == child.pid) {
        child.reaped = true;
        return true;
    }
    return false;
}

void KillChild(Child& child)
{
    if (child.reaped) return;
    // Kill the whole GROUP: the bridge may have spawned helpers, and
    // leaving them running would outlive the lookup.
    ::kill(-child.pid, SIGKILL);
    int status = 0;
    ::waitpid(child.pid, &status, 0);
    child.reaped = true;
}

void CloseChild(Child& child) { (void)child; }

#endif // WIN32

} // namespace

BridgeConfig BridgeConfig::Read()
{
    static const char* kError = "Configure an explicit HTTPS ENS RPC endpoint and a trusted runtime.";

    const char* node = std::getenv("TRI_ENS_NODE");
    const char* script = std::getenv("TRI_ENS_BRIDGE");
    const char* endpoint = std::getenv("TRI_ENS_RPC_URL");

    BridgeConfig config;
    if (!node || !script || !endpoint) {
        config.error = kError;
        return config;
    }
    config.node = node;
    config.script = script;
    config.endpoint = endpoint;
    if (!config.Valid()) {
        config.error = kError;
    }
    return config;
}

bool BridgeConfig::Valid() const
{
    if (!error.empty() || node.empty() || script.empty() || endpoint.empty()) return false;
    // HTTPS only: a plain-HTTP endpoint would leak the queried name in
    // clear. The endpoint is length-capped so a huge value cannot be
    // handed to the runtime.
    if (endpoint.compare(0, 8, "https://") != 0) return false;
    if (endpoint.size() > 2048) return false;
    // Both paths must be absolute, so the runtime cannot be picked up
    // from the wallet's working directory.
    if (node[0] != '/' || script[0] != '/') return false;
    return true;
}

bool RunBridge(const BridgeConfig& config, const std::string& request, std::string* reply, std::string* error)
{
    if (!config.Valid()) {
        if (error) *error = "The ENS resolver bridge is not configured.";
        return false;
    }

    // ONE deadline for the WHOLE lookup. The reply read and the child
    // reap SHARE it, so the total time is bounded by kDeadlineSeconds -
    // not twice that.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kDeadlineSeconds);

#ifdef WIN32
    HANDLE in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr;
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = nullptr;
    sa.bInheritHandle = TRUE;
    if (!::CreatePipe(&in_read, &in_write, &sa, 0) ||
        !::CreatePipe(&out_read, &out_write, &sa, 0)) {
        if (error) *error = "Could not create a pipe for the ENS resolver bridge.";
        return false;
    }
    // The parent's ends of the child's pipes must NOT be inheritable.
    ::SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);

    Child child;
    if (!SpawnChild(config, &child, in_read, in_write, out_read, out_write)) {
        ::CloseHandle(in_read); ::CloseHandle(in_write);
        ::CloseHandle(out_read); ::CloseHandle(out_write);
        if (error) *error = "Could not start the ENS resolver bridge.";
        return false;
    }
    // The parent does not need the child's ends.
    ::CloseHandle(in_read);
    ::CloseHandle(out_write);

    WriteRequest(in_write, request);
    ::CloseHandle(in_write);

    // Read the reply, BOUNDED in BOTH size and time.
    std::string out;
    bool too_big = false;
    bool read_failed = false;
    while (true) {
        WSAPOLLFD pfd;
        pfd.fd = static_cast<SOCKET>(reinterpret_cast<intptr_t>(out_read));
        pfd.events = POLLRDNORM;
        pfd.revents = 0;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) { read_failed = true; break; }
        const int wait_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int n = ::WSAPoll(&pfd, 1, wait_ms > 0 ? wait_ms : 0);
        if (n < 0) { read_failed = true; break; }
        if (n == 0) { read_failed = true; break; }
        char buffer[4096];
        DWORD got = 0;
        if (!::ReadFile(out_read, buffer, sizeof(buffer), &got, nullptr) || got == 0) break;
        if (out.size() + got > kMaxReply) { too_big = true; break; }
        out.append(buffer, got);
    }
    ::CloseHandle(out_read);

    // Reap the child, but never past the SAME deadline the read used.
    if (too_big || read_failed) {
        KillChild(child);
    } else {
        while (std::chrono::steady_clock::now() < deadline) {
            if (ChildExited(child)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!ChildExited(child)) KillChild(child);
    }
    CloseChild(child);

    if (too_big) {
        if (error) *error = "The ENS resolver bridge replied with too much data.";
        return false;
    }
    if (read_failed) {
        if (error) *error = "The ENS resolver bridge did not complete in time.";
        return false;
    }
    // An EMPTY reply is a failure, not a success: a bridge that exits
    // without answering produced no candidate, and reporting success
    // would let the caller treat "no answer" as "an answer".
    if (out.empty()) {
        if (error) *error = "The ENS resolver bridge produced no reply.";
        return false;
    }
    if (reply) *reply = out;
    return true;
#else // !WIN32
    int in_pipe[2];
    int out_pipe[2];
    if (::pipe(in_pipe) != 0) {
        if (error) *error = "Could not create a pipe for the ENS resolver bridge.";
        return false;
    }
    if (::pipe(out_pipe) != 0) {
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        if (error) *error = "Could not create a pipe for the ENS resolver bridge.";
        return false;
    }

    // A bridge that exits early (or closes its stdin) would otherwise
    // raise SIGPIPE on the write below, and the DEFAULT disposition of
    // SIGPIPE kills the whole wallet. Ignore it for this process: the
    // write's own error return is what tells us the child is gone.
    struct sigaction ignore_pipe;
    struct sigaction previous_pipe;
    std::memset(&ignore_pipe, 0, sizeof(ignore_pipe));
    ignore_pipe.sa_handler = SIG_IGN;
    sigemptyset(&ignore_pipe.sa_mask);
    ::sigaction(SIGPIPE, &ignore_pipe, &previous_pipe);

    Child child;
    if (!SpawnChild(config, &child, in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1])) {
        // Restore the SIGPIPE disposition before returning: the wallet
        // must not keep SIG_IGN for the rest of its life.
        ::sigaction(SIGPIPE, &previous_pipe, nullptr);
        ::close(in_pipe[0]); ::close(in_pipe[1]);
        ::close(out_pipe[0]); ::close(out_pipe[1]);
        if (error) *error = "Could not start the ENS resolver bridge.";
        return false;
    }
    ::close(in_pipe[0]);
    ::close(out_pipe[1]);

    WriteRequest(in_pipe[1], request);
    ::close(in_pipe[1]);

    // Read the reply, BOUNDED in BOTH size and time. A resolver that
    // streams forever is refused rather than buffered without limit, and
    // a bridge that prints its reply and then hangs (never closing
    // stdout) must not block the wallet: the read is polled against the
    // deadline.
    std::string out;
    bool too_big = false;
    bool read_failed = false;
    while (true) {
        struct pollfd pfd;
        pfd.fd = out_pipe[0];
        pfd.events = POLLIN;
        pfd.revents = 0;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            read_failed = true;
            break;
        }
        const int wait_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int n = ::poll(&pfd, 1, wait_ms > 0 ? wait_ms : 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            read_failed = true;
            break;
        }
        if (n == 0) {
            // Timed out waiting for more data.
            read_failed = true;
            break;
        }
        char buffer[4096];
        const ssize_t got = ::read(out_pipe[0], buffer, sizeof(buffer));
        if (got < 0) {
            if (errno == EINTR) continue;
            read_failed = true;
            break;
        }
        if (got == 0) {
            // EOF: the child closed stdout. The reply is complete.
            break;
        }
        // The size limit is checked against what has been read SO FAR.
        if (out.size() + static_cast<size_t>(got) > kMaxReply) {
            too_big = true;
            break;
        }
        out.append(buffer, static_cast<size_t>(got));
    }
    ::close(out_pipe[0]);

    // Reap the child, but never past the SAME deadline the read used: a
    // bridge that printed its reply and then hangs must not block the
    // wallet. On expiry the child is killed.
    //
    // A child that has ALREADY misbehaved (it flooded past the size
    // limit) is killed IMMEDIATELY: waiting for the deadline would let
    // a flooding bridge keep the wallet waiting for the rest of it.
    if (too_big || read_failed) {
        KillChild(child);
    } else {
        while (std::chrono::steady_clock::now() < deadline) {
            if (ChildExited(child)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!ChildExited(child)) {
            KillChild(child);
            // Restore the previous SIGPIPE disposition. This is the
            // wallet's own signal state, not the bridge's.
            ::sigaction(SIGPIPE, &previous_pipe, nullptr);
            if (error) *error = "The ENS lookup timed out.";
            return false;
        }
    }
    // Restore the previous SIGPIPE disposition. This is the wallet's own
    // signal state, not the bridge's.
    ::sigaction(SIGPIPE, &previous_pipe, nullptr);

    if (too_big) {
        if (error) *error = "The ENS resolver bridge replied with too much data.";
        return false;
    }
    if (read_failed) {
        if (error) *error = "The ENS resolver bridge did not complete in time.";
        return false;
    }
    // An EMPTY reply is a failure, not a success: a bridge that exits
    // without answering produced no candidate, and reporting success
    // would let the caller treat "no answer" as "an answer".
    if (out.empty()) {
        if (error) *error = "The ENS resolver bridge produced no reply.";
        return false;
    }
    if (reply) *reply = out;
    return true;
#endif // WIN32
}

} // namespace triens
