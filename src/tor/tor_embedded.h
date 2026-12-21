// Copyright (c) 2025-2026 Triangles developers
// Embedded Tor integration - runs Tor in-process as a library
// Distributed under the MIT/X11 software license

#ifndef TRIANGLES_TOR_EMBEDDED_H
#define TRIANGLES_TOR_EMBEDDED_H

#include <string>
#include <atomic>
#include <mutex>
#include <thread>

// Embedded Tor state
class CTorEmbedded
{
private:
    static CTorEmbedded* instance;
    std::atomic<bool> running;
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

    static CTorEmbedded* GetInstance();
    Status GetStatus() const;

    CTorEmbedded();
    ~CTorEmbedded();

    // Start Tor in a background thread (blocks that thread until shutdown)
    bool Start(int socksPort = 19099, int hsPort = 24112, bool enableHiddenService = true);

    // Request Tor to shut down and join the background thread (with timeout).
    // Safe to call multiple times.
    void Stop();

    // Check if Tor is running and bootstrapped
    bool IsRunning() const { return running.load(); }
    void SetRunning(bool value) { running.store(value); }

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
