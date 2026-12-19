// The resolver bridge's failure modes.
//
// The properties under test:
//
//   1. A bridge that prints its reply and then HANGS must not block the
//      wallet: the whole lookup is bounded by the deadline, the reply
//      read INCLUDED.
//   2. A bridge that streams forever is refused at the size limit, not
//      buffered without limit.
//   3. A bridge that exits early (closing its stdin) must not kill the
//      wallet with SIGPIPE.
//   4. A bridge that is not configured is a clear error, not a crash.
//
// Standalone: no daemon, no wallet, no network.
#include "ens_bridge.h"

#include <chrono>
#include <cstdlib>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include <unistd.h>

namespace {

void Require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

std::filesystem::path WriteScript(const std::string& name, const std::string& body)
{
    const auto path = std::filesystem::temp_directory_path() /
                      ("tri-ens-bridge-" + name + "-" + std::to_string(::getpid()) + ".sh");
    std::ofstream out(path, std::ios::binary);
    out << body;
    out.close();
    std::filesystem::permissions(path, std::filesystem::perms::owner_all |
                                            std::filesystem::perms::group_exec |
                                            std::filesystem::perms::others_exec);
    return path;
}

// True when a process whose command line carries the marker is still
// running. The test's scripts carry a unique marker in their path.
bool ProcessSurvives(const std::string& marker)
{
    // Walk /proc and look for the marker in the command line.
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || !std::isdigit(static_cast<unsigned char>(name[0]))) continue;
        std::ifstream cmdline(entry.path() / "cmdline", std::ios::binary);
        if (!cmdline) continue;
        std::string content((std::istreambuf_iterator<char>(cmdline)),
                            std::istreambuf_iterator<char>());
        if (content.find(marker) != std::string::npos) return true;
    }
    return false;
}

triens::BridgeConfig ConfigFor(const std::filesystem::path& node, const std::filesystem::path& script)
{
    triens::BridgeConfig config;
    config.node = node.string();
    config.script = script.string();
    config.endpoint = "https://resolver.invalid/";
    return config;
}

} // namespace

int main()
{
    try {
        // ---- 1. a bridge that prints its reply and then hangs --------
        {
            const auto node = WriteScript("node", "#!/bin/sh\nexec /bin/sh \"$1\"\n");
            // The helper carries the marker in its ARGV, so the
            // tree-death assertion below can actually SEE it.
            const std::string marker = "tri-ens-hang-marker";
            // (the marker is in the sleeper's PATH, which is part of its
            // command line - see the helper below)
            // The helper is a COPY of the sleep binary at a PATH that
            // contains the marker. The path is part of the command line,
            // so /proc/<pid>/cmdline carries it for as long as the
            // process lives.
            //
            // The earlier forms did NOT work, and were measured rather
            // than assumed: a shell comment put the marker in the SCRIPT
            // (not in any process's argv), and `sh -c 'sleep 600'
            // <marker>` put it in the inner shell's argv[0] - but that
            // shell EXECS into sleep, replacing itself, so the marker
            // vanished again. That is why the earlier tree-death
            // assertions were vacuous.
            // The helper must be a PROCESS whose own command line
            // carries the marker. A shell that execs away loses it: `sh
            // -c 'sleep 600' <marker>` replaces the shell with sleep, and
            // the marker vanishes - which is what the earlier scripts did,
            // and why their assertions were vacuous.
            //
            // The reliable form: a COPY of the sleep binary at a path
            // that CONTAINS the marker. The path is part of the
            // command line, so /proc/<pid>/cmdline carries it for as
            // long as the process lives.
            const auto sleeper = std::filesystem::temp_directory_path() /
                                 ("tri-ens-hang-marker-" + std::to_string(::getpid()));
            std::filesystem::copy_file("/bin/sleep", sleeper,
                                       std::filesystem::copy_options::overwrite_existing);
            std::filesystem::permissions(sleeper, std::filesystem::perms::owner_all |
                                                    std::filesystem::perms::group_exec |
                                                    std::filesystem::perms::others_exec);
            // The bridge SPAWNS the sleeper as a GRANDCHILD and stays
            // alive itself: that is the case where killing only the
            // direct child would leave a process running. (A bridge that
            // execs into the helper makes the helper the direct child,
            // and a direct-child kill would then be enough - so the test
            // would not discriminate.)
            const auto script = WriteScript("hang",
                "#!/bin/sh\nread NAME\nprintf '%s' '{\"ok\":true}'\n"
                + sleeper.string() + " 600 &\n"
                "sleep 600\n");
            triens::BridgeConfig config = ConfigFor(node, script);
            Require(config.Valid(), "the config should be valid");

            const auto started = std::chrono::steady_clock::now();
            std::string reply;
            std::string error;
            const bool ok = triens::RunBridge(config, "example.eth", &reply, &error);
            const auto elapsed = std::chrono::steady_clock::now() - started;

            Require(!ok, "a hanging bridge must be refused");
            Require(!error.empty(), "the refusal must say why");
            // The point: the lookup returned AT the deadline, and did NOT
            // wait for the child (which sleeps 600s).
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
            Require(seconds < 120, "the lookup must not block on the hanging bridge; took " +
                                   std::to_string(seconds) + "s");
            // AND the whole TREE is gone: the bridge sleeps 600s, and a
            // helper that outlived the lookup would keep running on the
            // operator's machine.
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            Require(!ProcessSurvives(marker),
                    "the bridge process tree must not outlive the lookup");
            std::filesystem::remove(node);
            std::filesystem::remove(script);
            std::error_code ec;
            std::filesystem::remove(sleeper, ec);
        }

        // ---- 2. a bridge that streams forever -------------------------
        {
            const auto node = WriteScript("node2", "#!/bin/sh\nexec /bin/sh \"$1\"\n");
            // The bridge floods stdout. The loop is BOUNDED so the test
            // cannot leave a runaway writer behind when the wallet
            // closes the pipe.
            const auto script = WriteScript("flood",
                "#!/bin/sh\nread NAME\ni=0\nwhile [ $i -lt 100000 ]; do printf '%s' 'xxxxxxxxxxxxxxxx'; i=$((i+1)); done\n");
            triens::BridgeConfig config = ConfigFor(node, script);
            std::string reply;
            std::string error;
            const bool ok = triens::RunBridge(config, "example.eth", &reply, &error);
            Require(!ok, "a flooding bridge must be refused");
            Require(error.find("too much data") != std::string::npos,
                    "the refusal must name the size limit: " + error);
            std::filesystem::remove(node);
            std::filesystem::remove(script);
        }

        // ---- 3. a bridge that exits early (the SIGPIPE case) ---------
        {
            const auto node = WriteScript("node3", "#!/bin/sh\nexec /bin/sh \"$1\"\n");
            // The bridge exits immediately without reading stdin. The
            // write to its stdin may raise SIGPIPE (the child is gone),
            // or it may land in the pipe buffer first - either way the
            // wallet must SURVIVE and the lookup must fail cleanly.
            const auto script = WriteScript("early", "#!/bin/sh\nexit 0\n");
            triens::BridgeConfig config = ConfigFor(node, script);
            std::string reply;
            std::string error;
            const bool ok = triens::RunBridge(config, "example.eth", &reply, &error);
            // The lookup must FAIL: the child produced no reply at all.
            // Reaching this line at all proves the wallet survived the
            // SIGPIPE.
            Require(!ok, "a bridge that exits early cannot answer");
            Require(!error.empty(), "the refusal must say why");
            std::filesystem::remove(node);
            std::filesystem::remove(script);
        }

        // ---- 4. a valid, answering bridge -----------------------------
        {
            const auto node = WriteScript("node4", "#!/bin/sh\nexec /bin/sh \"$1\"\n");
            const auto script = WriteScript("good",
                "#!/bin/sh\nread NAME\nprintf '%s' '{\"ok\":true,\"candidate\":{\"name\":\"example.eth\"}}'\n");
            triens::BridgeConfig config = ConfigFor(node, script);
            std::string reply;
            std::string error;
            Require(triens::RunBridge(config, "example.eth", &reply, &error),
                    "a working bridge must succeed: " + error);
            Require(reply.find("example.eth") != std::string::npos,
                    "the reply must carry the answer: " + reply);
            std::filesystem::remove(node);
            std::filesystem::remove(script);
        }

        // ---- 5. an unconfigured bridge --------------------------------
        {
            triens::BridgeConfig config;   // empty
            Require(!config.Valid(), "an empty config must not be valid");
            std::string reply;
            std::string error;
            Require(!triens::RunBridge(config, "example.eth", &reply, &error),
                    "an unconfigured bridge must be refused");
            Require(error.find("not configured") != std::string::npos,
                    "the refusal must say why: " + error);
        }

        std::cout << "PASS: the bridge refuses a hang, a flood, an early exit and an "
                     "unconfigured runtime; a working bridge answers\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
