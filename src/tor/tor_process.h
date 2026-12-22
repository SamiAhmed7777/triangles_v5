// Copyright (c) 2024-2025 Triangles developers
// Tor Process Manager - launches and manages an external Tor binary
// Distributed under the MIT/X11 software license

#ifndef TRIANGLES_TOR_PROCESS_H
#define TRIANGLES_TOR_PROCESS_H

#include <string>

#ifdef WIN32
#include <windows.h>
#else
// pid_t is used in the class below. Include the header that declares it
// HERE, so this header is self-contained and does not depend on the
// .cpp including <sys/types.h> first.
#include <sys/types.h>
#endif

// Manages starting/stopping an external Tor process
// Provides SOCKS5 proxy for .onion connectivity and v3 hidden service
class CTorProcess
{
private:
    std::string torBinaryPath;
    std::string torDataDir;
    std::string torrcPath;
    std::string lastError;
    int socksPort;
    int hiddenServicePort;
    bool hiddenServiceEnabled;
    bool running;

#ifdef WIN32
    HANDLE hProcess;
    HANDLE hJob;       // Job Object: kills Tor if wallet crashes/exits
    DWORD processId;

    // Find and kill an orphaned Tor process from a previous wallet session
    bool KillOrphanedTor();
#else
    pid_t processId;
#endif

    // Find the Tor binary in standard locations
    std::string FindTorBinary();

    // Generate torrc configuration file
    bool WriteTorrc();

    // Check if SOCKS port is already in use (another Tor running)
    bool IsPortInUse(int port);

public:
    CTorProcess();
    ~CTorProcess();

    // Start the Tor process
    // Returns true if Tor was started or is already running
    bool Start(const std::string& dataDir, int socksPort = 19099, int hsPort = 24112, bool enableHiddenService = true);

    // Stop the Tor process
    void Stop();

    // Check if Tor is running
    bool IsRunning();

    // Get the SOCKS proxy address
    std::string GetSocksProxy() const;

    // Get the Tor binary path (for diagnostics)
    std::string GetBinaryPath() const { return torBinaryPath; }
    std::string GetStartupError() const { return lastError; }

    // Exposed for the unit tests: generate the torrc WITHOUT starting a
    // tor process, so the test can assert the REAL file content (the
    // DataDirectory path, and that --AvoidDiskWrites / AvoidDiskWrites is
    // absent). dataDir is the WALLET data dir; the torrc lands in its
    // "tor_data" subdirectory.
    bool WriteTorrcForTest(const std::string& walletDataDir, int socksPort,
                           int hsPort, bool enableHiddenService);
    std::string GetTorrcPathForTest() const { return torrcPath; }

    // Exposed for the unit tests: the tor data dir this instance derives
    // from the wallet data dir it was given. This is the seam that proves
    // the external path derives EXACTLY ONE "tor_data" component from the
    // wallet root - i.e. that StartTorProcess/Start really do receive the
    // wallet dir and not an already-derived tor dir.
    std::string GetTorDataDirForTest() const { return torDataDir; }
    // Derives the tor data dir from the wallet data dir, the same way
    // Start() does, and records the reason in lastError if the path
    // cannot be resolved to an absolute path.
    std::string DeriveTorDataDirForTest(const std::string& walletDataDir);

    // Singleton access
    static CTorProcess* GetInstance();
};

// Global convenience functions
//
// CONTRACT: `dataDir` is the WALLET data dir. The tor data dir is derived
// from it as <dataDir>/tor_data (normalised). Do NOT pass an
// already-derived tor dir - that would produce <dataDir>/tor_data/tor_data
// and split the tor state away from the one the embedded path uses.
bool StartTorProcess(const std::string& dataDir, int socksPort = 19099, int hsPort = 24112, bool enableHiddenService = true);
void StopTorProcess();

#endif // TRIANGLES_TOR_PROCESS_H
