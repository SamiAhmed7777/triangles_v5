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
//   * The reply is a bounded JSON document with unknown fields REJECTED -
//     an unexpected field is a refusal, not a shrug.
//   * The reply is validated against the current chain rules, not trusted
//     because the resolver said so.
//   * The whole lookup is bounded: the reply size, the READ, and the child
//     reap. A bridge that prints its reply and then hangs must not block
//     the wallet.
//
// The bridge is a READ-ONLY helper: it is handed a name and returns a
// candidate. No wallet key or payment data goes to it.
#include "ens_bridge.h"

#include "util.h"

#include <chrono>
#include <cerrno>
#include <cstring>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace triens {

namespace {

// The bridge reply is bounded. A resolver that streams more than this is
// refused rather than buffered.
constexpr size_t kMaxReply = 4096;
// The whole lookup is bounded, including the retries.
constexpr int kDeadlineSeconds = 70;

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
    // HTTPS only, and length-capped: a plain-HTTP endpoint would leak
    // the queried name in clear.
    if (std::string(endpoint).compare(0, 8, "https://") != 0 || std::string(endpoint).size() > 2048) {
        config.error = kError;
        return config;
    }
    if (!std::string(node).empty() && node[0] != '/') {
        config.error = kError;
        return config;
    }
    if (!std::string(script).empty() && script[0] != '/') {
        config.error = kError;
        return config;
    }
    config.node = node;
    config.script = script;
    config.endpoint = endpoint;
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

    const pid_t pid = ::fork();
    if (pid < 0) {
        // Restore the SIGPIPE disposition before returning: the wallet
        // must not keep SIG_IGN for the rest of its life.
        ::sigaction(SIGPIPE, &previous_pipe, nullptr);
        ::close(in_pipe[0]); ::close(in_pipe[1]);
        ::close(out_pipe[0]); ::close(out_pipe[1]);
        if (error) *error = "Could not start the ENS resolver bridge.";
        return false;
    }
    if (pid > 0) {
        // Put the child in its own process group, so the kill below
        // reaches every descendant it spawned. setpgid can fail with
        // EACCES if the child already exec'd, and ESRCH if it already
        // exited - both are harmless here (the child set it too, and a
        // dead child has no descendants to leak).
        ::setpgid(pid, pid);
    }
    if (pid == 0) {
        // Child: put ourselves in our OWN process group, so the wallet
        // can kill the WHOLE tree when it gives up. Without this, a
        // bridge that spawned a helper leaves that helper running
        // after the wallet has moved on.
        ::setpgid(0, 0);
        // Wire the pipes, then exec the configured runtime. The
        // environment is CLEARED and only the endpoint is passed on, so
        // the bridge cannot see the wallet's environment.
        ::dup2(in_pipe[0], STDIN_FILENO);
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::close(in_pipe[0]); ::close(in_pipe[1]);
        ::close(out_pipe[0]); ::close(out_pipe[1]);
        // The environment is CLEARED and only the endpoint is passed on,
        // so the bridge cannot see the wallet's environment (and the
        // wallet's environment cannot leak into the resolver).
        ::clearenv();
        ::setenv("TRI_ENS_RPC_URL", config.endpoint.c_str(), 1);
        ::setenv("PATH", "/usr/bin:/bin", 1);
        ::execl(config.node.c_str(), config.node.c_str(), config.script.c_str(), (char*)nullptr);
        ::_exit(127);
    }

    ::close(in_pipe[0]);
    ::close(out_pipe[1]);

    // Write the request. A bridge that does not read it gets EPIPE; that
    // is not fatal on its own - the reply is what matters.
    {
        const std::string& r = request;
        size_t written = 0;
        while (written < r.size()) {
            const ssize_t n = ::write(in_pipe[1], r.data() + written, r.size() - written);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            written += static_cast<size_t>(n);
        }
    }
    ::close(in_pipe[1]);

    // ONE deadline for the WHOLE lookup. The reply read and the child
    // reap SHARE it, so the total time is bounded by kDeadlineSeconds -
    // not twice that.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kDeadlineSeconds);

    // Read the reply, BOUNDED in BOTH size and time. A resolver that
    // streams forever is refused rather than buffered without limit, and
    // a bridge that prints its reply and then hangs (never closing
    // stdout) must not block the wallet: the read is polled against the
    // deadline.
    std::string out;
    bool too_big = false;
    bool read_failed = false;
    {
        while (true) {
            // Poll for readability with the time left, so a silent child
            // cannot hold the wallet hostage.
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
            // The size limit is checked against what has been read SO
            // FAR. A bridge that floods is refused as soon as the limit
            // is passed - the read does not wait for the child to stop.
            if (out.size() + static_cast<size_t>(got) > kMaxReply) {
                too_big = true;
                break;
            }
            out.append(buffer, static_cast<size_t>(got));
        }
    }
    ::close(out_pipe[0]);

    // Reap the child, but never past the SAME deadline the read used: a
    // bridge that printed its reply and then hangs must not block the
    // wallet. On expiry the child is killed.
    //
    // A child that has ALREADY misbehaved (it flooded past the size
    // limit) is killed IMMEDIATELY: waiting for the deadline would let
    // a flooding bridge keep the wallet waiting for the rest of it.
    int status = 0;
    bool reaped = false;
    if (too_big || read_failed) {
        // Kill the whole GROUP: the bridge may have spawned helpers, and
        // leaving them running would outlive the lookup.
        ::kill(-pid, SIGKILL);
        ::waitpid(pid, &status, 0);
        reaped = true;
    } else {
        while (std::chrono::steady_clock::now() < deadline) {
            const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid) { reaped = true; break; }
            if (r < 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    // Restore the previous SIGPIPE disposition. This is the wallet's own
    // signal state, not the bridge's.
    ::sigaction(SIGPIPE, &previous_pipe, nullptr);

    if (!reaped) {
        // Kill the whole GROUP, for the same reason.
        ::kill(-pid, SIGKILL);
        ::waitpid(pid, &status, 0);
        if (error) *error = "The ENS lookup timed out.";
        return false;
    }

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
}

} // namespace triens
