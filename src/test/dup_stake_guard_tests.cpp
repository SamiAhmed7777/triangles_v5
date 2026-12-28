// Copyright (c) 2026 Triangles developers
// Distributed under the MIT/X11 software license
//
// DUPLICATE-STAKE FLOOD GUARD TESTS
//
// The guard in ProcessBlock() rejects a second block that reuses a stake
// proof. It exists to bound a PEER flooding us with such blocks, so it must
// only apply to peer-sourced blocks.
//
// Why the local path must be exempt: the preserved 2022 archive holds two
// competing records at height 735658 that both claim the stake proof
// (COutPoint(4b4830a5f0, 1), 1498885468), and the chain the archive continues
// on is built on the SECOND record. A strict -loadblock import that rejects
// the second record stops on a branch the network never had (observed: run 2
// aborted with rejected_invalid=1 on block e25de35f...0134). Every consensus
// check — CheckBlock, AcceptBlock, ConnectBlock, stake kernel, block
// signature — still runs for locally imported blocks; only the anti-flood
// guard is skipped.
//
// The peer-sourced rejections below are the behaviour that must NOT change.

#include <boost/test/unit_test.hpp>

#include "../main.h"

BOOST_AUTO_TEST_SUITE(dup_stake_guard_tests)

// Peer-sourced duplicate: still rejected. This is the flood bound and the
// reason the guard exists — losing it would let one stake proof be replayed
// into an unbounded number of indexed blocks.
BOOST_AUTO_TEST_CASE(peer_duplicate_stake_is_rejected)
{
    BOOST_CHECK(DuplicateStakeGuardRejects(/*fIsProofOfStake=*/true,
                                           /*fFromPeer=*/true,
                                           /*fIgnoreDupStake=*/false,
                                           /*fStakeAlreadySeen=*/true,
                                           /*fHasOrphanChild=*/false));
}

// Pre-existing exception: a duplicate stake is allowed when we already hold
// an orphan whose parent is this block (the ancestor may unblock the gap).
BOOST_AUTO_TEST_CASE(peer_duplicate_stake_with_orphan_child_is_allowed)
{
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, true, false, true, true));
}

// Operator escape hatch.
BOOST_AUTO_TEST_CASE(ignoredupstake_flag_disables_the_guard)
{
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, true, true, true, false));
}

// Nothing to guard against when the proof has not been seen.
BOOST_AUTO_TEST_CASE(unseen_stake_is_never_rejected)
{
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, true, false, false, false));
}

// Proof-of-work blocks carry no stake proof at all.
BOOST_AUTO_TEST_CASE(non_pos_block_is_never_rejected)
{
    BOOST_CHECK(!DuplicateStakeGuardRejects(false, true, false, true, false));
    BOOST_CHECK(!DuplicateStakeGuardRejects(false, false, false, true, false));
}

// THE FIX: a locally sourced block (-loadblock archive import, self-generated)
// is never rejected by the flood guard, even when its stake proof is already
// recorded. Chain selection by trust then decides which sibling wins.
BOOST_AUTO_TEST_CASE(local_duplicate_stake_is_allowed)
{
    BOOST_CHECK(!DuplicateStakeGuardRejects(/*fIsProofOfStake=*/true,
                                            /*fFromPeer=*/false,
                                            /*fIgnoreDupStake=*/false,
                                            /*fStakeAlreadySeen=*/true,
                                            /*fHasOrphanChild=*/false));
    // Every other local combination stays un-rejected too.
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, false, false, true, true));
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, false, true, true, false));
    BOOST_CHECK(!DuplicateStakeGuardRejects(true, false, false, false, false));
}

BOOST_AUTO_TEST_SUITE_END()
