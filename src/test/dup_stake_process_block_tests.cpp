// Copyright (c) 2026 Triangles developers
// Distributed under the MIT/X11 software license
//
// INTEGRATION COVERAGE for the duplicate-stake flood guard call sites.
//
// dup_stake_guard_tests.cpp pins the pure predicate. These cases drive the
// real ProcessBlock() entry point with a real CNode (peer source) and with a
// null source (local import / self-generated), and they reach BOTH call sites:
//
//   call site 1  main.cpp:~3697  guard on setStakeSeen, before CheckBlock
//   call site 2  main.cpp:~3790  guard on setStakeSeenOrphan, inside the
//                                orphan shunt (only reachable for a block
//                                whose parent is unknown AND which passes
//                                CheckBlock, including its block signature)
//
// The synthetic block is proof-of-stake, is signed with a throwaway key, and
// its parent is unknown, so it can never extend the chain: it either is
// rejected by a guard or lands in the orphan pool. Which of the two happens is
// the observable, and it is asserted on container state and on ProcessBlock's
// return value rather than on log text alone.
//
// The anti-spam difficulty check is disabled for the duration of each case:
// it is an unrelated flood control and would otherwise depend on whatever
// chain state earlier suites left behind.

#include <boost/test/unit_test.hpp>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>

#include "key.h"
#include "main.h"
#include "net.h"
#include "util.h"

// main.cpp-internal orphan index and orphan stake set, declared the same way
// DoS_tests.cpp declares its main.cpp internals.
extern std::multimap<uint256, CBlock*> mapOrphanBlocksByPrev;
extern std::set<std::pair<COutPoint, unsigned int> > setStakeSeenOrphan;

namespace {

// Redirect stdout for the duration of the object. util.h redirects printf to
// OutputDebugStringF, which only reaches stdout while fPrintToConsole is set,
// so it is forced on while the capture is active.
//
// Every resource is restored by the destructor, including when the captured
// call throws: no descriptor and no global flag leaks on any path.
class StdoutCapture
{
public:
    StdoutCapture()
    {
        std::fflush(stdout);
        savedFd_ = dup(fileno(stdout));

        const char* tmpdir = std::getenv("TMPDIR");
        const std::string tmpl = std::string(tmpdir && *tmpdir ? tmpdir : "/tmp") +
                                 "/tri-dupstake-stdout-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        fd_ = mkstemp(buf.data());

        if (savedFd_ < 0 || fd_ < 0)
        {
            releaseDescriptors();
            throw std::runtime_error("StdoutCapture: could not redirect stdout");
        }
        unlink(buf.data());

        if (dup2(fd_, fileno(stdout)) < 0)
        {
            releaseDescriptors();
            throw std::runtime_error("StdoutCapture: dup2 failed");
        }

        savedPrintToConsole_ = fPrintToConsole;
        fPrintToConsole = true;
        active_ = true;
    }

    ~StdoutCapture() { restore(); }

    StdoutCapture(const StdoutCapture&) = delete;
    StdoutCapture& operator=(const StdoutCapture&) = delete;

    void restore()
    {
        if (!active_)
            return;
        std::fflush(stdout);
        if (savedFd_ >= 0 && dup2(savedFd_, fileno(stdout)) >= 0)
        {
            close(savedFd_);
            savedFd_ = -1;
        }
        fPrintToConsole = savedPrintToConsole_;
        active_ = false;
    }

    // Everything written since the capture started. The write offset is at
    // EOF after the redirect, so rewind before reading.
    std::string read()
    {
        std::fflush(stdout);
        if (fd_ < 0 || lseek(fd_, 0, SEEK_SET) < 0)
            return std::string();
        std::string out;
        char buf[4096];
        ssize_t n;
        while ((n = ::read(fd_, buf, sizeof(buf))) > 0)
            out.append(buf, static_cast<size_t>(n));
        return out;
    }

private:
    void releaseDescriptors()
    {
        if (fd_ >= 0)
        {
            close(fd_);
            fd_ = -1;
        }
        if (savedFd_ >= 0)
        {
            close(savedFd_);
            savedFd_ = -1;
        }
    }

    int savedFd_ = -1;
    int fd_ = -1;
    bool savedPrintToConsole_ = false;
    bool active_ = false;
};

// The anti-spam difficulty gate is unrelated to the guard under test and
// depends on chain state other suites may have left behind. Turn it off for
// the duration of a case and put the previous value back afterwards.
class AntiSpamOffGuard
{
public:
    AntiSpamOffGuard()
    {
        const auto it = mapArgs.find("-noantispam");
        had_ = it != mapArgs.end();
        if (had_)
            old_ = it->second;
        mapArgs["-noantispam"] = "1";
    }

    ~AntiSpamOffGuard()
    {
        if (had_)
            mapArgs["-noantispam"] = old_;
        else
            mapArgs.erase("-noantispam");
    }

private:
    bool had_ = false;
    std::string old_;
};

CService TestService(uint32_t ipv4)
{
    struct in_addr s;
    s.s_addr = ipv4;
    return CService(CNetAddr(s), GetDefaultPort());
}

// A signed proof-of-stake block whose parent is unknown to the node.
//
// It satisfies every context-free rule CBlock::CheckBlock applies, so it can
// reach the orphan shunt and therefore the SECOND guard call site:
//   - coinbase has exactly one empty output and a 2-byte scriptSig;
//   - coinbase.nTime is not earlier than the block time;
//   - coinstake.nTime equals the block time (CheckCoinStakeTimestamp);
//   - coinstake.vout[1] is a P2PK output and vchBlockSig signs the header
//     hash with the matching key, so CheckBlockSignature() passes;
//   - hashMerkleRoot is rebuilt after the transactions are final.
CBlock MakeSignedPoSBlockWithUnknownParent()
{
    const unsigned int T = 1498885468;

    CKey key;
    key.MakeNewKey(true);
    const valtype vpub = key.GetPubKey().Raw();
    const CScript p2pk = CScript() << vpub << OP_CHECKSIG;

    CTransaction coinbase;
    coinbase.nVersion = 1;
    coinbase.nTime = T;
    coinbase.vin.resize(1);
    coinbase.vin[0].prevout.SetNull();
    coinbase.vin[0].scriptSig = CScript() << OP_1 << OP_1;
    coinbase.vout.resize(1);
    coinbase.vout[0].nValue = 0;
    coinbase.vout[0].scriptPubKey = CScript();

    CTransaction coinstake;
    coinstake.nVersion = 1;
    coinstake.nTime = T;
    coinstake.vin.resize(1);
    coinstake.vin[0].prevout = COutPoint(GetRandHash(), 1); // non-null => coinstake
    coinstake.vin[0].scriptSig = CScript();
    coinstake.vout.resize(2);
    coinstake.vout[0].nValue = 0;                  // empty first output marks the coinstake
    coinstake.vout[0].scriptPubKey = CScript();
    coinstake.vout[1].nValue = 1;
    coinstake.vout[1].scriptPubKey = p2pk;

    CBlock block;
    block.nVersion = 7;
    block.nTime = T;
    block.nBits = 0x1e0fffff;
    block.nNonce = 42;
    block.vtx.push_back(coinbase);
    block.vtx.push_back(coinstake);
    block.hashPrevBlock = GetRandHash();           // not in mapBlockIndex
    block.hashMerkleRoot = block.BuildMerkleTree();

    std::vector<unsigned char> sig;
    if (!key.Sign(block.GetHash(), sig))
        throw std::runtime_error("MakeSignedPoSBlockWithUnknownParent: signing failed");
    block.vchBlockSig = sig;
    return block;
}

// Remove a block this suite parked in the orphan pool. The by-prev index holds
// raw pointers into the owning map, so it is cleared BEFORE the owner frees
// the block. dequeOrphanOrder is static inside main.cpp and is pruned lazily
// by LimitOrphanBlocks, so a stale hash left there is harmless.
void DropOrphan(const CBlock& block)
{
    const uint256 hash = block.GetHash();
    mapOrphanBlocksByPrev.erase(block.hashPrevBlock);
    mapOrphanBlocks.erase(hash);
    setStakeSeenOrphan.erase(block.GetProofOfStake());
}

} // namespace

BOOST_AUTO_TEST_SUITE(dup_stake_process_block_tests)

// Call site 1 (main.cpp:~3697): a peer-sourced block whose stake proof is
// already in setStakeSeen is rejected before any consensus check runs.
BOOST_AUTO_TEST_CASE(peer_source_is_rejected_by_the_first_guard)
{
    AntiSpamOffGuard antiSpam;
    CBlock block = MakeSignedPoSBlockWithUnknownParent();
    BOOST_REQUIRE(block.IsProofOfStake());
    const std::pair<COutPoint, unsigned int> proof = block.GetProofOfStake();
    BOOST_REQUIRE(!proof.first.IsNull());

    setStakeSeen.insert(proof);

    CNode peer(INVALID_SOCKET, CAddress(TestService(0xa0b0c001)), "", true);

    StdoutCapture capture;
    const bool accepted = ProcessBlock(&peer, &block);
    const std::string out = capture.read();
    capture.restore();

    BOOST_CHECK(!accepted);
    BOOST_CHECK_MESSAGE(out.find("duplicate proof-of-stake") != std::string::npos,
                        "captured stdout was: [" << out.substr(0, 600) << "]");
    BOOST_CHECK_EQUAL(mapOrphanBlocks.count(block.GetHash()), 0u);

    setStakeSeen.erase(proof);
}

// Call site 1: the same block from a LOCAL source is not rejected, and it
// therefore reaches the consensus checks and the orphan pool behind them.
BOOST_AUTO_TEST_CASE(local_source_is_not_rejected_by_the_first_guard)
{
    AntiSpamOffGuard antiSpam;
    CBlock block = MakeSignedPoSBlockWithUnknownParent();
    BOOST_REQUIRE(block.IsProofOfStake());
    const std::pair<COutPoint, unsigned int> proof = block.GetProofOfStake();
    BOOST_REQUIRE(!proof.first.IsNull());

    setStakeSeen.insert(proof);

    StdoutCapture capture;
    const bool accepted = ProcessBlock(nullptr, &block);
    const std::string out = capture.read();
    capture.restore();

    BOOST_CHECK_MESSAGE(out.find("duplicate proof-of-stake") == std::string::npos,
                        "captured stdout was: [" << out.substr(0, 600) << "]");
    BOOST_CHECK(accepted);
    // Reached the orphan shunt: the guard let it through and the pool took it.
    BOOST_CHECK_EQUAL(mapOrphanBlocks.count(block.GetHash()), 1u);
    BOOST_CHECK_EQUAL(setStakeSeenOrphan.count(proof), 1u);

    setStakeSeen.erase(proof);
    DropOrphan(block);
}

// Call site 2 (main.cpp:~3790): a peer-sourced orphan whose stake proof is
// already in setStakeSeenOrphan is rejected inside the orphan shunt.
BOOST_AUTO_TEST_CASE(peer_source_is_rejected_by_the_orphan_guard)
{
    AntiSpamOffGuard antiSpam;
    CBlock block = MakeSignedPoSBlockWithUnknownParent();
    BOOST_REQUIRE(block.IsProofOfStake());
    const std::pair<COutPoint, unsigned int> proof = block.GetProofOfStake();
    BOOST_REQUIRE(!proof.first.IsNull());

    // Only the orphan set is seeded, so call site 1 cannot fire and the block
    // reaches call site 2.
    setStakeSeenOrphan.insert(proof);

    CNode peer(INVALID_SOCKET, CAddress(TestService(0xa0b0c001)), "", true);

    StdoutCapture capture;
    const bool accepted = ProcessBlock(&peer, &block);
    const std::string out = capture.read();
    capture.restore();

    BOOST_CHECK(!accepted);
    BOOST_CHECK_MESSAGE(out.find("duplicate proof-of-stake") != std::string::npos,
                        "captured stdout was: [" << out.substr(0, 600) << "]");
    BOOST_CHECK_MESSAGE(out.find("for orphan block") != std::string::npos,
                        "expected the orphan-shunt rejection, captured stdout was: ["
                            << out.substr(0, 600) << "]");
    BOOST_CHECK_EQUAL(mapOrphanBlocks.count(block.GetHash()), 0u);

    setStakeSeenOrphan.erase(proof);
}

// Call site 2: the same orphan from a LOCAL source is not rejected and is
// parked in the orphan pool.
BOOST_AUTO_TEST_CASE(local_source_is_not_rejected_by_the_orphan_guard)
{
    AntiSpamOffGuard antiSpam;
    CBlock block = MakeSignedPoSBlockWithUnknownParent();
    BOOST_REQUIRE(block.IsProofOfStake());
    const std::pair<COutPoint, unsigned int> proof = block.GetProofOfStake();
    BOOST_REQUIRE(!proof.first.IsNull());

    setStakeSeenOrphan.insert(proof);

    StdoutCapture capture;
    const bool accepted = ProcessBlock(nullptr, &block);
    const std::string out = capture.read();
    capture.restore();

    BOOST_CHECK_MESSAGE(out.find("duplicate proof-of-stake") == std::string::npos,
                        "captured stdout was: [" << out.substr(0, 600) << "]");
    BOOST_CHECK(accepted);
    BOOST_CHECK_EQUAL(mapOrphanBlocks.count(block.GetHash()), 1u);

    setStakeSeenOrphan.erase(proof);
    DropOrphan(block);
}

BOOST_AUTO_TEST_SUITE_END()
