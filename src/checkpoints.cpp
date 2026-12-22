// Copyright (c) 2009-2012 The Bitcoin developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "checkpoints.h"

#include "txdb.h"
#include "main.h"
#include "uint256.h"

namespace Checkpoints
{
    typedef std::map<int, uint256> MapCheckpoints;

    //
    // What makes a good checkpoint block?
    // + Is surrounded by blocks with reasonable timestamps
    //   (no blocks before with a timestamp after, none after with
    //    timestamp before)
    // + Contains no strange transactions
    //
    static MapCheckpoints mapCheckpoints = {
        {     0, hashGenesisBlockOfficial },
        {  2000, uint256("0x0000000000b5f20078bf46ebdf1500813bb6b2cb482065aa93b89e073b2c6467")},
        {  2101, uint256("0xd4ea1ac45b63c8162a7fc8033cec441db8d532ba988202849d7831e32fe2d059")},
        {  2847, uint256("0xb5015e2835f13fd3bb6135cff9b31ac33310c9b77d694bdb592b8680d98d018e")},
        {  3589, uint256("0xb12a2ca3db4e288cada98aa2139768532bd4474c49dd7b8158031032dac08d51")},
        {  3935, uint256("0xe16290c9757d1368b8d7c35de07d4f8f70c2c9f9c785b667df0c3bff85086ca6")},
        {  5703, uint256("0x587db07bb2172ad7db72c5fabc2518262a1b27f503f99417510b2c6fafa6557b")},
        {  9000, uint256("0x00000000019ef6b2f5e7c324c7d083ee94502305aabc7e9cd73a7fb2a57bb8db")},
        {  9001, uint256("0x6d5c6c5f201cc9e59659ee0da30d1430dc6bf3b12a8ff4c3864ab8d6286b0007")},
        {  9002, uint256("0xa1e20fb1d44688b763690cf74d6aefe859e4cc32981f9e3f2b2ae9702bbcf249")},
        { 10881, uint256("0x4b6554c45e1e6764a6f3c309c47baf53c9edd81f624e52b072518cd15da237e6")},
        { 17650, uint256("0x224940e1f986a202209b8e762728d1452ab45870c308abf84905674acf326a47")},
                // Recent finality pin (PoS era). Closes the long unchecked span from
                // 17650 to the live tip so stale-bootstrap / low-trust forks below
                // this height are rejected outright. Hash from the canonical chain.
                // Operator rollback canonical (cycle-32, 2026-08-06): the chain was
                // rolled back to height 2,172,037 (hash 52b12f09...) so the entire
                // span 2,172,038..2,224,763 no longer exists on the canonical chain.
                // All pins from 2,205,000..2,224,763 have been REMOVED from the map
                // (NOT preserved). Their block hashes are not in the canonical chain,
                // so leaving them as map entries would let GetTotalBlocksEstimate()
                // return a pre-rollback height — keeping the daemon permanently in
                // IBD because nBestHeight < GetTotalBlocksEstimate(). The pin at
                // 17,650 (line above) remains as the lowest anchored finality
                // reference.
                // Operator-rollback finality pin (cycle-33, 2026-08-06): the
                // canonical tip after the operator rollback to 2,172,037. Hash
                // verified against all 4 fleet nodes (DNS2/DNS3/Hetzner/SAMI-PC)
                // at canonical tip 2,172,037. Was the highest entry from
                // 2026-08-06 until the 2026-09-02 checkpoint rebase added the
                // pins below; retained as a hardened anchor of the rollback span.
                { 2172037, uint256("0x52b12f0970191505d9982449875822b78f075d7d76307abed45e7132f5fa2f16")}, // cycle-33 rollback pin
                // Checkpoint rebase to 2,200,899 (2026-09-02). A strict UTXO
                // replay of the full on-disk history (genesis..2,224,763) shows
                // that heights 2,172,038..2,200,899 validate cleanly, while the
                // canonical chain from height 2,200,900 (2026-04-07) onward
                // contains 805 coinstake inputs (in 603 blocks) that re-spend
                // outputs already spent by earlier blocks — accepted at the time
                // only because of the v5.8.x vSpent tracking bug. No correct
                // node can ever validate that span, so 2,200,899 is the last
                // block that can be canonical. Pins below restore 10k-block
                // spacing across the recovered span. Hashes computed directly
                // from blk0001.dat headers (X13) and cross-checked against the
                // chain that all live-network pins (2,222,900..2,224,763) sat on.
                { 2180000, uint256("0xe3d2780d838314cb759784757e7e84cd0f18a46d333d3e6aaa4f79d5060104a0")},
                { 2190000, uint256("0x682baf783581468ba18f9967254a7f3944e8b8c4cc7101e7d99b68f4f9dd5271")},
                { 2200000, uint256("0x0a8d0442f031f1258120f713f34e45f4f9a625fb753558e27b89b32ad5a9a740")},
                { 2200500, uint256("0x68fd5eedbefe80431fba92ee4ea37993f3e5f22f88b38a564e582a5c4aa15db2")},
                { 2200899, uint256("0x28e57e03c7f48df8ef0dedba2b93fd5176500729c955f86546c381be66952e55")}, // rebase base (last clean block)
                // Rebase snapshot anchor (2026-09-06): the published canonical
                // snapshot tip. Hash verified live via sami-pc getblockhash and
                // byte-reversed against utxo-snapshot-2201018.utx's internal
                // header blockhash. Highest pin: GetTotalBlocksEstimate()
                // returns 2,201,018.
                { 2201018, uint256("0x2a1894007595acaa5d303554253b3c328ebc870f248ffebf83e09a4c8156a78f")}, // canonical tip (rebase snapshot anchor)
                // Canonical snapshot rebase (2026-09-20): dumped live from the
                // fully-synced DNS2 via dumputxoset with the money-supply
                // completeness gate active (17,748 UTXOs sum exactly to the
                // tip's money supply). Tip verified via getblockhash.
                { 2203924, uint256("0xa838e60da0e5259ff87380d961b9bb5ca8d0d875775f5c54a95425b69e753a14")}, // canonical tip (snapshot anchor)
            };

    // Published UTXO snapshot file SHA256, keyed by snapshot height.
    // Each entry binds height -> SHA256 of the canonical snapshot file produced by
    // UtxoSnapshot::DumpSnapshot at that height. Used by SnapshotNet to verify
    // P2P-delivered snapshots without trusting any peer.
    //
    // Maintainers: after producing a snapshot, sha256 the file and add an entry
    // here. The corresponding (height, blockhash) must already exist in
    // mapCheckpoints / mapCheckpointsTestnet.
    static std::map<int, uint256> mapSnapshotHashes = {
        // ONLY the canonical entry may live here. GetBestSnapshotHeight()
        // returns this map's highest key and DownloadUtxoSnapshot trusts the
        // bootstrap manifest's advertised height when the (height, sha) pair
        // is present, so a retired entry would let a stale or replayed
        // manifest hand a fresh wallet an unloadable file. History: the
        // 2172037 rollback-era snapshot (fc3b2035...) was superseded
        // 2026-09-02 by the checkpoint rebase; the 2200899 Sep-1 dump
        // (5374ea23...7a) was retired 2026-09-06 — its writer serialization
        // is unreadable by the deployed binaries (CDataStream end-of-data).
        // Do NOT re-add retired entries; full history is in git, not in the
        // live trust-anchor map.
        // Canonical rebase snapshot (2026-09-06): dumped live from the
        // staking node (sami-pc, deployed binary v6.2.6.4), published at
        // bootstrap.cryptographic-triangles.org/utxo-snapshot.bin with
        // manifest v3.0. Load-verified end-to-end on DNS2 (all 2,201,019
        // headers + 17,720 UTXOs + txindex rebuild).
        // Canonical rebase snapshot (2026-09-06, ed3fe84e...) was superseded
        // 2026-09-20 by the 2203924 rebase below; the old file remains in git
        // history. Do NOT re-add retired entries; full history is in git, not
        // in the live trust-anchor map.
        // Canonical snapshot (2026-09-20): dumped live from the fully-synced
        // DNS2 (v6.2.6.7-g51c307d, rocksdb10 build) via dumputxoset with the
        // money-supply completeness gate active — 17,748 UTXOs sum exactly to
        // the tip money supply 222,547,813,902. Full-file SHA256 measured
        // post-write; tip blockhash RPC-verified. Deployed at
        // /root/.triangles/utxo-snapshot.bin on DNS2 (NODE_SNAPSHOT serving).
        { 2203924, uint256("0x677981dbdb47c5ce46cc2cc9c8c424a77533ca9a8597b6bb1ea2d7b4a0d908b9")}, // canonical (only entry)
    };

    static std::map<int, uint256> mapSnapshotHashesTestnet = {
    };

    static MapCheckpoints mapCheckpointsTestnet = {
        {     0, hashGenesisBlockTestNet },
#ifndef TRI_ISOLATED_TESTNET
        {  2000, uint256("0x0000000000b5f20078bf46ebdf1500813bb6b2cb482065aa93b89e073b2c6467")},
        {  2101, uint256("0xd4ea1ac45b63c8162a7fc8033cec441db8d532ba988202849d7831e32fe2d059")},
        {  2847, uint256("0xb5015e2835f13fd3bb6135cff9b31ac33310c9b77d694bdb592b8680d98d018e")},
        {  3589, uint256("0xb12a2ca3db4e288cada98aa2139768532bd4474c49dd7b8158031032dac08d51")},
        {  3935, uint256("0xe16290c9757d1368b8d7c35de07d4f8f70c2c9f9c785b667df0c3bff85086ca6")},
        {  5703, uint256("0x587db07bb2172ad7db72c5fabc2518262a1b27f503f99417510b2c6fafa6557b")},
        {  9000, uint256("0x00000000019ef6b2f5e7c324c7d083ee94502305aabc7e9cd73a7fb2a57bb8db")},
        {  9001, uint256("0x6d5c6c5f201cc9e59659ee0da30d1430dc6bf3b12a8ff4c3864ab8d6286b0007")},
        {  9002, uint256("0xa1e20fb1d44688b763690cf74d6aefe859e4cc32981f9e3f2b2ae9702bbcf249")},
        { 10881, uint256("0x4b6554c45e1e6764a6f3c309c47baf53c9edd81f624e52b072518cd15da237e6")},
        { 17650, uint256("0x224940e1f986a202209b8e762728d1452ab45870c308abf84905674acf326a47")},
#endif
    };

    bool CheckHardened(int nHeight, const uint256& hash)
    {
        MapCheckpoints& checkpoints = (fTestNet ? mapCheckpointsTestnet : mapCheckpoints);

        MapCheckpoints::const_iterator i = checkpoints.find(nHeight);
        if (i == checkpoints.end()) return true;
        return hash == i->second;
    }

    bool IsKnownCheckpoint(int nHeight, const uint256& hash)
    {
        MapCheckpoints& checkpoints = (fTestNet ? mapCheckpointsTestnet : mapCheckpoints);
        MapCheckpoints::const_iterator i = checkpoints.find(nHeight);
        if (i == checkpoints.end()) return false;
        return hash == i->second;
    }

    int GetTotalBlocksEstimate()
    {
        MapCheckpoints& checkpoints = (fTestNet ? mapCheckpointsTestnet : mapCheckpoints);

        return checkpoints.rbegin()->first;
    }

    int GetBestSnapshotHeight()
    {
        std::map<int, uint256>& snaps = (fTestNet ? mapSnapshotHashesTestnet : mapSnapshotHashes);
        if (snaps.empty()) return 0;
        return snaps.rbegin()->first;
    }

    bool GetSnapshotHash(int nHeight, uint256& fileHashOut)
    {
        std::map<int, uint256>& snaps = (fTestNet ? mapSnapshotHashesTestnet : mapSnapshotHashes);
        auto it = snaps.find(nHeight);
        if (it == snaps.end()) return false;
        fileHashOut = it->second;
        return true;
    }

    CBlockIndex* GetLastCheckpoint(const std::map<uint256, CBlockIndex*>& mapBlockIndex)
    {
        MapCheckpoints& checkpoints = (fTestNet ? mapCheckpointsTestnet : mapCheckpoints);

        for (auto it = checkpoints.rbegin(); it != checkpoints.rend(); ++it)
        {
            const uint256& hash = it->second;
            std::map<uint256, CBlockIndex*>::const_iterator t = mapBlockIndex.find(hash);
            if (t != mapBlockIndex.end())
                return t->second;
        }
        return nullptr;
    }

    // Independent of mapBlockIndex: returns the highest compiled checkpoint
    // height for the current network. Returns -1 if the compiled map is
    // empty (an unusual, but not impossible, configuration). Used as the
    // fail-closed reorg floor before pindexLastHardenedCheckpoint has been
    // resolved against the local block index (early IBD / reindex /
    // bootstrap before the checkpoint block has been downloaded).
    int GetLastCheckpointHeight()
    {
        MapCheckpoints& checkpoints = (fTestNet ? mapCheckpointsTestnet : mapCheckpoints);
        if (checkpoints.empty()) return -1;
        return checkpoints.rbegin()->first;
    }

    // triangles: synchronized checkpoint (centrally broadcasted)
    uint256 hashSyncCheckpoint = uint256("0x7e7a6e4dd5fe895106fca912dfbacaeaf2a89e76c6a588df8ff96e0e18b96021");
    uint256 hashPendingCheckpoint = uint256("0x7e7a6e4dd5fe895106fca912dfbacaeaf2a89e76c6a588df8ff96e0e18b96021");
    CSyncCheckpoint checkpointMessage;
    CSyncCheckpoint checkpointMessagePending;
    uint256 hashInvalidCheckpoint = 0;
    CCriticalSection cs_hashSyncCheckpoint;

    // triangles: get last synchronized checkpoint
    CBlockIndex* GetLastSyncCheckpoint()
    {
        LOCK(cs_hashSyncCheckpoint);
        if (!mapBlockIndex.count(hashSyncCheckpoint))
            error("GetSyncCheckpoint: block index missing for current sync-checkpoint %s", hashSyncCheckpoint.ToString().c_str());
        else
            return mapBlockIndex[hashSyncCheckpoint];
        return nullptr;
    }

    // triangles: only descendant of current sync-checkpoint is allowed
    bool ValidateSyncCheckpoint(uint256 hashCheckpoint)
    {
        if (!mapBlockIndex.count(hashSyncCheckpoint))
            return error("ValidateSyncCheckpoint: block index missing for current sync-checkpoint %s", hashSyncCheckpoint.ToString().c_str());
        if (!mapBlockIndex.count(hashCheckpoint))
            return error("ValidateSyncCheckpoint: block index missing for received sync-checkpoint %s", hashCheckpoint.ToString().c_str());

        CBlockIndex* pindexSyncCheckpoint = mapBlockIndex[hashSyncCheckpoint];
        CBlockIndex* pindexCheckpointRecv = mapBlockIndex[hashCheckpoint];

        if (pindexCheckpointRecv->nHeight <= pindexSyncCheckpoint->nHeight)
        {
            // Received an older checkpoint, trace back from current checkpoint
            // to the same height of the received checkpoint to verify
            // that current checkpoint should be a descendant block
            CBlockIndex* pindex = pindexSyncCheckpoint;
            while (pindex->nHeight > pindexCheckpointRecv->nHeight)
                if (!(pindex = pindex->pprev))
                    return error("ValidateSyncCheckpoint: pprev null - block index structure failure");
            if (pindex->GetBlockHash() != hashCheckpoint)
            {
                hashInvalidCheckpoint = hashCheckpoint;
                return error("ValidateSyncCheckpoint: new sync-checkpoint %s is conflicting with current sync-checkpoint %s", hashCheckpoint.ToString().c_str(), hashSyncCheckpoint.ToString().c_str());
            }
            return false; // ignore older checkpoint
        }

        // Received checkpoint should be a descendant block of the current
        // checkpoint. Trace back to the same height of current checkpoint
        // to verify.
        CBlockIndex* pindex = pindexCheckpointRecv;
        while (pindex->nHeight > pindexSyncCheckpoint->nHeight)
            if (!(pindex = pindex->pprev))
                return error("ValidateSyncCheckpoint: pprev2 null - block index structure failure");
        if (pindex->GetBlockHash() != hashSyncCheckpoint)
        {
            hashInvalidCheckpoint = hashCheckpoint;
            return error("ValidateSyncCheckpoint: new sync-checkpoint %s is not a descendant of current sync-checkpoint %s", hashCheckpoint.ToString().c_str(), hashSyncCheckpoint.ToString().c_str());
        }
        return true;
    }

    bool WriteSyncCheckpoint(const uint256& hashCheckpoint)
    {
        auto txdb_holder = MakeChainDB(); CTxDBBase& txdb = *txdb_holder;
        txdb.TxnBegin();
        if (!txdb.WriteSyncCheckpoint(hashCheckpoint))
        {
            txdb.TxnAbort();
            return error("WriteSyncCheckpoint(): failed to write to db sync checkpoint %s", hashCheckpoint.ToString().c_str());
        }
        if (!txdb.TxnCommit())
            return error("WriteSyncCheckpoint(): failed to commit to db sync checkpoint %s", hashCheckpoint.ToString().c_str());

        Checkpoints::hashSyncCheckpoint = hashCheckpoint;
        return true;
    }

    bool AcceptPendingSyncCheckpoint()
    {
        LOCK(cs_hashSyncCheckpoint);
        if (hashPendingCheckpoint != 0 && mapBlockIndex.count(hashPendingCheckpoint))
        {
            if (!ValidateSyncCheckpoint(hashPendingCheckpoint))
            {
                hashPendingCheckpoint = 0;
                checkpointMessagePending.SetNull();
                return false;
            }

            auto txdb_holder = MakeChainDB(); CTxDBBase& txdb = *txdb_holder;
            CBlockIndex* pindexCheckpoint = mapBlockIndex[hashPendingCheckpoint];
            if (!pindexCheckpoint->IsInMainChain())
            {
                CBlock block;
                if (!block.ReadFromDisk(pindexCheckpoint))
                    return error("AcceptPendingSyncCheckpoint: ReadFromDisk failed for sync checkpoint %s", hashPendingCheckpoint.ToString().c_str());
                if (!block.SetBestChain(txdb, pindexCheckpoint))
                {
                    hashInvalidCheckpoint = hashPendingCheckpoint;
                    return error("AcceptPendingSyncCheckpoint: SetBestChain failed for sync checkpoint %s", hashPendingCheckpoint.ToString().c_str());
                }
            }

            if (!WriteSyncCheckpoint(hashPendingCheckpoint))
                return error("AcceptPendingSyncCheckpoint(): failed to write sync checkpoint %s", hashPendingCheckpoint.ToString().c_str());
            hashPendingCheckpoint = 0;
            checkpointMessage = checkpointMessagePending;
            checkpointMessagePending.SetNull();
            printf("AcceptPendingSyncCheckpoint : sync-checkpoint at %s\n", hashSyncCheckpoint.ToString().c_str());
            // relay the checkpoint
            if (!checkpointMessage.IsNull())
            {
                for (CNode* pnode : vNodes)
                    checkpointMessage.RelayTo(pnode);
            }
            return true;
        }
        return false;
    }

    // Automatically select a suitable sync-checkpoint 
    uint256 AutoSelectSyncCheckpoint()
    {
        const CBlockIndex *pindex = pindexBest;
        // Search backward for a block within max span and maturity window
        while (pindex->pprev && (pindex->GetBlockTime() + CHECKPOINT_MAX_SPAN > pindexBest->GetBlockTime() || pindex->nHeight + 8 > pindexBest->nHeight))
            pindex = pindex->pprev;
        return pindex->GetBlockHash();
    }

    // Check against synchronized checkpoint
    // Disabled: master key removed in V5, no new sync checkpoints possible.
    // Always returns true to prevent stale DB-persisted checkpoints from blocking IBD.
    bool CheckSync(const uint256& hashBlock, const CBlockIndex* pindexPrev)
    {
        return true;
    }

    bool WantedByPendingSyncCheckpoint(uint256 hashBlock)
    {
        LOCK(cs_hashSyncCheckpoint);
        if (hashPendingCheckpoint == 0)
            return false;
        if (hashBlock == hashPendingCheckpoint)
            return true;
        if (mapOrphanBlocks.count(hashPendingCheckpoint)
            && hashBlock == WantedByOrphan(mapOrphanBlocks[hashPendingCheckpoint].get()))
            return true;
        return false;
    }

    // triangles: reset synchronized checkpoint to last hardened checkpoint
    bool ResetSyncCheckpoint()
    {
        LOCK(cs_hashSyncCheckpoint);
        const uint256& hash = mapCheckpoints.rbegin()->second;
        if (mapBlockIndex.count(hash) && !mapBlockIndex[hash]->IsInMainChain())
        {
            // checkpoint block accepted but not yet in main chain
            printf("ResetSyncCheckpoint: SetBestChain to hardened checkpoint %s\n", hash.ToString().c_str());
            auto txdb_holder = MakeChainDB(); CTxDBBase& txdb = *txdb_holder;
            CBlock block;
            if (!block.ReadFromDisk(mapBlockIndex[hash]))
                return error("ResetSyncCheckpoint: ReadFromDisk failed for hardened checkpoint %s", hash.ToString().c_str());
            if (!block.SetBestChain(txdb, mapBlockIndex[hash]))
            {
                return error("ResetSyncCheckpoint: SetBestChain failed for hardened checkpoint %s", hash.ToString().c_str());
            }
        }
        else if(!mapBlockIndex.count(hash))
        {
            // checkpoint block not yet accepted
            hashPendingCheckpoint = hash;
            checkpointMessagePending.SetNull();
            printf("ResetSyncCheckpoint: pending for sync-checkpoint %s\n", hashPendingCheckpoint.ToString().c_str());
        }

        for (auto it = mapCheckpoints.rbegin(); it != mapCheckpoints.rend(); ++it)
        {
            const uint256& hash = it->second;
            if (mapBlockIndex.count(hash) && mapBlockIndex[hash]->IsInMainChain())
            {
                if (!WriteSyncCheckpoint(hash))
                    return error("ResetSyncCheckpoint: failed to write sync checkpoint %s", hash.ToString().c_str());
                printf("ResetSyncCheckpoint: sync-checkpoint reset to %s\n", hashSyncCheckpoint.ToString().c_str());
                return true;
            }
        }

        return false;
    }

    void AskForPendingSyncCheckpoint(CNode* pfrom)
    {
        LOCK(cs_hashSyncCheckpoint);
        if (pfrom && hashPendingCheckpoint != 0 && (!mapBlockIndex.count(hashPendingCheckpoint)) && (!mapOrphanBlocks.count(hashPendingCheckpoint)))
            pfrom->AskFor(CInv(MSG_BLOCK, hashPendingCheckpoint));
    }

    bool SetCheckpointPrivKey(std::string strPrivKey)
    {
        (void)strPrivKey;
        return error("SetCheckpointPrivKey: synchronized checkpoints are disabled");
    }

    bool SendSyncCheckpoint(uint256 hashCheckpoint)
    {
        (void)hashCheckpoint;
        return error("SendSyncCheckpoint: synchronized checkpoints are disabled");
    }

    // Is the sync-checkpoint outside maturity window?
    bool IsMatureSyncCheckpoint()
    {
        LOCK(cs_hashSyncCheckpoint);
        if (!mapBlockIndex.count(hashSyncCheckpoint))
            return true; // no valid sync checkpoint, treat as mature
        const CBlockIndex* pindexSync = mapBlockIndex[hashSyncCheckpoint];
        return (nBestHeight >= pindexSync->nHeight + nCoinbaseMaturity ||
                pindexSync->GetBlockTime() + nStakeMinAge < GetAdjustedTime());
    }
}

// triangles: sync-checkpoint master key (DISABLED for decentralization - v5 hard fork)
const std::string CSyncCheckpoint::strMasterPubKey = "";

std::string CSyncCheckpoint::strMasterPrivKey = "";

// triangles: verify signature of sync-checkpoint message
// The master-key system is disabled. Reject these legacy messages instead of
// treating unsigned data as authenticated if a dispatcher is added later.
bool CSyncCheckpoint::CheckSignature()
{
    return error("CSyncCheckpoint::CheckSignature: synchronized checkpoints are disabled");
}

// triangles: process synchronized checkpoint
bool CSyncCheckpoint::ProcessSyncCheckpoint(CNode* pfrom)
{
    if (!CheckSignature())
        return false;

    LOCK(Checkpoints::cs_hashSyncCheckpoint);
    if (!mapBlockIndex.count(hashCheckpoint))
    {
        // We haven't received the checkpoint chain, keep the checkpoint as pending
        Checkpoints::hashPendingCheckpoint = hashCheckpoint;
        Checkpoints::checkpointMessagePending = *this;
        printf("ProcessSyncCheckpoint: pending for sync-checkpoint %s\n", hashCheckpoint.ToString().c_str());
        // Ask this guy to fill in what we're missing
        if (pfrom)
        {
            pfrom->PushGetBlocks(pindexBest, hashCheckpoint);
            // ask directly as well in case rejected earlier by duplicate
            // proof-of-stake because getblocks may not get it this time
            pfrom->AskFor(CInv(MSG_BLOCK, mapOrphanBlocks.count(hashCheckpoint)? WantedByOrphan(mapOrphanBlocks[hashCheckpoint].get()) : hashCheckpoint));
        }
        return false;
    }

    if (!Checkpoints::ValidateSyncCheckpoint(hashCheckpoint))
        return false;

    auto txdb_holder = MakeChainDB(); CTxDBBase& txdb = *txdb_holder;
    CBlockIndex* pindexCheckpoint = mapBlockIndex[hashCheckpoint];
    if (!pindexCheckpoint->IsInMainChain())
    {
        // checkpoint chain received but not yet main chain
        CBlock block;
        if (!block.ReadFromDisk(pindexCheckpoint))
            return error("ProcessSyncCheckpoint: ReadFromDisk failed for sync checkpoint %s", hashCheckpoint.ToString().c_str());
        if (!block.SetBestChain(txdb, pindexCheckpoint))
        {
            Checkpoints::hashInvalidCheckpoint = hashCheckpoint;
            return error("ProcessSyncCheckpoint: SetBestChain failed for sync checkpoint %s", hashCheckpoint.ToString().c_str());
        }
    }

    if (!Checkpoints::WriteSyncCheckpoint(hashCheckpoint))
        return error("ProcessSyncCheckpoint(): failed to write sync checkpoint %s", hashCheckpoint.ToString().c_str());
    Checkpoints::checkpointMessage = *this;
    Checkpoints::hashPendingCheckpoint = 0;
    Checkpoints::checkpointMessagePending.SetNull();
    printf("ProcessSyncCheckpoint: sync-checkpoint at %s\n", hashCheckpoint.ToString().c_str());
    return true;
}
