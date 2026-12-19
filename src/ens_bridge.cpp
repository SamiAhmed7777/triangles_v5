// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#include "ens_bridge.h"

#include "json/nlohmann_json.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace triens {
namespace {

bool EnvAbsoluteFile(const char* name, const char* suffix, std::string& out, bool executable = false)
{
    const char* raw = std::getenv(name);
    if (!raw || !raw[0]) return false;
    out = raw;
    if (out.empty() || out[0] != '/') return false;
    const std::size_t n = out.size(), s = std::strlen(suffix);
    if (n < s || out.compare(n - s, s, suffix) != 0) return false;
    struct stat st{};
    if (stat(out.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (executable && access(out.c_str(), X_OK) != 0) return false;
    return true;
}

} // namespace

bool RunBridge(const std::string& request, std::string& response, std::string& error)
{
    response.clear();
    error.clear();
    const char* rpc = std::getenv("TRI_ENS_RPC_URL");
    if (!rpc || std::strncmp(rpc, "https://", 8) != 0 || std::strlen(rpc) > 2048) {
        error = "Configure an explicit HTTPS ENS RPC endpoint and a trusted runtime.";
        return false;
    }
    std::string node, bridge;
    const bool haveNode = EnvAbsoluteFile("TRI_ENS_NODE", "node", node, true) ||
                          EnvAbsoluteFile("TRI_ENS_NODE", "node.exe", node, true);
    const bool haveBridge = EnvAbsoluteFile("TRI_ENS_BRIDGE", ".mjs", bridge);
    if (!haveNode || !haveBridge) {
        error = "Configure TRI_ENS_NODE and TRI_ENS_BRIDGE absolute paths.";
        return false;
    }
    if (request.size() > 4096) { error = "ENS request too large."; return false; }

#ifdef WIN32
    (void)request;
    error = "ENS bridge is not supported on this Windows build.";
    return false;
#else
    int inPipe[2] = {-1, -1}, outPipe[2] = {-1, -1};
    if (pipe(inPipe) != 0) { error = "Could not create ENS bridge pipes."; return false; }
    if (pipe(outPipe) != 0) {
        close(inPipe[0]); close(inPipe[1]);
        error = "Could not create ENS bridge pipes.";
        return false;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        close(inPipe[0]); close(inPipe[1]); close(outPipe[0]); close(outPipe[1]);
        error = "Could not start ENS bridge.";
        return false;
    }
    if (pid == 0) {
        if (dup2(inPipe[0], STDIN_FILENO) < 0 || dup2(outPipe[1], STDOUT_FILENO) < 0) _exit(126);
        const int devnull = open("/dev/null", O_WRONLY);
        if (devnull < 0 || dup2(devnull, STDERR_FILENO) < 0) _exit(126);
        if (devnull > STDERR_FILENO) close(devnull);
        if (inPipe[0] > STDERR_FILENO) close(inPipe[0]);
        if (inPipe[1] > STDERR_FILENO) close(inPipe[1]);
        if (outPipe[0] > STDERR_FILENO) close(outPipe[0]);
        if (outPipe[1] > STDERR_FILENO) close(outPipe[1]);
        std::string rpcEnv = std::string("TRI_ENS_RPC_URL=") + rpc;
        char* const argv[] = { const_cast<char*>(node.c_str()), const_cast<char*>(bridge.c_str()), nullptr };
        char* const envp[] = { const_cast<char*>(rpcEnv.c_str()), nullptr };
        execve(node.c_str(), argv, envp);
        _exit(127);
    }
    close(inPipe[0]);
    close(outPipe[1]);
    const int inFd = inPipe[1], outFd = outPipe[0];
    fcntl(inFd, F_SETFL, fcntl(inFd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(outFd, F_SETFL, fcntl(outFd, F_GETFL, 0) | O_NONBLOCK);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::size_t written = 0;
    bool writeFailed = false;
    bool overflow = false;
    bool timedOut = false;
    bool eof = false;
    char buf[1024];
    while (!eof) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) { timedOut = true; break; }
        const int waitMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        struct pollfd pfds[2];
        pfds[0] = {outFd, POLLIN | POLLHUP, 0};
        pfds[1] = {inFd, static_cast<short>(written < request.size() ? POLLOUT : 0), 0};
        const int pr = poll(pfds, 2, waitMs > 100 ? 100 : waitMs);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) continue;
        if (written < request.size() && (pfds[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const ssize_t n = write(inFd, request.data() + written, request.size() - written);
            if (n > 0) {
                written += static_cast<std::size_t>(n);
                if (written == request.size()) { close(inFd); }
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                writeFailed = true;
                break;
            }
        }
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            for (;;) {
                const ssize_t n = read(outFd, buf, sizeof(buf));
                if (n > 0) {
                    if (response.size() + static_cast<std::size_t>(n) > 4096) { overflow = true; break; }
                    response.append(buf, static_cast<std::size_t>(n));
                } else if (n == 0) {
                    eof = true;
                    break;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    break;
                } else {
                    eof = true;
                    break;
                }
            }
        }
        if (overflow) break;
    }
    if (written < request.size()) close(inFd);
    close(outFd);
    if (writeFailed) {
        kill(pid, SIGKILL);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        error = "Could not send ENS bridge request.";
        return false;
    }
    if (overflow || timedOut) {
        kill(pid, SIGKILL);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        error = overflow ? "ENS bridge output exceeded the 4096-byte limit." : "ENS lookup cancelled or timed out.";
        return false;
    }
    int status = 0;
    pid_t wr = 0;
    const auto reapDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do {
        wr = waitpid(pid, &status, WNOHANG);
        if (wr == pid) break;
        if (std::chrono::steady_clock::now() >= reapDeadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            error = "ENS bridge did not exit.";
            return false;
        }
        usleep(10000);
    } while (true);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error = "ENS bridge failed. Check trusted resolver configuration.";
        return false;
    }
    return true;
#endif
}

std::optional<Candidate> ParseAndValidateReply(const std::string& response,
                                               const std::string& requestedName,
                                               const Candidate* previous,
                                               std::string& error)
{
    try {
        const auto doc = nlohmann::json::parse(response);
        if (!doc.is_object() || !doc.contains("ok") || !doc.at("ok").is_boolean() || !doc.at("ok").get<bool>()) {
            error = "ENS lookup failed. Check trusted resolver configuration.";
            return std::nullopt;
        }
        const auto& c = doc.at("candidate");
        if (!c.is_object()) { error = "Invalid ENS candidate."; return std::nullopt; }
        Candidate candidate;
        candidate.name = c.at("name").get<std::string>();
        candidate.address = c.at("address").get<std::string>();
        candidate.record = c.at("record").get<std::string>();
        candidate.chainId = c.at("chainId").get<uint64_t>();
        candidate.coinType = c.at("coinType").get<uint32_t>();
        candidate.blockNumber = c.at("blockNumber").get<std::string>();
        candidate.blockHash = c.at("blockHash").get<std::string>();
        if (!ValidateCandidate(candidate, requestedName, previous, &error)) return std::nullopt;
        return candidate;
    } catch (...) {
        error = "Invalid ENS bridge reply.";
        return std::nullopt;
    }
}

} // namespace triens
