// Copyright (c) 2025-2026 Triangles developers
// Embedded Tor integration - runs Tor in-process as a library
// Distributed under the MIT/X11 software license
//
// BUILD REQUIREMENT: Link against libtor.a built from the official Tor source.
//
// This file compiles in two modes:
//   1. ENABLE_TOR_EMBEDDED defined: full embedded Tor via tor_api.h
//   2. ENABLE_TOR_EMBEDDED not defined: stubs that fall back to external tor_process

#include "tor_embedded.h"
#ifdef __APPLE__
#include "tor_state_rename_macos.h"
#endif
#include "../util.h"
#include "../net.h"

#include <filesystem>
#include <thread>
#include <fstream>
#include <cstring>
#include <chrono>
#include <ctime>
#include <vector>
#include <string>
#include <signal.h>

#ifdef WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <pthread.h>
// For the atomic exclusive create (O_CREAT|O_EXCL) used to reserve a
// quarantine name without truncating an existing one.
#include <fcntl.h>
#include <cerrno>
#include <cstring>

#ifdef __linux__
// renameat2(RENAME_EXCHANGE) swaps two directory entries atomically. It is
// the primitive that lets us move the legacy state directory into the
// quarantine name without ever leaving the name free for another process
// to take. glibc only declares it from 2.28 onwards with _GNU_SOURCE, so
// declare it ourselves when it is missing.
#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE (1 << 1)
#endif
extern "C" int renameat2(int olddirfd, const char* oldpath,
                         int newdirfd, const char* newpath,
                         unsigned int flags);
#endif // __linux__
#endif // WIN32

#ifdef ENABLE_TOR_EMBEDDED
// Official Tor C API (tor >= 0.4.5)
extern "C" {
#include <tor_api.h>
}
#endif

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Testable helpers. These carry the production logic; CTorEmbedded::Start()
// calls them. They are free functions so the unit tests exercise the same
// code the daemon runs, rather than a copy that can drift.
// ---------------------------------------------------------------------------

std::filesystem::path NormaliseTorDataDir(const std::filesystem::path& walletDataDir, std::string* errorOut)
{
    // Absolute, single-separator. See the header for why.
    // The error_code overloads are used so a bad path cannot throw out of
    // a startup routine.
    std::error_code ec;
    fs::path abs = fs::absolute(walletDataDir / "tor_data", ec);
    if (ec) {
        // The caller MUST be told: continuing with a relative or otherwise
        // invalid data path would make tor resolve it against the CWD.
        if (errorOut) {
            *errorOut = "Cannot resolve the Tor data directory " +
                        (walletDataDir / "tor_data").string() + " to an absolute path: " +
                        ec.message();
        }
        return (walletDataDir / "tor_data").lexically_normal();
    }
    return abs.lexically_normal();
}

bool RepairLegacyTorStateLayout(const fs::path& torDataDir, std::string* errorOut)
{
    return RepairLegacyTorStateLayoutImpl(torDataDir, nullptr, errorOut);
}

bool RepairLegacyTorStateLayoutImpl(const fs::path& torDataDir, const std::function<bool(fs::path, fs::path, std::error_code&)>& renameFn, std::string* errorOut)
{
    fs::path statePath = torDataDir / "state";
    std::error_code ec;
    const bool exists = fs::exists(statePath, ec);
    if (ec) {
        // The inspection itself failed (permissions, a broken mount). We
        // cannot tell whether there is a legacy directory, so we must NOT
        // report "nothing to do" - that would hide the problem.
        if (errorOut) {
            *errorOut = "Cannot inspect the Tor state path " + statePath.string() +
                        ": " + ec.message();
        }
        printf("WARNING: %s\n", errorOut ? errorOut->c_str() : "cannot inspect the Tor state path");
        return false;
    }
    if (!exists) {
        // Nothing there - correct, and nothing to do.
        return false;
    }
    std::error_code dirEc;
    const bool isDir = fs::is_directory(statePath, dirEc);
    if (dirEc) {
        if (errorOut) {
            *errorOut = "Cannot inspect the Tor state path " + statePath.string() +
                        ": " + dirEc.message();
        }
        printf("WARNING: %s\n", errorOut ? errorOut->c_str() : "cannot inspect the Tor state path");
        return false;
    }
    if (!isDir) {
        // The regular FILE that modern tor writes. Correct - leave it alone.
        return false;
    }

    // Legacy layout: a `state/` DIRECTORY. Move it aside so tor can create
    // its `state` FILE in the data dir.
    //
    // The previous code quarantined `state` whenever it was a regular FILE
    // instead - deleting the valid modern state on every launch, which is
    // what produced the 48 `state.corrupt-*` files on SAMI-PC and the
    // permanently non-functional wallet proxy.
    auto now = std::chrono::system_clock::now();
    auto t = std::chrono::system_clock::to_time_t(now);
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", std::gmtime(&t));
    const std::string tsStr(ts);

    std::error_code ec2;
    // CLAIM the quarantine name atomically, with no window in which another
    // process could take it.
    //
    // The naive approach - create a placeholder, remove it, then rename over
    // it - is broken: between the remove and the rename another process can
    // create that name, and POSIX rename() REPLACES it. The incumbent's data
    // would be destroyed, and the failure-cleanup path would delete it too.
    //
    // The claim uses link(), which fails atomically if the destination
    // already exists and never replaces anything:
    //
    //   1. create a unique temp file in the SAME directory
    //   2. link(temp, quarantine)  -> EEXIST if the name is taken
    //   3. unlink(temp)            -> only the TEMP name goes; the claim
    //                                 stays, under the name we own
    //
    // The quarantine name is never unlinked between the claim and the move,
    // so no incumbent can be destroyed in that window.
    //
    // Windows has no link(); there CreateFile(CREATE_NEW) is the atomic
    // exclusive create, and MoveFileEx without MOVEFILE_REPLACE_EXISTING
    // refuses to replace an existing destination.
    fs::path quarantine;
    for (int i = 0; i < 1000; i++) {
        const std::string suffix = (i == 0) ? tsStr : tsStr + "-" + std::to_string(i);
        fs::path candidate = torDataDir / (std::string("state.legacy-dir-") + suffix);

#ifdef __APPLE__
        if (!renameFn) {
            // Darwin can claim the unused name and move the directory in one
            // operation. Never unlink an incumbent or fall back to a replacing
            // rename if the volume does not implement exclusive rename.
            ec2 = tor_state::RenameExclusive(statePath.c_str(), candidate.c_str());
            if (!ec2) {
                printf("Tor state was a legacy DIRECTORY — moved to %s so Tor can write its "
                       "state file.\n", candidate.filename().string().c_str());
                return true;
            }
            if (ec2 == std::errc::file_exists)
                continue;
            if (errorOut)
                *errorOut = "Could not move the legacy Tor state directory " + statePath.string() +
                            " to " + candidate.string() + ": " + ec2.message();
            printf("WARNING: could not move legacy Tor state directory %s to %s: %s\n",
                   statePath.string().c_str(), candidate.string().c_str(), ec2.message().c_str());
            return false;
        }
#endif

#ifdef WIN32
        // Windows: CreateFile with CREATE_NEW fails if the path exists.
        HANDLE h = CreateFileA(candidate.string().c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            quarantine = candidate;
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
            if (errorOut) {
                *errorOut = "Cannot claim a quarantine name for the legacy Tor state directory " +
                            statePath.string();
            }
            return false;
        }
#else
        // 1. a unique temp file in the same directory
        fs::path tmp = candidate;
        tmp += ".claim";
        int fd = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd < 0) {
            if (errno != EEXIST) {
                if (errorOut) {
                    *errorOut = "Cannot create the quarantine claim file " + tmp.string() +
                                ": " + strerror(errno);
                }
                printf("WARNING: %s\n", errorOut ? errorOut->c_str() : "cannot create the claim file");
                return false;
            }
            continue;  // the temp name is taken too - try the next index
        }
        ::close(fd);

        // 2. link() it to the candidate name: fails atomically if taken
        if (::link(tmp.c_str(), candidate.c_str()) != 0) {
            const int linkErr = errno;
            // Remove only OUR temp file.
            ::unlink(tmp.c_str());
            if (linkErr == EEXIST) {
                continue;  // the name is taken - try the next index
            }
            if (errorOut) {
                *errorOut = "Cannot claim the quarantine name " + candidate.string() +
                            ": " + strerror(linkErr);
            }
            printf("WARNING: %s\n", errorOut ? errorOut->c_str() : "cannot claim the quarantine name");
            return false;
        }

        // 3. drop only the temp name; the claim under OUR name stays
        ::unlink(tmp.c_str());
        quarantine = candidate;
        break;
#endif
    }
    if (quarantine.empty()) {
        if (errorOut) {
            *errorOut = "Could not find an unused quarantine name for the legacy Tor state directory " +
                        statePath.string();
        }
        printf("WARNING: could not find an unused quarantine name for the legacy Tor "
               "state directory %s - leaving it in place.\n", statePath.string().c_str());
        return false;
    }

    try {
        if (renameFn) {
            // Injected rename (test hook). The hook performs the move and
            // reports success/failure; a failing hook must leave the source
            // in place. We then honour whatever error it set.
            std::error_code hookEc;
            const bool ok = renameFn(statePath, quarantine, hookEc);
            if (!ok) {
                ec2 = hookEc ? hookEc
                             : std::make_error_code(std::errc::operation_not_permitted);
            }
        } else {
#ifdef WIN32
            // MoveFileEx WITHOUT MOVEFILE_REPLACE_EXISTING refuses to replace
            // an existing destination, so an incumbent can never be
            // destroyed by this move.
            if (!MoveFileExA(statePath.string().c_str(), quarantine.string().c_str(), 0)) {
                ec2 = std::make_error_code(std::errc::operation_not_permitted);
            }
#elif defined(__linux__)
            // The destination is the empty file WE claimed moments ago (the
            // link() above proved the name was free and we own it), so
            // replacing it destroys nothing of anyone else's.
            //
            // POSIX rename() cannot replace a regular FILE with a
            // DIRECTORY (it fails with ENOTDIR/EISDIR), so the claim file
            // has to go first. Doing that leaves a tiny window in which
            // another process could take the name, so prefer
            // renameat2(RENAME_EXCHANGE), which swaps the two entries
            // ATOMICALLY - the claim and the legacy directory exchange
            // places in one step, and the name is never free.
            //
            // If renameat2 is unavailable, fall back to remove-then-rename.
            if (::renameat2(AT_FDCWD, statePath.c_str(),
                            AT_FDCWD, quarantine.c_str(),
                            RENAME_EXCHANGE) == 0) {
                // The exchange happened: the legacy directory is now at the
                // quarantine name, and our empty claim file is at the old
                // `state` name. Drop the claim file.
                std::error_code rmEc;
                fs::remove(statePath, rmEc);
                if (rmEc) {
                    printf("WARNING: could not remove the quarantine claim file %s: %s\n",
                           statePath.string().c_str(), rmEc.message().c_str());
                }
            } else {
                // Fall back: remove our own empty claim, then rename.
                std::error_code rmEc;
                fs::remove(quarantine, rmEc);
                if (rmEc) {
                    ec2 = rmEc;
                }
                if (!ec2) {
                    fs::rename(statePath, quarantine, ec2);
                }
            }
#else
            ec2 = std::make_error_code(std::errc::operation_not_supported);
#endif
        }
        if (ec2) {
            // The rename failed. Leave the legacy directory exactly where it
            // is - it is the only copy of that data - and report it. The
            // caller can decide what to do; deleting the source here would
            // be data loss.
            if (errorOut) {
                *errorOut = "Could not move the legacy Tor state directory " + statePath.string() +
                            " to " + quarantine.string() + ": " + ec2.message();
            }
            // Clean up ONLY the claim WE made. The link() above proved the
            // name was free and that we own it, so removing it cannot
            // destroy an incumbent's data. The original migration cause is
            // preserved - the cleanup's own error must not overwrite it.
            std::error_code cleanupEc;
            fs::remove(quarantine, cleanupEc);
            if (cleanupEc) {
                printf("WARNING: could not remove the quarantine claim %s: %s\n",
                       quarantine.string().c_str(), cleanupEc.message().c_str());
            }
            printf("WARNING: could not move the legacy Tor state directory %s to %s: %s\n",
                   statePath.string().c_str(), quarantine.string().c_str(), ec2.message().c_str());
            return false;
        }
        printf("Tor state was a legacy DIRECTORY — moved to %s so Tor can write its "
               "state file.\n", quarantine.filename().string().c_str());
    } catch (const std::exception& e) {
        if (errorOut) {
            *errorOut = "Could not move the legacy Tor state directory " + statePath.string() +
                        ": " + e.what();
        }
        // Clean up only the claim we made (see above).
        std::error_code cleanupEc;
        fs::remove(quarantine, cleanupEc);
        if (cleanupEc) {
            printf("WARNING: could not remove the quarantine claim %s: %s\n",
                   quarantine.string().c_str(), cleanupEc.message().c_str());
        }
        printf("WARNING: could not move legacy Tor state directory %s: %s\n",
               statePath.string().c_str(), e.what());
        // Leave the directory in place - it is the only copy of that data.
        return false;
    }
    return true;
}

std::vector<std::string> BuildEmbeddedTorArgv(int socksPort,
                                              const std::string& torDataDir,
                                              bool hiddenServiceEnabled,
                                              int hiddenServicePort)
{
    std::vector<std::string> argv;
    argv.push_back("tor");  // program name (argv[0])
    argv.push_back("--SocksPort");
    argv.push_back(std::to_string(socksPort));
    argv.push_back("--DataDirectory");
    argv.push_back(torDataDir);
    if (hiddenServiceEnabled) {
        argv.push_back("--HiddenServiceDir");
        argv.push_back((fs::path(torDataDir) / "hidden_service").string());
        argv.push_back("--HiddenServiceVersion");
        argv.push_back("3");
        argv.push_back("--HiddenServicePort");
        argv.push_back(std::to_string(hiddenServicePort) + " 127.0.0.1:" + std::to_string(hiddenServicePort));
    }
    // NOTE: --AvoidDiskWrites must NOT be passed.
    //
    // Tor gates circuit persistence on it (src/core/or/circuitstats.c:
    // `if (!unit_tests && !get_options()->AvoidDiskWrites)`). With it on,
    // the 'state' file never records a circuit - it stays a 209-byte stub
    // ("Dormant 0", no circuits) instead of the ~9 KB it should be. On the
    // next launch tor has no circuit to reuse, every SOCKS5 request through
    // the wallet's proxy fails with "Error reading proxy response", and the
    // wallet sits at "Fetching seed list ... (via Tor)" with zero outbound
    // peers forever.
    //
    // It also breaks the hidden service: a tor with no persisted circuits
    // cannot complete the rendezvous, so the .onion never becomes
    // reachable from outside ("No more HSDir available to query").
    //
    // The disk cost is trivial next to the wallet's own block store.
    argv.push_back("--Log");
    argv.push_back("notice stderr");
    return argv;
}


// How long to wait for the embedded Tor to become USABLE.
//
// The standalone tor bootstrapped to 100% in 6-7 seconds with a warm
// cache, but a COLD cache (no microdescriptors, no consensus) can take
// a minute or more. The old 60-second limit was both too short for a
// cold start and, worse, it was measuring the wrong thing: the SOCKS
// PORT, which Tor opens within a second whether or not it works.
static const int TOR_READY_TIMEOUT_SECONDS = 300;

// ========================================================================
//  Embedded Tor readiness
//
//  An open SOCKS port proves NOTHING. Tor opens its listeners early,
//  long before it has a consensus or any circuits - on SAMI-PC the
//  embedded Tor had its SOCKS port up in ONE second and then never
//  bootstrapped: no consensus, no circuits, a 209-byte "Dormant 0"
//  state stub, and every SOCKS5 request failed with "Error reading
//  proxy response".
//
//  So the wallet must ask Tor itself. The in-process control socket
//  answers the same GETINFO queries a control port does:
//    GETINFO status/bootstrap-phase   -> "NOTICE BOOTSTRAP PROGRESS=100 ... TAG=done"
//    GETINFO status/circuit-established -> "250 OK" / "250 circuit-status ... 0"
//
//  Both must be good before the proxy is used.
// ========================================================================

namespace {

// Send a control command and return the first reply line.
std::string ControlQuery(TorControlSocket sock, const std::string& command)
{
    if (sock < 0) return std::string();
#ifdef WIN32
    if (sock == INVALID_SOCKET) return std::string();
#endif
    const std::string request = command + "\r\n";
#ifdef WIN32
    int sent = ::send(sock, request.c_str(), (int)request.size(), 0);
#else
    ssize_t sent = ::write(sock, request.c_str(), request.size());
#endif
    if (sent <= 0) return std::string();

    // Read the reply. The control protocol is line based; the reply we
    // want is on one of the first few lines.
    std::string reply;
    char buf[512];
    for (int i = 0; i < 8; i++) {
#ifdef WIN32
        int got = ::recv(sock, buf, (int)sizeof(buf), 0);
#else
        ssize_t got = ::read(sock, buf, sizeof(buf));
#endif
        if (got <= 0) break;
        reply.append(buf, (size_t)got);
        if (reply.find('\n') != std::string::npos) break;
    }
    // Keep the first line only - that is where the answer is.
    const size_t nl = reply.find('\n');
    if (nl != std::string::npos) reply.resize(nl);
    return reply;
}

// Is Tor bootstrapped to 100%?
bool TorIsBootstrapped(TorControlSocket sock)
{
    const std::string reply = ControlQuery(sock, "GETINFO status/bootstrap-phase");
    if (reply.empty()) return false;
    return TorControlReportsBootstrapped(reply);
}

// Does Tor have at least one established circuit?
bool TorHasCircuit(TorControlSocket sock)
{
    return TorControlReportsCircuit(ControlQuery(sock, "GETINFO status/circuit-established"));
}

} // namespace

bool TorControlReportsCircuit(const std::string& reply)
{
    if (reply.empty()) return false;
    // "250-status/circuit-established=1" (or "=0").
    //
    // The old code looked for "250 circuit-status <n>", which is the
    // reply to a DIFFERENT query (status/circuit-status) - so the
    // check never matched and the embedded Tor never became ready.
    const size_t pos = reply.find("status/circuit-established=");
    if (pos == std::string::npos) return false;
    const std::string tail = reply.substr(pos + strlen("status/circuit-established="));
    const size_t numStart = tail.find_first_of("0123456789");
    if (numStart == std::string::npos) return false;
    return tail.substr(numStart, 1) != "0";
}

bool TorControlReportsBootstrapped(const std::string& reply)
{
    if (reply.empty()) return false;
    // "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=100 ...
    // TAG=done" - the progress and the tag both say the bootstrap
    // finished.
    return reply.find("PROGRESS=100") != std::string::npos ||
           reply.find("TAG=done") != std::string::npos;
}

bool TorReadinessFromStateFile(const fs::path& stateFile)
{
    std::error_code ec;
    if (!fs::exists(stateFile, ec) || ec) return false;

    // The CONTENT is what matters, not the size. A bootstrapped Tor
    // records its circuits in the state file - "CircuitBuildTimeBin"
    // lines - and a Tor that never bootstrapped leaves a ~209 byte
    // "Dormant 0" stub with no circuit entries.
    //
    // Checking the size alone would accept a stale or unrelated file
    // of any size, so the circuit entries are what is actually looked
    // for.
    std::ifstream in(stateFile);
    if (!in.is_open()) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("CircuitBuildTimeBin", 0) == 0) return true;
    }
    return false;
}

bool CTorEmbedded::IsReady() const
{
    const TorControlSocket sock = controlSocket.load();
    if (sock < 0) {
        // No control socket (a build without the embedded Tor, or the
        // socket setup failed). The fallback is the STATE FILE: a
        // bootstrapped Tor records its circuits there, so a state file
        // with circuit entries means Tor has bootstrapped. An empty or
        // absent state file means it has not.
        if (!running.load()) return false;
        return TorReadinessFromStateFile(fs::path(torDataDir) / "state");
    }
    if (!running.load()) return false;
    return TorIsBootstrapped(sock) && TorHasCircuit(sock);
}

// Singleton
CTorEmbedded* CTorEmbedded::instance = nullptr;

CTorEmbedded* CTorEmbedded::GetInstance()
{
    if (!instance)
        instance = new CTorEmbedded();
    return instance;
}

CTorEmbedded::CTorEmbedded()
    : running(false)
    , socksPort(DEFAULT_SOCKS_PORT)
    , hiddenServicePort(24112)
    , hiddenServiceEnabled(true)
{
}

CTorEmbedded::~CTorEmbedded()
{
    Stop();
}

std::string CTorEmbedded::GetSocksProxy() const
{
    return "127.0.0.1:" + std::to_string(GetSocksPort());
}

CTorEmbedded::Status CTorEmbedded::GetStatus() const
{
    const std::lock_guard<std::mutex> lock(statusMutex);
    return {running.load(), socksPort, hiddenServicePort, hiddenServiceEnabled, onionHostname, lastError};
}

void CTorEmbedded::ResetStatus(int socks, int hsPort, bool enableHiddenService)
{
    const std::lock_guard<std::mutex> lock(statusMutex);
    socksPort = socks;
    hiddenServiceEnabled = enableHiddenService;
    hiddenServicePort = enableHiddenService ? hsPort : 0;
    onionHostname.clear();
    lastError.clear();
}

void CTorEmbedded::SetOnionAddress(const std::string& value)
{
    const std::lock_guard<std::mutex> lock(statusMutex);
    onionHostname = value;
}

void CTorEmbedded::SetStartupError(const std::string& value)
{
    const std::lock_guard<std::mutex> lock(statusMutex);
    lastError = value;
}

#ifdef ENABLE_TOR_EMBEDDED

// ========================================================================
//  Embedded mode: Tor runs in-process via libtor.a / tor_api.h
// ========================================================================

// The Tor thread entry point.  tor_run_main() blocks until Tor shuts down.
static void TorThreadFunc(std::vector<std::string> argv_strings)
{
    // Build a C argv array that tor_run_main expects.
    std::vector<char*> argv_ptrs;
    for (auto& s : argv_strings)
        argv_ptrs.push_back(&s[0]);
    argv_ptrs.push_back(nullptr);

    tor_main_configuration_t* cfg = tor_main_configuration_new();
    if (!cfg) {
        printf("ERROR: tor_main_configuration_new() failed\n");
        CTorEmbedded::GetInstance()->SetRunning(false);
        return;
    }

    // argc does not count the trailing nullptr
    int rc = tor_main_configuration_set_command_line(
        cfg, (int)(argv_ptrs.size() - 1), argv_ptrs.data());
    if (rc != 0) {
        printf("ERROR: tor_main_configuration_set_command_line() returned %d\n", rc);
        tor_main_configuration_free(cfg);
        CTorEmbedded::GetInstance()->SetRunning(false);
        return;
    }

    printf("Embedded Tor starting (SOCKS %d, HS port %d)...\n",
           CTorEmbedded::GetInstance()->GetSocksPort(),
           CTorEmbedded::GetInstance()->GetHiddenServicePort());

    // Set up the CONTROL SOCKET before tor_run_main() so the wallet can
    // ask Tor whether it has actually bootstrapped.
    //
    // This is the in-process equivalent of a control port: no external
    // tor, no extra process - just a socket the embedded Tor answers
    // GETINFO queries on. It is the ONLY reliable way to tell "the SOCKS
    // port is open" (which Tor does long before it is usable) from "Tor
    // is ready to carry traffic".
    tor_control_socket_t controlSocket = tor_main_configuration_setup_control_socket(cfg);
    CTorEmbedded::GetInstance()->SetControlSocket(controlSocket);

    // This blocks until Tor exits
    rc = tor_run_main(cfg);
    tor_main_configuration_free(cfg);

    printf("Embedded Tor exited with code %d\n", rc);
    CTorEmbedded::GetInstance()->SetRunning(false);
}

bool CTorEmbedded::Start(int socks, int hsPort, bool enableHiddenService)
{
    if (running.load()) return true;

    ResetStatus(socks, hsPort, enableHiddenService);

    // Prepare Tor data directory under the wallet's data dir.
    // Normalise to an absolute, single-separator path: GetDataDir() returns a
    // forward-slash root ("E:/Coins/TRI") and joining "tor_data" appends a
    // backslash, giving "E:/Coins/TRI\tor_data". Tor warns about that and
    // resolves such a path against the CWD, which is not the data dir when
    // the GUI is launched from elsewhere. The SAME normalised value is used
    // for the --DataDirectory argv below and for the torrc the standalone
    // tor path writes, so the two never disagree.
    {
        std::string normError;
        torDataDir = NormaliseTorDataDir(fs::path(::GetDataDir()), &normError).string();
        if (!normError.empty()) {
            SetStartupError(normError);
            printf("ERROR: %s\n", GetStartupError().c_str());
            return false;
        }
    }
    {
        // Non-throwing forms: a failure here must produce a clear startup
        // error, not an unhandled exception that kills the wallet.
        std::error_code ec;
        fs::create_directories(torDataDir, ec);
        if (ec) {
            SetStartupError("Cannot create the Tor data directory " + torDataDir + ": " + ec.message());
            printf("ERROR: %s\n", GetStartupError().c_str());
            return false;
        }
        // CRITICAL: Tor refuses to use a DataDirectory readable by other
        // users. Without 0700, tor_run_main() returns -1 and the embedded
        // Tor never starts.
        fs::permissions(torDataDir, fs::perms::owner_all, fs::perm_options::replace, ec);
        if (ec) {
            SetStartupError("Cannot set permissions on the Tor data directory " + torDataDir + ": " + ec.message());
            printf("ERROR: %s\n", GetStartupError().c_str());
            return false;
        }
    }

    // Repair the LEGACY `state`-as-directory layout. A regular `state` FILE
    // is what modern tor writes and is left alone - see
    // RepairLegacyTorStateLayout() for why the old inverted check broke the
    // wallet proxy.
    //
    // A failure here is NOT fatal - the legacy directory is left in place
    // and tor will report the problem itself - but the reason is recorded
    // so the operator sees it in the startup error.
    {
        std::string migrationError;
        if (!RepairLegacyTorStateLayout(fs::path(torDataDir), &migrationError)) {
            if (!migrationError.empty()) {
                SetStartupError(migrationError);
                printf("WARNING: %s\n", GetStartupError().c_str());
            }
        }
    }

    std::string hsDir;
    if (hiddenServiceEnabled) {
        hsDir = (fs::path(torDataDir) / "hidden_service").string();
        std::error_code ec;
        fs::create_directories(hsDir, ec);
        if (ec) {
            SetStartupError("Cannot create the Tor hidden service directory " + hsDir + ": " + ec.message());
            printf("ERROR: %s\n", GetStartupError().c_str());
            return false;
        }
        // CRITICAL: Tor rejects hidden service directories that are not 0700
        // ("Permissions on directory ... are too permissive") and aborts config
        // validation with code -1. This was the root cause of "Embedded Tor
        // exited with code -1" — fs::create_directories honors umask (0022 on
        // most Linux systems), leaving the dir at 0755. Force 0700 after creation.
        fs::permissions(hsDir, fs::perms::owner_all, fs::perm_options::replace, ec);
        if (ec) {
            SetStartupError("Cannot set permissions on the Tor hidden service directory " + hsDir + ": " + ec.message());
            printf("ERROR: %s\n", GetStartupError().c_str());
            return false;
        }
    }

    // Build the argv for tor_run_main. The production helper is used so the
    // unit tests assert the SAME argv the daemon runs.
    std::vector<std::string> argv =
        BuildEmbeddedTorArgv(socksPort, torDataDir, hiddenServiceEnabled, hiddenServicePort);

    running.store(true);

    // Launch Tor on a dedicated thread (tor_run_main blocks)
    // We keep the handle (do NOT detach) so Stop() can join the thread.
    // A detached thread that is still running will block process exit
    // indefinitely on both Windows and Linux.
    torThread = std::thread(TorThreadFunc, argv);

    // Wait for the embedded Tor to become USABLE - the port open AND
    // the bootstrap finished AND a circuit built.
    printf("Waiting for embedded Tor to bootstrap...\n");
    for (int i = 0; i < TOR_READY_TIMEOUT_SECONDS; i++) {
        MilliSleep(1000);
        if (fShutdown) {
            Stop();
            return false;
        }

        // Quick port check
#ifdef WIN32
        SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock != INVALID_SOCKET) {
#else
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock >= 0) {
#endif
            struct sockaddr_in addr;
            memset(&addr, 0, sizeof(addr));
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(socksPort);
            bool up = (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) == 0);
#ifdef WIN32
            closesocket(sock);
#else
            close(sock);
#endif
            if (up) {
                // The port is open, but that proves nothing: Tor opens
                // its listeners long before it can carry traffic. Keep
                // waiting until Tor reports that it has bootstrapped and
                // has a circuit.
                if (!GetInstance()->IsReady()) {
                    if (i == 0 || i % 5 == 0) {
                        printf("Embedded Tor SOCKS port %d is up, waiting for the "
                               "bootstrap to finish...\n", socksPort);
                    }
                    continue;
                }
                printf("Embedded Tor SOCKS proxy ready on port %d (took %ds)\n", socksPort, i + 1);

                // Read .onion hostname if available
                if (hiddenServiceEnabled) {
                    fs::path hostnameFile = fs::path(hsDir) / "hostname";
                    std::error_code hostnameEc;
                    if (fs::exists(hostnameFile, hostnameEc)) {
                        std::ifstream f(hostnameFile.string().c_str());
                        std::string hostname;
                        if (f.is_open())
                            std::getline(f, hostname);
                        SetOnionAddress(hostname);
                        if (!hostname.empty())
                            printf("Tor hidden service: %s\n", hostname.c_str());
                    }
                }
                return true;
            }
        }

        if (!running.load()) {
            SetStartupError("Embedded Tor thread exited during bootstrap before the SOCKS proxy became available.");
            printf("ERROR: Embedded Tor thread exited during bootstrap\n");
            return false;
        }
    }

    SetStartupError(strprintf("Embedded Tor did not become ready on port %d within %d seconds.",
                              socksPort, TOR_READY_TIMEOUT_SECONDS));
    printf("ERROR: %s\n", GetStartupError().c_str());
    // The Tor process is still running and may yet bootstrap - the
    // wallet keeps the proxy and retries - but the startup error is
    // recorded so the operator sees WHY there are no peers.
    return true;
}

void CTorEmbedded::Stop()
{
    if (!running.load()) {
        // Not running; just make sure the thread handle is released
        if (torThread.joinable()) torThread.join();
        return;
    }
    printf("Requesting embedded Tor shutdown...\n");

    // tor_run_main respects signals; raise SIGTERM to trigger graceful exit.
    // On Linux this causes tor_run_main to return and the thread to exit.
    // On Windows there is no signal mechanism in tor_api 0.4.x — we have to
    // wait for tor_run_main to return on its own (the shutdown path is
    // triggered by the `running` flag being observed by the calling code,
    // but tor_run_main itself does not poll it). In practice Tor exits when
    // the process exits, so we just join with a timeout below.
#if !defined(WIN32) || defined(__MINGW32__)
    // MINGW std::thread is pthread-based, so signal-based shutdown works
    // there too. Raise SIGTERM so tor_run_main can observe it.
    raise(SIGTERM);
#endif

    // Give Tor up to 5 seconds to shut down cleanly.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (torThread.joinable() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!running.load()) {
            // Tor's TorThreadFunc sets running=false after tor_run_main returns.
            torThread.join();
            break;
        }
    }

    if (torThread.joinable()) {
        // Tor did not exit cleanly within 5 seconds. Force-terminate the
        // thread as a last resort — we are about to exit the process anyway.
        printf("WARNING: embedded Tor did not exit within 5s; force-terminating thread\n");
#if defined(WIN32) && !defined(__MINGW32__)
        // MSVC std::thread::native_handle_type is HANDLE (a pointer) on
        // Windows. TerminateThread is unsafe but the process is exiting.
        TerminateThread(torThread.native_handle(), 0);
        WaitForSingleObject(torThread.native_handle(), 1000);
        // After TerminateThread the handle is still valid; detach to release.
        torThread.detach();
#else
        // Linux + MINGW: std::thread is pthread-based, native_handle() returns
        // pthread_t. pthread_cancel is async: the thread exits at its next
        // cancellation point (or immediately for C code with no cancellation
        // points — in which case the join blocks until tor_run_main returns).
        //
        // Use std::thread::join(), NOT pthread_join() followed by
        // detach(). pthread_join() on the native handle consumes the
        // joinable state, so the subsequent detach() operated on a
        // non-joinable std::thread - undefined behaviour that can terminate
        // the process. std::thread::join() is the single, correct way to
        // finish the thread: it drains the thread and leaves the std::thread
        // object non-joinable so the destructor is safe.
        pthread_cancel(torThread.native_handle());
        torThread.join();
#endif
    }

    running.store(false);
}

#else // !ENABLE_TOR_EMBEDDED

// ========================================================================
//  Fallback stubs: embedded Tor not compiled in, use external tor_process
// ========================================================================

#include "tor_process.h"

bool CTorEmbedded::Start(int socks, int hsPort, bool enableHiddenService)
{
    printf("Embedded Tor not compiled in. Using external Tor process.\n");
    // Delegate to the external process manager
    ResetStatus(socks, hsPort, enableHiddenService);
    // StartTorProcess takes the WALLET data dir and derives the tor data dir
    // from it (see CTorProcess::Start). Passing an already-normalised tor
    // dir here would make it append "tor_data" a second time, giving
    // <wallet>/tor_data/tor_data - a DIFFERENT directory from the one the
    // embedded path uses, so the two paths would keep their state apart.
    std::error_code walletEc;
    fs::path walletDataDir = fs::absolute(fs::path(::GetDataDir()), walletEc).lexically_normal();
    if (walletEc) {
        SetStartupError("Cannot resolve the wallet data directory to an absolute path: " +
                        walletEc.message());
        printf("ERROR: %s\n", GetStartupError().c_str());
        return false;
    }
    std::string normError;
    torDataDir = NormaliseTorDataDir(walletDataDir, &normError).string();
    if (!normError.empty()) {
        SetStartupError(normError);
        printf("ERROR: %s\n", GetStartupError().c_str());
        return false;
    }
    running.store(StartTorProcess(walletDataDir.string(), socksPort, hiddenServicePort, hiddenServiceEnabled));
    if (!running.load()) {
        SetStartupError(CTorProcess::GetInstance()->GetStartupError());
    }
    return running.load();
}

void CTorEmbedded::Stop()
{
    StopTorProcess();
    running.store(false);
}

#endif // ENABLE_TOR_EMBEDDED

// ========================================================================
//  Global hooks (called from init.cpp)
// ========================================================================

bool StartEmbeddedTor()
{
    if (GetBoolArg("-notor", false)) {
        printf("Tor disabled by -notor flag\n");
        return false;
    }

    bool enableHiddenService = GetBoolArg("-torhiddenservice", true);
    int socksPort = GetArg("-torsocks", CTorEmbedded::DEFAULT_SOCKS_PORT);
    int hsPort    = enableHiddenService ? GetArg("-torhsport", GetListenPort()) : 0;

    return CTorEmbedded::GetInstance()->Start(socksPort, hsPort, enableHiddenService);
}

void StopEmbeddedTor()
{
    CTorEmbedded::GetInstance()->Stop();
}
