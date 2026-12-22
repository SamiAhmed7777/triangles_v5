// Copyright (c) 2025-2026 Triangles developers
// Embedded Tor integration - runs Tor in-process as a library
// Distributed under the MIT/X11 software license

#ifndef TRIANGLES_TOR_EMBEDDED_H
#define TRIANGLES_TOR_EMBEDDED_H

#include <string>
#include <atomic>

// The control socket to the embedded Tor. tor_api.h declares the type,
// but it is only available when the embedded Tor is compiled in - so
// the type is mirrored here as a plain int (a socket descriptor on
// POSIX, a SOCKET on Windows, which is also an integer handle).
//
// The value is stored as an int so the header does not have to depend
// on the tor build configuration.
using TorControlSocket = int;

#include <mutex>
#include <filesystem>
#include <functional>
#include <system_error>
#include <thread>
#include <vector>
// ---------------------------------------------------------------------------
// Testable helpers for the embedded Tor startup path.
//
// These are free functions rather than private methods so the unit tests can
// exercise the REAL production logic (the 2026-12-21 regression came from
// the logic being wrong, and a test that duplicates it would not have
// caught the bug).
// ---------------------------------------------------------------------------

// Normalise a Tor data directory to an absolute, single-separator path.
// GetDataDir() returns a forward-slash root ("E:/Coins/TRI") and joining
// "tor_data" appends a backslash, giving "E:/Coins/TRI\tor_data". Tor warns
// about such paths and resolves them against the CWD, which is not the data
// dir when the GUI is launched from elsewhere.
// `errorOut` (optional) receives a human-readable reason when the path
// cannot be resolved to an absolute path. The caller MUST surface it:
// continuing with a relative path would make tor resolve it against the
// CWD instead of the wallet's data directory.
std::filesystem::path NormaliseTorDataDir(const std::filesystem::path& walletDataDir,
                                          std::string* errorOut = nullptr);

// Repair the legacy Tor state layout.
//
// Returns true when a legacy `state/` DIRECTORY was migrated away (modern
// tor, >= 0.4.9, keeps its state in a regular `state` FILE and the wallet's
// own torrc documents that). Returns false when nothing needed doing.
//
// The bug this replaces: the old code quarantined `state` whenever it was a
// regular FILE - i.e. it deleted the VALID modern state on every launch and
// kept only the broken legacy directory. That produced 48 `state.corrupt-*`
// files on SAMI-PC, no persisted circuits, and a permanently non-functional
// wallet proxy.
bool RepairLegacyTorStateLayout(const std::filesystem::path& torDataDir,
                                std::string* errorOut = nullptr);

// The same, with an injectable rename so the unit tests can force the
// failure branch deterministically. `renameFn(from, to, ec)` performs the
// move; when it is supplied, the helper treats the move as failed and
// must leave BOTH the legacy directory and any existing quarantine intact.
//
// `errorOut` (optional) receives a human-readable reason when the
// migration fails, so the caller can propagate it into its startup error.
bool RepairLegacyTorStateLayoutImpl(
    const std::filesystem::path& torDataDir,
    const std::function<bool(std::filesystem::path, std::filesystem::path, std::error_code&)>& renameFn,
    std::string* errorOut = nullptr);

// Build the argv for the embedded tor. Exposed so tests can assert the
// production argv omits --AvoidDiskWrites (which stops tor persisting its
// circuits - tor's own src/core/or/circuitstats.c gates circuitstats writes
// on `!get_options()->AvoidDiskWrites`).
std::vector<std::string> BuildEmbeddedTorArgv(int socksPort,
                                              const std::string& torDataDir,
                                              bool hiddenServiceEnabled,
                                              int hiddenServicePort);

// Embedded Tor state

/// Is the Tor state file evidence that Tor has BOOTSTRAPPED?
///
/// A bootstrapped Tor records its circuits in the state file (a
/// several-KB file with CircuitBuildTimeBin entries). A Tor that never
/// bootstrapped leaves a ~209 byte "Dormant 0" stub. So the state file
/// size is a usable readiness signal when there is no control socket to
/// ask Tor directly.
///
/// This is a free function so the unit test can drive it directly.
bool TorReadinessFromStateFile(const std::filesystem::path& stateFile);

/// Parse a Tor control reply and say whether it reports an ESTABLISHED
/// circuit.
///
/// Tor answers GETINFO status/circuit-established with
/// "250-status/circuit-established=1" when a circuit is established and
/// "...=0" when it is not. This is exposed so the parsing can be tested
/// against the REAL reply formats - the earlier version looked for
/// "250 circuit-status <n>", which is the reply to a different query,
/// so the check never matched and the embedded Tor never became ready.
bool TorControlReportsCircuit(const std::string& reply);

/// Parse a Tor control reply and say whether it reports a COMPLETED
/// bootstrap.
///
/// Tor answers GETINFO status/bootstrap-phase with
/// "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=100 ... TAG=done".
bool TorControlReportsBootstrapped(const std::string& reply);
class CTorEmbedded
{
private:
    static CTorEmbedded* instance;
    std::atomic<bool> running;
    // The in-process control socket to the embedded Tor, or -1 when there
    // is none. Set up before tor_run_main().
    std::atomic<int> controlSocket{-1};
    int socksPort;
    int hiddenServicePort;
    bool hiddenServiceEnabled;
    std::string torDataDir;
    mutable std::mutex statusMutex;
    std::string onionHostname;
    std::string lastError;
    // Tor runs in a background thread; we keep the handle so Stop() can
    // join it instead of leaking a detached thread that blocks process exit.
    // (Detached + still running = OS refuses to exit the process.)
    std::thread torThread;
    void ResetStatus(int socks, int hsPort, bool enableHiddenService);
    void SetOnionAddress(const std::string& value);

public:
    struct Status
    {
        bool running;
        int socksPort;
        int hiddenServicePort;
        bool hiddenServiceEnabled;
        std::string onionHostname;
        std::string lastError;
    };

    // Default for the wallet's built-in Tor SOCKS listener.
    static constexpr int DEFAULT_SOCKS_PORT = 19099;

    static CTorEmbedded* GetInstance();
    Status GetStatus() const;

    CTorEmbedded();
    ~CTorEmbedded();

    // Is the embedded Tor actually READY to carry traffic?
    //
    // An OPEN SOCKS PORT PROVES NOTHING. Tor opens its listeners early,
    // long before it has a consensus or any circuits, so a port that
    // accepts a connection says only that the process is alive. On
    // SAMI-PC the embedded Tor had its SOCKS port up in ONE second and
    // then never bootstrapped: no consensus, no circuits, a 209-byte
    // "Dormant 0" state stub, and every SOCKS5 request failed with
    // "Error reading proxy response".
    //
    // This asks Tor itself, over the in-process control socket, whether
    // it has bootstrapped and whether it has a circuit. Both must be
    // true before the wallet may use the proxy.
    bool IsReady() const;

    // Start Tor in a background thread (blocks that thread until shutdown)
    bool Start(int socksPort = DEFAULT_SOCKS_PORT, int hsPort = 24112, bool enableHiddenService = true);

    // Request Tor to shut down and join the background thread (with timeout).
    // Safe to call multiple times.
    void Stop();

    // Check if Tor is running and bootstrapped
    bool IsRunning() const { return running.load(); }
    void SetRunning(bool value) { running.store(value); }

    // The in-process control socket to the embedded Tor, set up before
    // tor_run_main(). It is how the wallet asks Tor whether it has
    // bootstrapped and whether it has a circuit.
    void SetControlSocket(TorControlSocket sock) { controlSocket.store(sock); }
    TorControlSocket GetControlSocket() const { return controlSocket.load(); }

    // Get the SOCKS5 proxy address for outbound connections
    std::string GetSocksProxy() const;
    int GetSocksPort() const { return GetStatus().socksPort; }
    const std::string& GetDataDir() const { return torDataDir; }

    // Get our .onion address (available after bootstrap)
    std::string GetOnionAddress() const { return GetStatus().onionHostname; }
    std::string GetStartupError() const { return GetStatus().lastError; }
    void SetStartupError(const std::string& value);

    // Get the hidden service port
    int GetHiddenServicePort() const { return GetStatus().hiddenServicePort; }
    bool IsHiddenServiceEnabled() const { return GetStatus().hiddenServiceEnabled; }
};

// Global init/shutdown hooks (called from init.cpp)
bool StartEmbeddedTor();
void StopEmbeddedTor();

#endif // TRIANGLES_TOR_EMBEDDED_H
