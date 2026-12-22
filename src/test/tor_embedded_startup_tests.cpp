// Copyright (c) 2026 Cryptographic Triangles
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Regression tests for the classic wallet's embedded Tor.
//
// Symptom these lock down (SAMI-PC, 2026-12-21):
//   * the wallet sat at "Fetching seed list ... (via Tor)" with 0 outbound
//     peers forever;
//   * every SOCKS5 request through the wallet's proxy failed with
//     "Error reading proxy response";
//   * E:\Coins\TRI\tor_data had accumulated 48 `state.corrupt-*` files.
//
// Root causes, all three of which this file pins:
//   1. The embedded tor was started with `--AvoidDiskWrites 1`, which stops
//      tor persisting its circuits (tor's own src/core/or/circuitstats.c
//      gates circuitstats writes on `!get_options()->AvoidDiskWrites`).
//      The state file then stays a 209-byte stub with no circuits.
//   2. The startup repair treated a regular `state` FILE as corruption and
//      quarantined it on every launch. Modern tor (>= 0.4.9) writes a
//      regular FILE; only the legacy layout is a `state/` DIRECTORY. So
//      every launch threw away the healthy state - hence the 48 files.
//   3. The data directory path was left mixed-slash ("E:/Coins/TRI\tor_data"),
//      which tor resolves against the CWD rather than the data dir.
//
// These tests call the PRODUCTION helpers (NormaliseTorDataDir,
// RepairLegacyTorStateLayout, BuildEmbeddedTorArgv) rather than a copy, so
// they cannot drift from what the daemon actually runs.

#include <boost/test/unit_test.hpp>

#include "tor/tor_embedded.h"
#include "tor/tor_process.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path MakeTempDir(const std::string& name)
{
    fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

// The exact content a modern tor state file holds. It carries the circuit
// build times and guards that AvoidDiskWrites used to prevent tor from
// writing.
static const char* const kExpectedStateContent =
    "# Tor state file last generated on 2026-12-21 02:17:55 local time\n"
    "Dormant 0\n"
    "LastWritten 2026-12-21 10:17:55\n"
    "TorVersion Tor 0.4.9.6\n"
    "CircuitBuildTimeBin 0\n"
    "Guard 1\n"
    "Guard 2\n";

// Write a realistic modern tor state file - the content above, exactly.
void WriteModernTorState(const fs::path& dir)
{
    std::ofstream st(dir / "state");
    st << kExpectedStateContent;
}

int CountFilesWithPrefix(const fs::path& dir, const std::string& prefix)
{
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().filename().string().rfind(prefix, 0) == 0) n++;
    }
    return n;
}

} // namespace

BOOST_AUTO_TEST_SUITE(tor_embedded_startup_tests)

// A regular `state` FILE is what modern tor writes. It must SURVIVE the
// startup repair, otherwise the wallet discards its persisted state on every
// start and the proxy never works.
BOOST_AUTO_TEST_CASE(state_file_is_not_treated_as_corrupt)
{
    fs::path dir = MakeTempDir("tri_tor_state_file_test");
    WriteModernTorState(dir);

    const bool migrated = RepairLegacyTorStateLayout(dir);

    BOOST_CHECK(!migrated);
    BOOST_CHECK(fs::exists(dir / "state"));
    BOOST_CHECK(fs::is_regular_file(dir / "state"));

    // The content must be byte-identical - not truncated, not renamed.
    std::ifstream in(dir / "state");
    const std::string content((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    BOOST_CHECK_EQUAL(content, kExpectedStateContent);

    // And no quarantine files may have been created.
    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.corrupt-"), 0);
    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.legacy-dir-"), 0);

    fs::remove_all(dir);
}

// Repeated launches must not accumulate quarantines. This is the exact
// shape of the SAMI-PC failure: 48 state.corrupt-* files, one per launch.
BOOST_AUTO_TEST_CASE(repeated_launches_do_not_accumulate_quarantines)
{
    fs::path dir = MakeTempDir("tri_tor_repeat_launch_test");
    WriteModernTorState(dir);

    for (int i = 0; i < 20; i++) {
        RepairLegacyTorStateLayout(dir);
    }

    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.corrupt-"), 0);
    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.legacy-dir-"), 0);
    BOOST_CHECK(fs::is_regular_file(dir / "state"));

    fs::remove_all(dir);
}

// The LEGACY layout - a `state/` DIRECTORY - is genuinely wrong for modern
// tor and must still be migrated.
BOOST_AUTO_TEST_CASE(legacy_state_directory_is_migrated)
{
    fs::path dir = MakeTempDir("tri_tor_legacy_dir_test");
    fs::create_directories(dir / "state");
    {
        std::ofstream st(dir / "state" / "circuit_build_time.bin");
        st << "legacy";
    }

    const bool migrated = RepairLegacyTorStateLayout(dir);

    BOOST_CHECK(migrated);
    BOOST_CHECK(!fs::exists(dir / "state"));
    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.legacy-dir-"), 1);

    fs::remove_all(dir);
}

// The embedded Tor's readiness must not be decided by the SOCKS PORT
// alone.
//
// Tor opens its listeners long before it can carry traffic. On SAMI-PC
// the embedded Tor had its SOCKS port up in ONE second and then never
// bootstrapped: no consensus, no circuits, a 209-byte "Dormant 0" state
// stub, and every SOCKS5 request failed with "Error reading proxy
// response".
//
// So the readiness check falls back to the STATE FILE when there is no
// control socket: a bootstrapped Tor records its circuits there (a
// several-KB file), while a stalled one leaves a ~209 byte stub.
//
// This test drives the fallback: an empty state file means NOT ready,
// and a state file with circuit entries means ready.
BOOST_AUTO_TEST_CASE(readiness_falls_back_to_the_state_file_without_a_control_socket)
{
    fs::path dir = MakeTempDir("tri_tor_readiness_test");
    fs::create_directories(dir / "tor_data");

    const fs::path stateFile = dir / "tor_data" / "state";

    // No state file at all: not ready.
    BOOST_CHECK(!TorReadinessFromStateFile(stateFile));

    // The stalled stub: not ready.
    {
        std::ofstream st(stateFile);
        st << "# Tor state file last generated on 2026-12-21 local time\n"
              "\n"
              "Dormant 0\n"
              "LastWritten 2026-12-21 12:54:16\n"
              "TorVersion Tor 0.4.9.6\n";
    }
    BOOST_CHECK(!TorReadinessFromStateFile(stateFile));

    // A bootstrapped Tor records its circuits: ready.
    {
        std::ofstream st(stateFile);
        st << "# Tor state file last generated on 2026-12-21 local time\n"
              "\n"
              "CircuitBuildTimeBin 485 5\n"
              "CircuitBuildTimeBin 495 4\n"
              "CircuitBuildTimeBin 505 17\n";
    }
    BOOST_CHECK(TorReadinessFromStateFile(stateFile));

    // A LARGE file with NO circuit entries is not evidence - the
    // content is what counts, not the size.
    {
        std::ofstream st(stateFile);
        st << std::string(4096, 'x');
    }
    BOOST_CHECK(!TorReadinessFromStateFile(stateFile));

    fs::remove_all(dir);
}

// The control-reply parsing must match Tor's REAL reply format.
//
// This is the test that would have caught the bug that made the
// embedded Tor never become ready: the check looked for
// "250 circuit-status <n>", but that is the reply to a DIFFERENT
// query. Tor answers GETINFO status/circuit-established with
// "250-status/circuit-established=1" (or "=0"), and
// GETINFO status/bootstrap-phase with
// "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=100 ... TAG=done".
BOOST_AUTO_TEST_CASE(the_control_replies_are_parsed_in_tors_real_format)
{
    // The circuit-established reply.
    BOOST_CHECK(TorControlReportsCircuit("250-status/circuit-established=1"));
    BOOST_CHECK(!TorControlReportsCircuit("250-status/circuit-established=0"));

    // The bootstrap-phase reply.
    const std::string bootstrapped =
        "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=100 TAG=done";
    const std::string midBootstrap =
        "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=5 TAG=conn";
    BOOST_CHECK(TorControlReportsBootstrapped(bootstrapped));
    BOOST_CHECK(!TorControlReportsBootstrapped(midBootstrap));

    // An empty or unrecognised reply is not ready.
    BOOST_CHECK(!TorControlReportsCircuit(""));
    BOOST_CHECK(!TorControlReportsBootstrapped(""));
    BOOST_CHECK(!TorControlReportsCircuit("250 OK"));

    // The reply to a DIFFERENT query must not be mistaken for the right
    // one - that was the original bug.
    BOOST_CHECK(!TorControlReportsCircuit("250-status/circuit-status=1"));
}

// The data directory must be absolute, and must not contain a MIXED
// separator ("E:/Coins/TRI\tor_data").
//
// Note the platform detail: std::filesystem::path::string() renders with
// the NATIVE separator, so on Windows it is "E:\Coins\Tri\tor_data" and on
// Linux "/root/x/tor_data". What must never appear is BOTH kinds in one
// path - that mixed form is what tor warns about and resolves against the
// CWD. So the assertion is "not mixed", not "no backslash".
BOOST_AUTO_TEST_CASE(data_directory_path_is_absolute_and_not_mixed_separator)
{
    const fs::path normalised = NormaliseTorDataDir(fs::path("E:/Coins/TRI"));
    const std::string s = normalised.string();

    BOOST_CHECK(normalised.is_absolute());

    const bool hasForward = s.find('/') != std::string::npos;
    const bool hasBack = s.find('\\') != std::string::npos;
    BOOST_CHECK(!(hasForward && hasBack));  // never mixed

    BOOST_CHECK(s.find("tor_data") != std::string::npos);

    // The filename component must be exactly "tor_data" - a trailing
    // separator or a duplicated join would show up here.
    BOOST_CHECK_EQUAL(normalised.filename().string(), "tor_data");
}

// The production argv must NOT carry --AvoidDiskWrites. This is the
// integration-level assertion that the flag is gone from the code path the
// daemon actually runs (the earlier per-file check could not prove it).
BOOST_AUTO_TEST_CASE(production_argv_omits_avoid_disk_writes)
{
    const std::vector<std::string> argv =
        BuildEmbeddedTorArgv(19099, "/tmp/tor_data", true, 24112);

    bool found = false;
    for (const auto& a : argv) {
        if (a == "--AvoidDiskWrites") found = true;
    }
    BOOST_CHECK(!found);

    // The value form must be absent too.
    for (const auto& a : argv) {
        BOOST_CHECK(a != "AvoidDiskWrites");
    }

    // The rest of the argv must still be right.
    BOOST_CHECK_EQUAL(argv[0], "tor");
    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--SocksPort") != argv.end());
    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--DataDirectory") != argv.end());
    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--HiddenServiceDir") != argv.end());
}

// With the hidden service disabled the argv must not mention it either.
BOOST_AUTO_TEST_CASE(production_argv_without_hidden_service)
{
    const std::vector<std::string> argv =
        BuildEmbeddedTorArgv(19099, "/tmp/tor_data", false, 0);

    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--HiddenServiceDir") == argv.end());
    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--HiddenServicePort") == argv.end());
    BOOST_CHECK(std::find(argv.begin(), argv.end(), "--AvoidDiskWrites") == argv.end());
}

// The EXTERNAL tor path: validate the REAL generated torrc file, produced
// by the production writer. This is the integration-level assertion that
// the external path emits a normalised DataDirectory and does NOT set
// AvoidDiskWrites (which stops tor persisting its circuits).
BOOST_AUTO_TEST_CASE(external_path_generates_a_correct_torrc)
{
    fs::path walletDir = MakeTempDir("tri_tor_external_torrc_test");

    CTorProcess tor;
    BOOST_REQUIRE(tor.WriteTorrcForTest(walletDir.string(), 19099, 24112, true));

    const fs::path torrcPath = fs::path(tor.GetTorrcPathForTest());
    BOOST_REQUIRE(fs::exists(torrcPath));

    std::ifstream in(torrcPath);
    const std::string torrc((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());

    // The torrc must land in <wallet>/tor_data/torrc.
    BOOST_CHECK_EQUAL(torrcPath.filename().string(), "torrc");
    BOOST_CHECK_EQUAL(torrcPath.parent_path().filename().string(), "tor_data");

    // DataDirectory must be the normalised, absolute tor_data path.
    const size_t ddPos = torrc.find("DataDirectory ");
    BOOST_REQUIRE(ddPos != std::string::npos);
    const std::string dd = torrc.substr(ddPos + strlen("DataDirectory "),
                                         torrc.find('\n', ddPos) - ddPos - strlen("DataDirectory "));
    BOOST_CHECK(!dd.empty());
    // Never a MIXED separator - that is what tor warns about.
    BOOST_CHECK(!(dd.find('/') != std::string::npos && dd.find('\\') != std::string::npos));
    BOOST_CHECK(fs::path(dd).is_absolute());
    // And it must be the real tor_data directory, not a doubled path -
    // compared as PATH COMPONENTS.
    int ddTorDataComponents = 0;
    for (const auto& part : fs::path(dd)) {
        if (part == "tor_data") ddTorDataComponents++;
    }
    BOOST_CHECK_EQUAL(ddTorDataComponents, 1);

    // AvoidDiskWrites must NOT be in the generated torrc.
    BOOST_CHECK(torrc.find("AvoidDiskWrites") == std::string::npos);

    // The SOCKS port and the hidden service must still be configured.
    BOOST_CHECK(torrc.find("SocksPort 19099") != std::string::npos);
    BOOST_CHECK(torrc.find("HiddenServiceVersion 3") != std::string::npos);

    fs::remove_all(walletDir);
}

// With the hidden service disabled the torrc must not publish one.
BOOST_AUTO_TEST_CASE(external_torrc_without_hidden_service)
{
    fs::path walletDir = MakeTempDir("tri_tor_external_torrc_nohs_test");

    CTorProcess tor;
    BOOST_REQUIRE(tor.WriteTorrcForTest(walletDir.string(), 19099, 0, false));

    std::ifstream in(fs::path(tor.GetTorrcPathForTest()));
    const std::string torrc((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());

    BOOST_CHECK(torrc.find("HiddenServiceDir") == std::string::npos);
    BOOST_CHECK(torrc.find("AvoidDiskWrites") == std::string::npos);
    // ClientOnly IS the right optimisation for a pure proxy.
    BOOST_CHECK(torrc.find("ClientOnly 1") != std::string::npos);

    fs::remove_all(walletDir);
}

// A failed legacy-state migration must NOT lose the data. This forces the
// failure branch deterministically via the injected rename: the legacy
// directory is the only copy of that data, so a failed move must leave it
// in place and must not touch any pre-existing quarantine.
BOOST_AUTO_TEST_CASE(failed_migration_preserves_the_legacy_directory)
{
    fs::path dir = MakeTempDir("tri_tor_migration_failure_test");
    fs::create_directories(dir / "state");
    {
        std::ofstream st(dir / "state" / "circuit_build_time.bin");
        st << "the only copy";
    }

    // A pre-existing quarantine that must survive untouched.
    const fs::path preExisting = dir / "state.legacy-dir-20200101-000000";
    fs::create_directories(preExisting);
    {
        std::ofstream st(preExisting / "marker.txt");
        st << "an older quarantine";
    }

    // Inject a rename that FAILS.
    const bool migrated = RepairLegacyTorStateLayoutImpl(
        dir,
        [](fs::path, fs::path, std::error_code&) { return false; });

    BOOST_CHECK(!migrated);

    // The legacy directory must still be there, with its content.
    BOOST_CHECK(fs::is_directory(dir / "state"));
    BOOST_CHECK(fs::exists(dir / "state" / "circuit_build_time.bin"));
    {
        std::ifstream st(dir / "state" / "circuit_build_time.bin");
        std::string content((std::istreambuf_iterator<char>(st)),
                            std::istreambuf_iterator<char>());
        BOOST_CHECK_EQUAL(content, "the only copy");
    }

    // And the pre-existing quarantine must be untouched.
    BOOST_CHECK(fs::is_directory(preExisting));
    BOOST_CHECK(fs::exists(preExisting / "marker.txt"));

    fs::remove_all(dir);
}

// Repeated migrations in the same second must not clobber an earlier
// quarantine - each migration picks a fresh, unused name.
BOOST_AUTO_TEST_CASE(repeated_migrations_use_distinct_quarantine_names)
{
    fs::path dir = MakeTempDir("tri_tor_quarantine_collision_test");

    for (int i = 0; i < 3; i++) {
        fs::create_directories(dir / "state");
        {
            std::ofstream st(dir / "state" / "circuit_build_time.bin");
            st << "legacy " << i;
        }
        RepairLegacyTorStateLayout(dir);
    }

    // Three migrations, three distinct quarantines - none overwritten.
    BOOST_CHECK_EQUAL(CountFilesWithPrefix(dir, "state.legacy-dir-"), 3);
    BOOST_CHECK(!fs::exists(dir / "state"));

    fs::remove_all(dir);
}

// The fallback (external tor) path must derive the SAME tor data dir as
// the embedded path - <wallet>/tor_data - and never <wallet>/tor_data/
// tor_data.
//
// This exercises the PRODUCTION seam: CTorProcess::DeriveTorDataDirForTest
// is the exact call CTorProcess::Start() makes, and WriteTorrcForTest runs
// the real writer on top of it. So if StartTorProcess's contract ever
// changed to take an already-derived tor dir, this test would fail.
BOOST_AUTO_TEST_CASE(fallback_and_embedded_agree_on_the_tor_data_dir)
{
    const fs::path walletDir = fs::absolute(fs::path("E:/Coins/TRI")).lexically_normal();

    // The embedded path's tor dir (NormaliseTorDataDir on the wallet root):
    const fs::path embeddedTorDir = NormaliseTorDataDir(walletDir);

    // The external path's tor dir, through the PRODUCTION seam:
    CTorProcess seamProbe;
    const fs::path externalTorDir =
        fs::path(seamProbe.DeriveTorDataDirForTest(walletDir.string()));

    BOOST_CHECK_EQUAL(embeddedTorDir.string(), externalTorDir.string());
    BOOST_CHECK_EQUAL(externalTorDir.filename().string(), "tor_data");

    // Exactly ONE "tor_data" component - compared as PATH COMPONENTS, not
    // as substrings (a substring check would also fire on a legitimate
    // wallet dir that happens to be named "tor_data_something").
    const fs::path extPath = externalTorDir;
    int torDataComponents = 0;
    for (const auto& part : extPath) {
        if (part == "tor_data") torDataComponents++;
    }
    BOOST_CHECK_EQUAL(torDataComponents, 1);

    // And the real writer must land the torrc in that SAME directory.
    fs::path walletDirReal = MakeTempDir("tri_tor_fallback_contract_test");
    CTorProcess tor;
    BOOST_REQUIRE(tor.WriteTorrcForTest(walletDirReal.string(), 19099, 24112, true));

    // The instance's tor data dir must equal the derived one.
    BOOST_CHECK_EQUAL(tor.GetTorDataDirForTest(),
                      tor.DeriveTorDataDirForTest(walletDirReal.string()));

    // And the torrc must be inside it, with exactly one tor_data component.
    const fs::path torrcPath = fs::path(tor.GetTorrcPathForTest());
    BOOST_CHECK_EQUAL(torrcPath.parent_path().string(),
                      tor.DeriveTorDataDirForTest(walletDirReal.string()));
    int torrcTorDataComponents = 0;
    for (const auto& part : torrcPath) {
        if (part == "tor_data") torrcTorDataComponents++;
    }
    BOOST_CHECK_EQUAL(torrcTorDataComponents, 1);

    fs::remove_all(walletDirReal);
}

// The external path must create the hidden service directory and the tor
// data dir with owner-only permissions (0700). Tor REJECTS a hidden
// service dir that is group/world readable ("Permissions on directory ...
// are too permissive") and aborts with code -1.
BOOST_AUTO_TEST_CASE(external_path_creates_owner_only_directories)
{
    fs::path walletDir = MakeTempDir("tri_tor_external_perms_test");

    CTorProcess tor;
    BOOST_REQUIRE(tor.WriteTorrcForTest(walletDir.string(), 19099, 24112, true));

    const fs::path torData = walletDir / "tor_data";
    const fs::path hsDir = torData / "hidden_service";
    BOOST_REQUIRE(fs::exists(hsDir));

#ifdef WIN32
    // On Windows the permission bits are not POSIX; the check is that the
    // directories exist and the torrc points at them.
    BOOST_CHECK(fs::is_directory(hsDir));
#else
    const fs::perms hsPerms = fs::status(hsDir).permissions();
    BOOST_CHECK((hsPerms & fs::perms::group_all) == fs::perms::none);
    BOOST_CHECK((hsPerms & fs::perms::others_all) == fs::perms::none);

    const fs::perms dataPerms = fs::status(torData).permissions();
    BOOST_CHECK((dataPerms & fs::perms::group_all) == fs::perms::none);
    BOOST_CHECK((dataPerms & fs::perms::others_all) == fs::perms::none);
#endif

    fs::remove_all(walletDir);
}

// A torrc failure must leave a SPECIFIC, actionable error in lastError -
// not a vague "failed to write configuration". The caller surfaces
// GetStartupError() to the operator.
//
// The failure is forced deterministically: the torrc path is turned into a
// DIRECTORY, so opening it as a file for writing fails.
BOOST_AUTO_TEST_CASE(torrc_failure_reports_a_specific_error)
{
    fs::path walletDir = MakeTempDir("tri_tor_error_propagation_test");

    // First, a successful write to learn where the torrc lands.
    CTorProcess probe;
    BOOST_REQUIRE(probe.WriteTorrcForTest(walletDir.string(), 19099, 24112, true));
    const fs::path torrcPath = fs::path(probe.GetTorrcPathForTest());
    BOOST_REQUIRE(fs::exists(torrcPath));

    // Make the torrc path genuinely unwritable. Running as root defeats
    // POSIX permission bits, so instead the tor_data directory is replaced
    // by a FILE of the same name: creating a directory where a file sits
    // fails for every user, including root.
    const fs::path torDataDir = torrcPath.parent_path();
    fs::remove_all(torDataDir);
    {
        std::ofstream blocker(torDataDir);
        blocker << "this is a file, not a directory";
    }

    CTorProcess tor;
    const bool wrote = tor.WriteTorrcForTest(walletDir.string(), 19099, 24112, true);

    // The write must fail...
    BOOST_CHECK(!wrote);
    // ...and the error must NAME the cause, not be empty and not be a
    // vague "failed to write configuration".
    const std::string err = tor.GetStartupError();
    BOOST_CHECK(!err.empty());
    BOOST_CHECK(err.find("Tor data directory") != std::string::npos);

    fs::remove_all(torDataDir);
    fs::remove_all(walletDir);
}

// An EXISTING regular quarantine file must never be truncated or deleted.
// The reservation must be an atomic exclusive create that FAILS when the
// path exists - a truncating ofstream would silently destroy the
// incumbent's bytes before the rename even happens.
BOOST_AUTO_TEST_CASE(existing_quarantine_file_is_never_truncated)
{
    fs::path dir = MakeTempDir("tri_tor_existing_quarantine_test");

    // A pre-existing quarantine with KNOWN content.
    const fs::path preExisting = dir / "state.legacy-dir-20200101-000000";
    {
        std::ofstream st(preExisting);
        st << "PRECIOUS QUARANTINE CONTENT";
    }
    const std::string before = [&] {
        std::ifstream in(preExisting);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    }();
    BOOST_CHECK_EQUAL(before, "PRECIOUS QUARANTINE CONTENT");

    // Now migrate a legacy state directory. The reservation must skip the
    // occupied name and pick another one.
    fs::create_directories(dir / "state");
    {
        std::ofstream st(dir / "state" / "circuit_build_time.bin");
        st << "legacy";
    }

    const bool migrated = RepairLegacyTorStateLayout(dir);
    BOOST_CHECK(migrated);

    // The pre-existing quarantine must be byte-identical - not truncated,
    // not deleted.
    BOOST_CHECK(fs::exists(preExisting));
    const std::string after = [&] {
        std::ifstream in(preExisting);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    }();
    BOOST_CHECK_EQUAL(after, "PRECIOUS QUARANTINE CONTENT");

    // And the legacy directory must have gone to a DIFFERENT name.
    BOOST_CHECK(!fs::exists(dir / "state"));
    int quarantineCount = CountFilesWithPrefix(dir, "state.legacy-dir-");
    BOOST_CHECK_EQUAL(quarantineCount, 2);  // the pre-existing one plus the new one

    fs::remove_all(dir);
}

BOOST_AUTO_TEST_SUITE_END()
