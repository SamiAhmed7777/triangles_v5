// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-2012 The Bitcoin developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "main.h"
#include "db.h"
#include "txdb.h"
#include "init.h"
#include "miner.h"
#include "trianglesrpc.h"

using namespace json_spirit;
using namespace std;

extern unsigned int nTargetSpacing;

Value getsubsidy(const Array& params, bool fHelp)
{
    if (fHelp || params.size() > 1)
        throw runtime_error(
            "getsubsidy [nTarget]\n"
            "Returns proof-of-work subsidy value for the specified value of target.");

    unsigned int nBits = 0;

    if (params.size() != 0)
    {
        CBigNum bnTarget(uint256(params[0].get_str()));
        nBits = bnTarget.GetCompact();
    }
    else
    {
        nBits = GetNextTargetRequired(pindexBest, false);
    }

    return (uint64_t)GetProofOfWorkReward(0);
}

Value getmininginfo(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 0)
        throw runtime_error(
            "getmininginfo\n"
            "Returns an object containing mining-related information.");

    uint64_t nMinWeight = 0, nMaxWeight = 0, nWeight = 0;
    pwalletMain->GetStakeWeight(*pwalletMain, nMinWeight, nMaxWeight, nWeight);

    Object obj, diff, weight;
    obj.push_back(Pair("blocks",        (int)nBestHeight));
    obj.push_back(Pair("currentblocksize",(uint64_t)nLastBlockSize));
    obj.push_back(Pair("currentblocktx",(uint64_t)nLastBlockTx));

    diff.push_back(Pair("proof-of-work",        GetDifficulty()));
    diff.push_back(Pair("proof-of-stake",       GetDifficulty(GetLastBlockIndex(pindexBest, true))));
    diff.push_back(Pair("search-interval",      (int)nLastCoinStakeSearchInterval));
    obj.push_back(Pair("difficulty",    diff));

    obj.push_back(Pair("blockvalue",    (uint64_t)GetProofOfWorkReward(0)));
    obj.push_back(Pair("netmhashps",     GetPoWMHashPS()));
    obj.push_back(Pair("netstakeweight", GetPoSKernelPS()));
    obj.push_back(Pair("errors",        GetWarnings("statusbar")));
    obj.push_back(Pair("pooledtx",      (uint64_t)mempool.size()));

    weight.push_back(Pair("minimum",    (uint64_t)nMinWeight));
    weight.push_back(Pair("maximum",    (uint64_t)nMaxWeight));
    weight.push_back(Pair("combined",  (uint64_t)nWeight));
    obj.push_back(Pair("stakeweight", weight));

    obj.push_back(Pair("stakeinterest",    (uint64_t)COIN_YEAR_REWARD));
    obj.push_back(Pair("testnet",       fTestNet));
    return obj;
}

Value getstakinginfo(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 0)
        throw runtime_error(
            "getstakinginfo\n"
            "Returns an object containing staking-related information.\n"
            "Includes diagnostic details about why staking may be disabled.");

    uint64_t nMinWeight = 0, nMaxWeight = 0, nWeight = 0;
    pwalletMain->GetStakeWeight(*pwalletMain, nMinWeight, nMaxWeight, nWeight);

    uint64_t nNetworkWeight = GetPoSKernelPS();
    bool staking = nLastCoinStakeSearchInterval && nWeight;
    int nExpectedTime = staking ? (nTargetSpacing * nNetworkWeight / nWeight) : -1;

    // Diagnostic: determine why staking might be disabled
    Array stakingDisabledReasons;
    if (!GetBoolArg("-staking", true))
        stakingDisabledReasons.push_back("staking disabled via -staking=0 flag");

    if (pwalletMain->IsLocked())
        stakingDisabledReasons.push_back("wallet is locked (use walletpassphrase <pw> <timeout> true)");

    if (vNodes.empty())
        stakingDisabledReasons.push_back("no network connections (need at least 1 peer)");

    if (IsInitialBlockDownload())
        stakingDisabledReasons.push_back("initial block download in progress");

    if (nWeight == 0)
        stakingDisabledReasons.push_back("no mature coins available (coins need 520 confirmations)");

    if (!staking && nLastCoinStakeSearchInterval == 0)
        stakingDisabledReasons.push_back("stake miner thread not running");

    Object obj;

    obj.push_back(Pair("enabled", GetBoolArg("-staking", true)));
    obj.push_back(Pair("staking", staking));
    obj.push_back(Pair("errors", GetWarnings("statusbar")));

    obj.push_back(Pair("currentblocksize", (uint64_t)nLastBlockSize));
    obj.push_back(Pair("currentblocktx", (uint64_t)nLastBlockTx));
    obj.push_back(Pair("pooledtx", (uint64_t)mempool.size()));

    obj.push_back(Pair("difficulty", GetDifficulty(GetLastBlockIndex(pindexBest, true))));
    obj.push_back(Pair("search-interval", (int)nLastCoinStakeSearchInterval));

    obj.push_back(Pair("weight", (uint64_t)nWeight));
    obj.push_back(Pair("netstakeweight", (uint64_t)nNetworkWeight));

    obj.push_back(Pair("expectedtime", nExpectedTime));

    // Add detailed diagnostics
    obj.push_back(Pair("walletlocked", pwalletMain->IsLocked()));
    obj.push_back(Pair("walletunlockedforstakingonly", fWalletUnlockStakingOnly));
    obj.push_back(Pair("connections", (int)vNodes.size()));
    obj.push_back(Pair("initialblockdownload", IsInitialBlockDownload()));
    obj.push_back(Pair("maturecoins", nWeight > 0));

    if (!stakingDisabledReasons.empty())
        obj.push_back(Pair("staking_disabled_reasons", stakingDisabledReasons));

    return obj;
}

// PoW mining RPCs (getwork, getworkex, getblocktemplate, submitblock) removed.
// PoW ended at block 9000 (CUTOFF_POW_BLOCK). These dead-code mining pool
// interfaces were removed to reduce false-positive antivirus detections,
// since AV engines pattern-match nonce-incrementing loops and mining pool
// protocols as "cryptominer" signatures.



#ifdef TRI_ISOLATED_TESTNET
// Integration-only early proof-of-work fixture. NO production RPC registration.
// Every non-genesis block goes through ordinary ProcessBlock validation.
namespace {
constexpr int TEST_HEIGHT_LIMIT = 99;
constexpr unsigned int TEST_NONCE_LIMIT = 1000000;

void RequireIsolatedTestNet()
{
    if (!fTestNet || !GetBoolArg("-isolatedtestnet", false) || !fNoListen ||
        !vNodes.empty() || !pindexBest || nBestHeight > TEST_HEIGHT_LIMIT)
        throw JSONRPCError(RPC_MISC_ERROR, "Not a disconnected isolated test chain");
}

int ReadCount(const Array& params, int limit)
{
    if (params.size() != 1 || params[0].type() != int_type)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Expected an integer count");
    const int64_t count = params[0].get_int64();
    if (count < 1 || count > limit)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Count outside fixture limit");
    return static_cast<int>(count);
}

// Build a valid early-era coinbase with a fresh wallet-owned key. Branch
// blocks omit mempool transactions to exercise the real reorganization path.
uint256 MineTestBlock(CBlockIndex* parent, bool includeMempool)
{
    if (!parent || parent->nHeight >= TEST_HEIGHT_LIMIT || fShutdown)
        throw JSONRPCError(RPC_MISC_ERROR, "Fixture height/shutdown limit");
    std::unique_ptr<CBlock> block(includeMempool
        ? CreateNewBlock(pwalletMain.get(), false)
        : new CBlock());
    if (!block)
        throw JSONRPCError(RPC_MISC_ERROR, "Block template failed");
    if (!includeMempool) {
        block->vtx.resize(1);
        block->vtx[0].vin.resize(1);
        block->vtx[0].vin[0].prevout.SetNull();
        block->vtx[0].vout.resize(1);
        // Restrict to heights below 100, where the historical subsidy is 1 TRI.
        block->vtx[0].vout[0].nValue = COIN;
    }
    CPubKey key;
    if (!pwalletMain->GetKeyFromPool(key, false) || !key.IsValid())
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Fixture keypool unavailable");
    block->vtx[0].vin[0].scriptSig = CScript() << (parent->nHeight + 1) << OP_0;
    block->vtx[0].vout[0].scriptPubKey.SetDestination(key.GetID());
    block->hashPrevBlock = parent->GetBlockHash();
    block->nBits = GetNextTargetRequired(parent, false);
    block->nTime = std::max<int64_t>(GetAdjustedTime(), parent->GetBlockTime() + 1);
    block->nTime = std::max<int64_t>(block->nTime, block->GetMaxTransactionTime());
    block->vtx[0].nTime = block->nTime;
    block->fMerkleTreeCached = false;
    block->hashMerkleRoot = block->BuildMerkleTree();
    CBigNum target;
    target.SetCompact(block->nBits);
    const uint256 hashTarget = target.getuint256();
    for (unsigned int nonce = 0; nonce < TEST_NONCE_LIMIT && !fShutdown; ++nonce) {
        block->nNonce = nonce;
        block->fCachedHash = false;
        const uint256 hash = block->GetHash();
        if (hash > hashTarget)
            continue;
        if (!ProcessBlock(nullptr, block.get()) || !mapBlockIndex.count(hash))
            throw JSONRPCError(RPC_MISC_ERROR, "Native block processing rejected fixture");
        return hash;
    }
    throw JSONRPCError(RPC_MISC_ERROR, "Fixture nonce search exhausted");
}
}

Value testnetstatus(const Array& params, bool fHelp)
{
    if (fHelp || !params.empty())
        throw runtime_error("testnetstatus\nReturn the isolated test daemon identity.");
    RequireIsolatedTestNet();
    Object result;
    result.push_back(Pair("isolated", true));
    result.push_back(Pair("testnet", true));
    result.push_back(Pair("blocks", nBestHeight));
    return result;
}

Value testnetgenerate(const Array& params, bool fHelp)
{
    if (fHelp)
        throw runtime_error("testnetgenerate <count>\nMine disposable blocks through native validation.");
    RequireIsolatedTestNet();
    const int count = ReadCount(params, TEST_HEIGHT_LIMIT - nBestHeight);
    Array hashes;
    for (int i = 0; i < count; ++i) {
        const uint256 hash = MineTestBlock(pindexBest, true);
        if (hashBestChain != hash)
            throw JSONRPCError(RPC_MISC_ERROR, "Fixture block did not become active");
        hashes.push_back(hash.GetHex());
    }
    return hashes;
}

Value testnetfork(const Array& params, bool fHelp)
{
    if (fHelp)
        throw runtime_error("testnetfork <depth>\nBuild a competing branch without mempool transactions.");
    RequireIsolatedTestNet();
    const int depth = ReadCount(params, std::min(20, nBestHeight));
    if (nBestHeight > TEST_HEIGHT_LIMIT - 10)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Insufficient fixture height for a fork");
    CBlockIndex* parent = pindexBest;
    for (int i = 0; i < depth; ++i)
        parent = parent->pprev;
    Array hashes;
    for (int i = 0; i < depth + 10; ++i) {
        const uint256 hash = MineTestBlock(parent, false);
        hashes.push_back(hash.GetHex());
        parent = mapBlockIndex.at(hash);
        if (hashBestChain == hash)
            return hashes;
    }
    throw JSONRPCError(RPC_MISC_ERROR, "Competing branch failed to become active");
}
#endif // TRI_ISOLATED_TESTNET
