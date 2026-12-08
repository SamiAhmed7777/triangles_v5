#define BOOST_TEST_MODULE Triangles Test Suite
#include <boost/test/unit_test.hpp>

#include "db.h"
#include "main.h"
#include "wallet.h"
#include "checkpoints.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>

CWallet* pwalletMain;
CClientUIInterface uiInterface;

// Globals normally defined in init.cpp (excluded from test build)
bool fConfChange;
bool fEnforceCanonical;
unsigned int nNodeLifespan;
unsigned int nDerivationMethodIndex;
bool fUseFastIndex;
enum Checkpoints::CPMode CheckpointsMode;

extern bool fPrintToConsole;
extern void noui_connect();

struct TestingSetup {
    std::filesystem::path pathTemp;
    TestingSetup() {
        fPrintToDebugger = true; // don't want to write to debug.log file
        noui_connect();
        // Isolate the chain DB in a fresh temp datadir so the unit tests
        // never open (and lock) the PRODUCTION chain DB at the default
        // datadir. Mirrors the standalone fixtures; lets ctest run safely
        // even when a live daemon holds the default datadir.
        //
        // Codex gate (2026-12-07): the previous revision hard-coded
        // temp_directory_path() and failed setup outright when /tmp was
        // read-only (review sandbox, locked-down CI), which made the suite
        // look broken rather than merely unrunnable. Fall back through
        // TMPDIR -> /tmp -> the current working directory, and only abort if
        // none of them accept a directory.
        std::error_code ec;
        std::vector<std::filesystem::path> candidates;
        if (const char* t = getenv("TMPDIR")) candidates.emplace_back(t);
        candidates.push_back(std::filesystem::temp_directory_path(ec));
        if (!ec) candidates.emplace_back("/tmp");
        candidates.push_back(std::filesystem::current_path(ec) / "test_datadir");
        for (const auto& base : candidates) {
            if (base.empty()) continue;
            std::error_code probe;
            std::filesystem::create_directories(base, probe);
            if (probe) continue;
            // Writability is proven by actually creating the child dir, which
            // is more portable than std::filesystem::is_writable (C++23 only).
            pathTemp = base / (std::string("triangles_test_") + std::to_string(::getpid()));
            std::filesystem::remove_all(pathTemp, probe);
            probe.clear();
            std::filesystem::create_directories(pathTemp, probe);
            if (!probe) break;
            pathTemp.clear();
        }
        if (pathTemp.empty())
            throw std::runtime_error("TestingSetup: no writable datadir (tried TMPDIR, /tmp, cwd)");
        mapArgs["-datadir"] = pathTemp.string();
        bitdb.MakeMock();
        LoadBlockIndex(true);
        bool fFirstRun;
        pwalletMain = new CWallet("wallet.dat");
        pwalletMain->LoadWallet(fFirstRun);
        RegisterWallet(pwalletMain);
    }
    ~TestingSetup()
    {
        delete pwalletMain;
        pwalletMain = NULL;
        bitdb.Flush(true);
        std::error_code ec;
        std::filesystem::remove_all(pathTemp, ec);
    }
};

BOOST_GLOBAL_FIXTURE(TestingSetup);

void Shutdown(void* parg)
{
  exit(0);
}

void StartShutdown()
{
  exit(0);
}

void MarkShutdownFailure() { /* no-op for tests */ }
