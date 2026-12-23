// Regression tests for the IBD orphan/in-flight deadlock.
//
// Symptom: nBestHeight frozen while the header planner walks to tip.
// Root cause: a block that arrives with a missing parent is parked in the
// orphan pool, but its sync-manager header kept fRequested=true forever, so
// g_nInFlight pinned at the window cap and QueueBlocksParallel broke out
// before it could request the missing parent.
//
// These tests drive the REAL production path: a peer is placed in vNodes so
// QueueBlocksParallel actually issues requests and increments g_nInFlight.

#include <boost/test/unit_test.hpp>

#include "main.h"
#include "net.h"
#include "syncmanager.h"
#include "uint256.h"
#include "util.h"

#include <vector>

namespace
{
CAddress LoopbackAddr(uint32_t i)
{
    struct in_addr s;
    s.s_addr = i;
    return CAddress(CService(CNetAddr(s), GetDefaultPort()));
}

// Header-only block on the PoS path (nNonce=0) so AddHeaderNode skips PoW.
CBlock MakeTestHeader(const uint256& hashPrev, uint32_t nTime, unsigned int nBits)
{
    CBlock header;
    header.nVersion = CBlock::CURRENT_VERSION;
    header.hashPrevBlock = hashPrev;
    header.hashMerkleRoot = 0;
    header.nTime = nTime;
    header.nBits = nBits;
    header.nNonce = 0;
    header.vtx.clear();
    return header;
}

// Anchor the planner on a synthetic block index so ProcessHeaders accepts the
// first test header as a continuation of a known chain.
struct Anchor {
    CBlockIndex index;
    uint256 hash;

    explicit Anchor(int nHeightIn)
    {
        hash = uint256(0xA11CE);
        index.nHeight = nHeightIn;
        index.nChainTrust = uint256(1);
        index.pprev = nullptr;
        index.pnext = nullptr;
        index.phashBlock = &hash;
        mapBlockIndex[hash] = &index;
    }

    ~Anchor() { mapBlockIndex.erase(hash); }
};

// A peer that is eligible for sync: full node, version negotiated, connected.
// Without this in vNodes, QueueBlocksParallel returns early and nothing is
// ever requested — which is what made the first draft of these tests vacuous.
struct SyncPeer {
    CNode* pnode;

    explicit SyncPeer(uint32_t ipSuffix)
    {
        pnode = new CNode(INVALID_SOCKET, LoopbackAddr(ipSuffix), "", true);
        pnode->nVersion = PROTOCOL_VERSION;
        pnode->fClient = false;
        pnode->fDisconnect = false;
        pnode->nConnectFailures = 0;
        pnode->nDisconnectCount = 0;
        pnode->nBlocksDelivered = 0;
        vNodes.push_back(pnode);
    }

    ~SyncPeer()
    {
        for (size_t i = 0; i < vNodes.size(); ++i) {
            if (vNodes[i] == pnode) {
                vNodes.erase(vNodes.begin() + i);
                break;
            }
        }
        delete pnode;
    }
};
} // namespace

BOOST_AUTO_TEST_SUITE(sync_orphan_inflight_tests)

// One sequential test: hashBestHeader, mapHeaders and g_nInFlight are process
// globals with no reset hook, so separate cases leak into each other (an
// earlier case pins hashBestHeader and later cases find an empty path). Each
// behaviour is checked as a step against a live baseline instead.
BOOST_AUTO_TEST_CASE(orphan_inflight_deadlock_regression)
{
    // Each case starts from a clean planner: hashBestHeader, mapHeaders and
    // g_nInFlight are process globals with no production reset path.
    g_syncManager.ResetForTesting();

    Anchor anchor(1000);
    SyncPeer peer(0x0100007f);
    const unsigned int nBits = 0x1d00ffff;

    std::vector<CBlock> vHeaders;
    uint256 hashPrev = anchor.hash;
    for (int i = 0; i < 16; ++i) {
        CBlock h = MakeTestHeader(hashPrev, 1000000 + i, nBits);
        hashPrev = h.GetHash();
        vHeaders.push_back(h);
    }

    CNode dummy(INVALID_SOCKET, LoopbackAddr(0x0200007f), "", true);
    g_syncManager.ProcessHeaders(&dummy, vHeaders);

    // Precondition: the planner must genuinely be requesting these blocks.
    // Without this, every check below would pass vacuously. ProcessHeaders
    // already calls QueueBlocksParallel internally, so the blocks are in flight
    // by the time we get here — CountInFlight is the honest signal, not a
    // second QueueBlocksParallel call (which returns 0 for already-requested
    // headers that have not yet timed out).
    const unsigned int nInFlightBefore = g_syncManager.CountInFlight();
    BOOST_REQUIRE_MESSAGE(nInFlightBefore > 0,
        "precondition: requests must be in flight (in-flight=" << nInFlightBefore << ")");

    // --- Step 1: orphaning a requested block must release its window slot.
    // This is the deadlock: the header kept fRequested=true forever, g_nInFlight
    // pinned at the cap, and the missing parent was never requested.
    const uint256 hashTarget = vHeaders[3].GetHash();
    g_syncManager.BlockOrphaned(hashTarget);

    const unsigned int nAfterOrphan = g_syncManager.CountInFlight();
    BOOST_CHECK_MESSAGE(nAfterOrphan < nInFlightBefore,
        "orphaning a requested block must release its in-flight slot (before="
        << nInFlightBefore << " after=" << nAfterOrphan << ")");

    // Re-orphaning must be idempotent — a double decrement underflows the counter.
    g_syncManager.BlockOrphaned(hashTarget);
    BOOST_CHECK_EQUAL(g_syncManager.CountInFlight(), nAfterOrphan);

    // --- Step 2: the planner must not spend window slots re-requesting blocks
    // we already hold in the orphan pool. Re-requesting a held block is pure
    // waste: we have the bytes, and only its missing ancestor can connect it.
    // The ancestor sits EARLIER in the download path (vPath is ordered
    // oldest-first by GetDownloadPath), so skipping the held block leaves the
    // ancestor free to take a window slot.
    for (size_t i = 0; i < vHeaders.size(); ++i)
        g_syncManager.BlockOrphaned(vHeaders[i].GetHash());

    const unsigned int nHeldQueued = g_syncManager.QueueBlocksParallel();
    BOOST_CHECK_MESSAGE(nHeldQueued == 0,
        "held orphans must be skipped by the planner (queued=" << nHeldQueued << ")");

    // --- Step 3: an evicted orphan is no longer held, so it must be
    // requestable again. Without this the header stays permanently skipped and
    // leaves a hole in the download path.
    g_syncManager.BlockOrphanEvicted(hashTarget);

    const unsigned int nAfterEvict = g_syncManager.QueueBlocksParallel();
    BOOST_CHECK_MESSAGE(nAfterEvict > 0,
        "an evicted orphan must be re-requestable (queued=" << nAfterEvict << ")");

    // --- Step 4: the window must never exceed its cap after all of this.
    BOOST_CHECK_LE(g_syncManager.CountInFlight(), CSyncManager::HEADER_DOWNLOAD_WINDOW);
}

// Every connected peer can be banned by the reliability filter, which empties
// vEligiblePeers. QueueBlocksParallel must return cleanly there rather than
// walking the download path to request nothing.
BOOST_AUTO_TEST_CASE(all_peers_banned_is_safe)
{
    g_syncManager.ResetForTesting();

    Anchor anchor(5000);
    const unsigned int nBits = 0x1d00ffff;

    std::vector<CBlock> vHeaders;
    uint256 hashPrev = anchor.hash;
    for (int i = 0; i < 8; ++i) {
        CBlock h = MakeTestHeader(hashPrev, 5000000 + i, nBits);
        hashPrev = h.GetHash();
        vHeaders.push_back(h);
    }

    // A peer whose reliability score computes to 0: enough connect failures
    // and disconnects to drive the base 100 below zero, floored at 0.
    SyncPeer peer(0x0700007f);
    peer.pnode->nConnectFailures = 10;
    peer.pnode->nDisconnectCount = 10;

    CNode dummy(INVALID_SOCKET, LoopbackAddr(0x0800007f), "", true);
    g_syncManager.ProcessHeaders(&dummy, vHeaders);

    // Must not crash, must not divide by zero, must request nothing.
    const unsigned int nQueued = g_syncManager.QueueBlocksParallel();
    BOOST_CHECK_EQUAL(nQueued, 0u);
}

// A full request window with no replies cannot suppress retries forever.
// Test the production scheduler, not a separate reimplementation.
BOOST_AUTO_TEST_CASE(full_window_expired_requests_are_reissued)
{
    g_syncManager.ResetForTesting();
    struct MockTimeGuard {
        ~MockTimeGuard() { SetMockTime(0); g_syncManager.ResetForTesting(); }
    } guard;
    SetMockTime(10000000);
    Anchor anchor(500);
    SyncPeer peer(0x0A00007f);
    std::vector<CBlock> headers;
    uint256 prev = anchor.hash;
    for (int i = 0; i < 16; ++i) {
        CBlock h = MakeTestHeader(prev, 1000000 + i, 0x1d00ffff);
        prev = h.GetHash();
        headers.push_back(h);
    }
    CNode dummy(INVALID_SOCKET, LoopbackAddr(0x0B00007f), "", true);
    BOOST_REQUIRE(g_syncManager.ProcessHeaders(&dummy, headers));
    const unsigned int cap = g_syncManager.CountInFlight();
    BOOST_REQUIRE_EQUAL(cap, headers.size());
    const uint256 first = headers.front().GetHash();
    const int64_t initialTime = g_syncManager.GetRequestTime(first);
    BOOST_REQUIRE_GT(initialTime, 0);
    BOOST_CHECK_EQUAL(g_syncManager.QueueBlocksParallel(cap), 0u);
    BOOST_CHECK_EQUAL(g_syncManager.CountInFlight(), cap);

    // No delivery and all slots full: when the timeout expires, the first
    // missing block and the rest of the window must be requested again.
    SetMockTime(10000061);
    BOOST_CHECK_EQUAL(g_syncManager.QueueBlocksParallel(cap), cap);
    BOOST_CHECK_GT(g_syncManager.GetRequestTime(first), initialTime);
    BOOST_CHECK_EQUAL(g_syncManager.CountInFlight(), cap);

    // One accepted block releases exactly one slot, and repeated ticks
    // never double-charge a live outstanding request.
    g_syncManager.BlockAccepted(first);
    BOOST_CHECK_EQUAL(g_syncManager.CountInFlight(), cap - 1);
}

BOOST_AUTO_TEST_SUITE_END()
