// #502: native chain-context regression fixtures for the #493 strict-audit
// candidate.
//
// These fixtures call the REAL validation entry points (ConnectInputs,
// ConnectBlock, CheckProofOfStake, CheckBlockSignature, AcceptBlock) with
// chain context instead of only exercising context-free CheckBlock on raw
// vectors. Each check has:
//   - a valid control that reaches and passes the check, and
//   - individually invalid controls that are rejected at the intended check.
//
// History availability: the preserved 17650/17651/17691/17692 raw vectors
// are real mainnet blocks, but their UTXO set, previous transactions and
// stake-modifier chain are NOT present in this archive. Where real history is
// unavailable the fixture says so explicitly and uses SYNTHETIC chain context
// (marked SYNTHETIC in comments) — it never claims the synthetic context is
// the original chain state. Real vectors are used natively only for checks
// that do not need history (block signature, era predicates), plus a direct
// CheckProofOfStake probe that documents the missing-history failure.

#include <boost/test/unit_test.hpp>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>
#include "../json/json_compat.h"

#include "../main.h"
#include "../kernel.h"
#include "../util.h"
#include "../txdb.h"
#include "../script.h"
#include "../key.h"
#include "../checkpoints.h"
#include "../crypto_ecdsa.h"

extern unsigned int nStakeMinAge;
extern unsigned int nModifierInterval;
extern bool fStrictAuditMode;
extern int nBestHeight;
extern uint256 nBestChainTrust;
extern CBlockIndex* pindexBest;

struct StrictContextTestDbAccessor
{
    static bool ReadBlock(CTxDBBase& db, const uint256& hash, CDiskBlockIndex& out)
    {
        return db.Read(std::make_pair(std::string("blockindex"), hash), out);
    }
    static bool EraseBlock(CTxDBBase& db, const uint256& hash)
    {
        return db.Erase(std::make_pair(std::string("blockindex"), hash));
    }
};

extern uint256 SignatureHash(CScript scriptCode, const CTransaction& txTo,
                             unsigned int nIn, int nHashType);
bool CheckSig(const std::vector<unsigned char>& vchSig,
              const std::vector<unsigned char>& vchPubKey,
              const CScript& scriptCode, const CTransaction& txTo,
              unsigned int nIn, int nHashType, int nEraHeight=-1);

namespace {

struct StrictAuditGuard
{
    bool prev;
    explicit StrictAuditGuard(bool on) : prev(fStrictAuditMode) { fStrictAuditMode = on; }
    ~StrictAuditGuard() { fStrictAuditMode = prev; }
};

struct BestStateGuard
{
    CBlockIndex* prevBest;
    int prevHeight;
    uint256 prevTrust;
    BestStateGuard() : prevBest(pindexBest), prevHeight(nBestHeight), prevTrust(nBestChainTrust) {}
    ~BestStateGuard()
    {
        pindexBest = prevBest;
        nBestHeight = prevHeight;
        nBestChainTrust = prevTrust;
    }
};

CScript MakeP2PK(const valtype& vchPubKey)
{
    return CScript() << vchPubKey << OP_CHECKSIG;
}

// Coinbase tx valid for a PoS block: one input with a 2-byte scriptSig, one
// empty output, timestamp equal to the block time.
CTransaction MakePosCoinbase(unsigned int nTime)
{
    CTransaction tx;
    tx.nVersion = 1;
    tx.nTime = nTime;
    tx.nLockTime = 0;
    CTxIn in;
    in.prevout.SetNull();
    in.scriptSig = CScript() << OP_1 << OP_1;
    tx.vin.push_back(in);
    tx.vout.push_back(CTxOut(0, CScript()));
    return tx;
}

// Sign input nIn of tx against a P2PK scriptPubKey with SIGHASH_ALL.
bool SignP2PKInput(CKey& key, const CScript& scriptPubKey, CTransaction& tx, unsigned int nIn)
{
    uint256 sighash = SignatureHash(scriptPubKey, tx, nIn, SIGHASH_ALL);
    std::vector<unsigned char> sig;
    if (!key.Sign(sighash, sig))
        return false;
    sig.push_back((unsigned char)SIGHASH_ALL);
    tx.vin[nIn].scriptSig = CScript() << sig;
    return true;
}

// Write a block to the test datadir block file and return its position and
// the exact file offset of the first transaction (CBlock::WriteToDisk writes
// the 4-byte magic + 4-byte size prefix, then the serialized block: 80-byte
// header, CompactSize(vtx.size()), then transactions).
struct WrittenBlock
{
    unsigned int nFile = 0;
    unsigned int nBlockPos = 0;
    unsigned int nFirstTxPos = 0;
};

bool WriteBlockWithOffsets(CBlock& block, WrittenBlock& out)
{
    if (!block.WriteToDisk(out.nFile, out.nBlockPos))
        return false;
    const unsigned int headerSize =
        ::GetSerializeSize(CBlock(), SER_DISK, CLIENT_VERSION) - 2 * GetSizeOfCompactSize(0);
    out.nFirstTxPos = out.nBlockPos + headerSize + GetSizeOfCompactSize(block.vtx.size());
    return true;
}

} // namespace

BOOST_AUTO_TEST_SUITE(strict_context_tests)

// The pre-checkpoint AddToBlockIndex fast path must not seed zero modifiers
// when strict audit will later verify PoS kernels against that history.
BOOST_AUTO_TEST_CASE(strict_precheckpoint_index_computes_stake_modifier)
{
    BestStateGuard bestGuard;
    CBlockIndex parent;
    const unsigned int parentTime = 1700000100; // aligned to modifier interval
    parent.nHeight = 1;
    parent.nTime = parentTime;
    parent.SetStakeModifier(0x1122334455667788ULL, true);
    const uint256 parentHash = GetRandHash();
    auto parentIt = mapBlockIndex.insert(std::make_pair(parentHash, &parent)).first;
    parent.phashBlock = &parentIt->first;

    CBlockIndex best;
    best.nHeight = 3;
    best.nTime = parentTime + 10;
    pindexBest = &best;
    nBestHeight = best.nHeight;
    nBestChainTrust = ~uint256(0); // synthetic children remain side branches

    // Run the same native insertion under both mode settings. The default
    // historical fast path stays zero; strict mode inherits the real modifier.
    for (int mode = 0; mode != 2; ++mode) {
        StrictAuditGuard strictGuard(mode == 1);
        CBlock child;
        child.nVersion = 1;
        child.hashPrevBlock = parentHash;
        child.nTime = parentTime + 1;
        child.nBits = 0x207fffff;
        child.nNonce = mode + 1;
        const uint256 childHash = child.GetHash();
        const bool inserted = child.AddToBlockIndex(0, 0, uint256(0));
        BOOST_CHECK_MESSAGE(inserted, "synthetic pre-checkpoint child failed index insertion");
        auto it = mapBlockIndex.find(childHash);
        BOOST_CHECK(it != mapBlockIndex.end());
        auto db = MakeChainDB("cr+");
        CDiskBlockIndex onDisk;
        const bool persisted = StrictContextTestDbAccessor::ReadBlock(*db, childHash, onDisk);
        BOOST_CHECK(persisted);
        if (it != mapBlockIndex.end()) {
            CBlockIndex* idx = it->second;
            BOOST_CHECK_EQUAL(idx->nHeight, 2);
            BOOST_CHECK_EQUAL(idx->nStakeModifier,
                              mode ? 0x1122334455667788ULL : 0ULL);
            BOOST_CHECK_EQUAL(idx->GeneratedStakeModifier(), false);
            BOOST_CHECK_EQUAL(idx->nStakeModifierChecksum, GetStakeModifierChecksum(idx));
            if (persisted) {
                BOOST_CHECK_EQUAL(onDisk.nStakeModifier, idx->nStakeModifier);
                // The checksum is explicitly in-memory only in CBlockIndex.
            }
            delete idx;
            mapBlockIndex.erase(it);
        }
        // AddToBlockIndex commits to the test DB even for a side branch.
        // Remove exactly this synthetic record, retaining other fixtures.
        BOOST_CHECK(StrictContextTestDbAccessor::EraseBlock(*db, childHash));
        CDiskBlockIndex absent;
        BOOST_CHECK(!StrictContextTestDbAccessor::ReadBlock(*db, childHash, absent));
    }
    mapBlockIndex.erase(parentHash);
}

// ---------------------------------------------------------------------------
// 1. Maturity / input and issuance / reward through the native ConnectBlock.
//
// SYNTHETIC chain context: a synthetic UTXO entry and a synthetic previous
// block header are written into the isolated test datadir. The vector-era
// heights (17651) are used only as height context; the UTXO is not claimed to
// be real history.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(strict_connectblock_maturity_and_reward_controls)
{
    StrictAuditGuard strictGuard(true);
    auto txdbHolder = MakeChainDB("cr+");
    CTxDBBase& txdb = *txdbHolder;

    CKey key;
    key.MakeNewKey(true);
    valtype vpub = key.GetPubKey().Raw();
    const CScript p2pk = MakeP2PK(vpub);

    const unsigned int T = 1700000000;
    const unsigned int TprevBlock = T - 100000;   // block time of creating block
    const unsigned int TprevTx = T - 50000;       // tx timestamp of creating tx
    const int nHeight = 17651;

    // SYNTHETIC previous block header on disk (needed by GetCoinAge's
    // block.ReadFromDisk + ReadTxIndex, and by the min-age predicate).
    CBlock prevBlock;
    prevBlock.nVersion = 1;
    prevBlock.nTime = TprevBlock;
    prevBlock.nBits = 0x207fffff;
    WrittenBlock wb;
    BOOST_REQUIRE(WriteBlockWithOffsets(prevBlock, wb));

    const uint256 prevTxHash = GetRandHash();
    CTxIndex txindex(CDiskTxPos(wb.nFile, wb.nBlockPos, wb.nFirstTxPos), 1);
    BOOST_REQUIRE(txdb.UpdateTxIndex(prevTxHash, txindex));

    const int64_t stakeValue = 1000 * COIN;

    // Build a coinstake spending the synthetic UTXO and compute the coin age
    // through the real CTransaction::GetCoinAge.
    CTransaction coinstake;
    coinstake.nVersion = 1;
    coinstake.nTime = T;
    coinstake.nLockTime = 0;
    coinstake.vin.push_back(CTxIn(COutPoint(prevTxHash, 0), CScript()));
    coinstake.vout.push_back(CTxOut(0, CScript()));
    coinstake.vout.push_back(CTxOut(0, p2pk));

    auto seedUtxo = [&](bool fCoinBase, int nUtxoHeight) {
        CUtxoEntry entry;
        entry.nValue = stakeValue;
        entry.nHeight = nUtxoHeight;
        entry.scriptPubKey = CScript() << OP_TRUE;
        entry.fCoinBase = fCoinBase;
        entry.fCoinStake = false;
        entry.nTxTime = TprevTx;
        BOOST_REQUIRE(txdb.WriteUtxo(prevTxHash, 0, entry));
    };

    seedUtxo(false, nHeight - 100);

    uint64_t nCoinAge = 0;
    BOOST_REQUIRE(coinstake.GetCoinAge(txdb, nCoinAge));
    BOOST_REQUIRE_GT(nCoinAge, 0u);
    const int64_t nReward = GetProofOfStakeReward(nCoinAge, 0);
    BOOST_REQUIRE_GT(nReward, 0);
    coinstake.vout[1].nValue = stakeValue + nReward;

    auto makeBlock = [&](int64_t nStakeOut, CBlock& block) {
        block = CBlock();
        block.nVersion = 1;
        block.hashPrevBlock = prevBlock.GetHash();
        block.nTime = T;
        block.nBits = 0x207fffff;
        block.vtx.push_back(MakePosCoinbase(T));
        CTransaction cs = coinstake;
        cs.vout[1].nValue = nStakeOut;
        block.vtx.push_back(cs);
        block.hashMerkleRoot = block.BuildMerkleTree();
    };

    // --- Valid control: mature synthetic UTXO (fCoinBase=true, depth 7),
    // reward exactly equal to GetProofOfStakeReward(coinAge, 0).
    {
        seedUtxo(true, nHeight - nCoinbaseMaturity); // depth == maturity
        CBlock block;
        makeBlock(stakeValue + nReward, block);
        BOOST_REQUIRE(block.CheckBlock(false, false, false));

        // Direct ConnectInputs probe pins the maturity gate: depth == 7 passes.
        MapPrevTx inputs;
        bool fInvalid = false;
        BOOST_REQUIRE(block.vtx[1].FetchInputs(txdb, MapPrevTx(), true, false, inputs, fInvalid));
        CBlockIndex probe;
        probe.nHeight = nHeight;
        std::vector<CScriptCheck> checks;
        BOOST_CHECK(block.vtx[1].ConnectInputs(txdb, inputs, &probe, true, false, &checks));

        CBlockIndex pindex;
        pindex.nHeight = nHeight;
        pindex.nFile = 1;
        pindex.nBlockPos = 0;
        uint256 h = GetRandHash();
        pindex.phashBlock = &h;
        BOOST_CHECK_MESSAGE(block.ConnectBlock(txdb, &pindex, true),
                            "valid control rejected by strict ConnectBlock");
    }

    // --- Invalid control A: immature coinbase UTXO (depth 6 < 7) rejected at
    // ConnectInputs' maturity check, and by ConnectBlock end-to-end.
    {
        seedUtxo(true, nHeight - (nCoinbaseMaturity - 1));
        CBlock block;
        makeBlock(stakeValue + nReward, block);
        BOOST_REQUIRE(block.CheckBlock(false, false, false));

        MapPrevTx inputs;
        bool fInvalid = false;
        BOOST_REQUIRE(block.vtx[1].FetchInputs(txdb, MapPrevTx(), true, false, inputs, fInvalid));
        CBlockIndex probe;
        probe.nHeight = nHeight;
        std::vector<CScriptCheck> checks;
        BOOST_CHECK(!block.vtx[1].ConnectInputs(txdb, inputs, &probe, true, false, &checks));

        CBlockIndex pindex;
        pindex.nHeight = nHeight;
        pindex.nFile = 1;
        pindex.nBlockPos = 0;
        uint256 h = GetRandHash();
        pindex.phashBlock = &h;
        BOOST_CHECK(!block.ConnectBlock(txdb, &pindex, true));
    }

    // --- Invalid control B: immature coinstake UTXO (depth 6 < 7) rejected at
    // the same maturity gate.
    {
        CUtxoEntry entry;
        entry.nValue = stakeValue;
        entry.nHeight = nHeight - (nCoinbaseMaturity - 1);
        entry.scriptPubKey = CScript() << OP_TRUE;
        entry.fCoinBase = false;
        entry.fCoinStake = true;
        entry.nTxTime = TprevTx;
        BOOST_REQUIRE(txdb.WriteUtxo(prevTxHash, 0, entry));

        CBlock block;
        makeBlock(stakeValue + nReward, block);
        BOOST_REQUIRE(block.CheckBlock(false, false, false));

        MapPrevTx inputs;
        bool fInvalid = false;
        BOOST_REQUIRE(block.vtx[1].FetchInputs(txdb, MapPrevTx(), true, false, inputs, fInvalid));
        CBlockIndex probe;
        probe.nHeight = nHeight;
        std::vector<CScriptCheck> checks;
        BOOST_CHECK(!block.vtx[1].ConnectInputs(txdb, inputs, &probe, true, false, &checks));

        CBlockIndex pindex;
        pindex.nHeight = nHeight;
        pindex.nFile = 1;
        pindex.nBlockPos = 0;
        uint256 h = GetRandHash();
        pindex.phashBlock = &h;
        BOOST_CHECK(!block.ConnectBlock(txdb, &pindex, true));
    }

    // --- Invalid control C: over-issuance. Same valid mature input and coin
    // age, but the coinstake pays one satoshi more than GetProofOfStakeReward
    // allows. Context-free checks still pass, so the rejection is the reward
    // check ("coinstake pays too much").
    {
        seedUtxo(false, nHeight - 100);
        CBlock block;
        makeBlock(stakeValue + nReward + 1, block);
        BOOST_REQUIRE(block.CheckBlock(false, false, false));
        const int64_t nActual = block.vtx[1].GetValueOut() - stakeValue;
        BOOST_CHECK_GT(nActual, GetProofOfStakeReward(nCoinAge, 0));

        CBlockIndex pindex;
        pindex.nHeight = nHeight;
        pindex.nFile = 1;
        pindex.nBlockPos = 0;
        uint256 h = GetRandHash();
        pindex.phashBlock = &h;
        BOOST_CHECK(!block.ConnectBlock(txdb, &pindex, true));
    }

    // --- PoW issuance control: coinbase reward over-issuance is rejected by
    // the native ConnectBlock reward check; the exact reward is accepted.
    {
        BestStateGuard bestGuard;
        CBlockIndex powTip;
        powTip.nHeight = 500; // subsidy era: GetProofOfWorkReward uses pindexBest->nHeight
        uint256 hBest = GetRandHash();
        powTip.phashBlock = &hBest;
        pindexBest = &powTip;
        nBestHeight = 500;
        const int64_t powReward = GetProofOfWorkReward(0);
        BOOST_REQUIRE_GT(powReward, 0);

        auto makePowBlock = [&](int64_t nCoinbaseOut, CBlock& block) {
            block = CBlock();
            block.nVersion = 1;
            block.hashPrevBlock = GetRandHash();
            block.nTime = T;
            block.nBits = 0x207fffff;
            CTransaction cb = MakePosCoinbase(T);
            cb.vout[0].nValue = nCoinbaseOut;
            block.vtx.push_back(cb);
            block.hashMerkleRoot = block.BuildMerkleTree();
        };

        CBlock validPow;
        makePowBlock(powReward, validPow);
        BOOST_REQUIRE(validPow.CheckBlock(false, false, false));
        CBlockIndex p1;
        p1.nHeight = nHeight;
        uint256 h1 = GetRandHash();
        p1.phashBlock = &h1;
        BOOST_CHECK(validPow.ConnectBlock(txdb, &p1, true));

        CBlock badPow;
        makePowBlock(powReward + 1, badPow);
        BOOST_REQUIRE(badPow.CheckBlock(false, false, false));
        CBlockIndex p2;
        p2.nHeight = nHeight;
        uint256 h2 = GetRandHash();
        p2.phashBlock = &h2;
        BOOST_CHECK(!badPow.ConnectBlock(txdb, &p2, true));
    }

    BOOST_REQUIRE(txdb.EraseUtxo(prevTxHash, 0));
}

// ---------------------------------------------------------------------------
// 2. Strict kernel + block-signature validation through the native
// CheckProofOfStake / CheckBlockSignature / AcceptBlock path.
//
// SYNTHETIC chain context: synthetic stake-modifier block, synthetic previous
// block containing the stake transaction on disk, synthetic tx index. Height
// context 17692 (one past CRAPCHAIN_CUTOFF_BLOCK=17691) is used so the
// historical kernel bypass is not active; pindexBest is set above the cutoff
// for the same reason.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(strict_acceptblock_signature_and_kernel_controls)
{
    StrictAuditGuard strictGuard(true);
    BestStateGuard bestGuard;

    auto txdbHolder = MakeChainDB("cr+");
    CTxDBBase& txdb = *txdbHolder;

    CKey key;
    key.MakeNewKey(true);
    valtype vpub = key.GetPubKey().Raw();
    const CScript p2pk = MakeP2PK(vpub);

    const unsigned int Tprev = 1700000000;
    const int nPrevHeight = 17691;
    const int64_t stakeValue = 250 * COIN; // coin-day weight integer >= 1 after ~6 min past min age

    // SYNTHETIC stake transaction (the coin being spent by the coinstake).
    CTransaction txPrev;
    txPrev.nVersion = 1;
    txPrev.nTime = Tprev;
    txPrev.nLockTime = 0;
    {
        CTxIn in;
        in.prevout.SetNull();
        in.scriptSig = CScript() << OP_1 << OP_1;
        txPrev.vin.push_back(in);
        txPrev.vout.push_back(CTxOut(stakeValue, p2pk));
    }
    const uint256 txPrevHash = txPrev.GetHash();

    // SYNTHETIC previous block containing txPrev, written to the test block file.
    CBlock prevBlock;
    prevBlock.nVersion = 1;
    prevBlock.nTime = Tprev;
    prevBlock.nBits = 0x207fffff;
    prevBlock.vtx.push_back(txPrev);
    prevBlock.hashMerkleRoot = prevBlock.BuildMerkleTree();
    WrittenBlock wb;
    BOOST_REQUIRE(WriteBlockWithOffsets(prevBlock, wb));
    BOOST_REQUIRE(txdb.UpdateTxIndex(txPrevHash,
        CTxIndex(CDiskTxPos(wb.nFile, wb.nBlockPos, wb.nFirstTxPos), 1)));

    // SYNTHETIC chain index for the previous block, plus a synthetic
    // stake-modifier generation block 2*nModifierInterval later (satisfies
    // GetKernelStakeModifier's pnext walk).
    CBlockIndex pindexFrom(wb.nFile, wb.nBlockPos, prevBlock);
    pindexFrom.nHeight = nPrevHeight;
    pindexFrom.nTime = Tprev;
    pindexFrom.SetProofOfStake();
    // Strict indexing now computes modifiers below the checkpoint. Supply the
    // synthetic predecessor's generated modifier so native selection can run.
    pindexFrom.SetStakeModifier(0x1122334455667788ULL, true);

    CBlockIndex modifierIndex;
    modifierIndex.nHeight = nPrevHeight + 1;
    modifierIndex.nTime = Tprev + 2 * nModifierInterval + 100;
    modifierIndex.SetProofOfStake();
    modifierIndex.SetStakeModifier(0x1122334455667788ULL, true);
    uint256 hModifier = GetRandHash();
    modifierIndex.phashBlock = &hModifier;
    pindexFrom.pnext = &modifierIndex;

    const uint256 hFrom = prevBlock.GetHash();
    {
        auto res = mapBlockIndex.insert(std::make_pair(hFrom, &pindexFrom)).first;
        pindexFrom.phashBlock = &res->first;
    }

    // pindexBest above CRAPCHAIN_CUTOFF_BLOCK (17691) so CheckStakeKernelHash
    // does not take the historical "accept hash" bypass.
    CBlockIndex bestIndex;
    bestIndex.nHeight = 17695;
    bestIndex.nTime = Tprev + 50000;
    uint256 hBest = GetRandHash();
    bestIndex.phashBlock = &hBest;
    pindexBest = &bestIndex;
    nBestHeight = bestIndex.nHeight;
    nBestChainTrust = ~uint256(0);

    const unsigned int nBits = GetNextTargetRequired(&pindexFrom, true);

    // Coinstake template spending txPrev:0 (P2PK, signed) and paying to the
    // same P2PK key at vout[1] (block signer key convention).
    CTransaction coinstake;
    coinstake.nVersion = 1;
    coinstake.nTime = 0;
    coinstake.nLockTime = 0;
    coinstake.vin.push_back(CTxIn(COutPoint(txPrevHash, 0), CScript()));
    coinstake.vout.push_back(CTxOut(0, CScript()));
    coinstake.vout.push_back(CTxOut(stakeValue, p2pk));

    // Find a block time whose kernel hash meets the target. Each candidate
    // re-signs the coinstake input and runs the native CheckProofOfStake.
    unsigned int Tfound = 0;
    uint256 foundHashProof, foundTarget;
    const unsigned int tStart = Tprev + nStakeMinAge + 1;
    for (unsigned int t = tStart; t < tStart + 20000; ++t) {
        coinstake.nTime = t;
        BOOST_REQUIRE(SignP2PKInput(key, p2pk, coinstake, 0));
        uint256 hp, tp;
        if (CheckProofOfStake(coinstake, nBits, hp, tp)) {
            Tfound = t;
            foundHashProof = hp;
            foundTarget = tp;
            break;
        }
    }
    BOOST_REQUIRE_MESSAGE(Tfound != 0, "no valid synthetic kernel found in 20000 seconds");
    BOOST_TEST_MESSAGE("SYNTHETIC kernel found at nTime=" << Tfound
                       << " hashProof=" << foundHashProof.ToString()
                       << " target=" << foundTarget.ToString());

    auto buildPosBlock = [&](unsigned int nTime, const CTransaction& cs, CBlock& block) {
        block = CBlock();
        block.nVersion = 1;
        block.hashPrevBlock = hFrom;
        block.nTime = nTime;
        block.nBits = nBits;
        block.nNonce = 0;
        block.vtx.push_back(MakePosCoinbase(nTime));
        block.vtx.push_back(cs);
        block.hashMerkleRoot = block.BuildMerkleTree();
    };

    // Helper: sign the block with the coinstake vout[1] P2PK key.
    auto signBlock = [&](CBlock& block) {
        block.vchBlockSig.clear();
        std::vector<unsigned char> bsig;
        BOOST_REQUIRE(key.Sign(block.GetHash(), bsig));
        block.vchBlockSig = bsig;
    };

    // --- Invalid control A: tampered block signature. Everything else is the
    // valid block; rejection must be the signature gate.
    {
        CBlock block;
        buildPosBlock(Tfound, coinstake, block);
        signBlock(block);
        BOOST_REQUIRE(block.CheckBlock(true, true, true));
        BOOST_REQUIRE(block.CheckBlockSignature());
        CBlock badSig = block;
        badSig.vchBlockSig[0] ^= 0x01;
        BOOST_CHECK(!badSig.CheckBlockSignature());
        BOOST_CHECK(!badSig.AcceptBlock());
    }

    // --- Invalid control B: valid signature, failing kernel. Pick the next
    // second whose kernel fails CheckProofOfStake; re-sign tx and block so the
    // only failed check is the kernel.
    {
        // One second past the minimum-age boundary: GetWeight()==1, so the
        // integer coin-day weight is 0 and the kernel target is 0 -> the hash
        // cannot meet it. Deterministic kernel failure with a valid signature.
        const unsigned int tBad = Tprev + nStakeMinAge + 1;
        CTransaction csBad = coinstake;
        csBad.nTime = tBad;
        BOOST_REQUIRE(SignP2PKInput(key, p2pk, csBad, 0));
        {
            uint256 hp, tp;
            BOOST_REQUIRE(!CheckProofOfStake(csBad, nBits, hp, tp));
        }
        CBlock block;
        buildPosBlock(tBad, csBad, block);
        signBlock(block);
        BOOST_REQUIRE(block.CheckBlock(true, true, true));
        BOOST_REQUIRE(block.CheckBlockSignature());
        BOOST_CHECK(!block.AcceptBlock());
    }

    // --- Valid control: real signature + real kernel, strict AcceptBlock
    // succeeds through the full signature+kernel path.
    {
        CBlock block;
        buildPosBlock(Tfound, coinstake, block);
        signBlock(block);
        BOOST_REQUIRE(block.CheckBlock(true, true, true));
        BOOST_REQUIRE(block.CheckBlockSignature());
        BOOST_CHECK_MESSAGE(block.AcceptBlock(),
                            "valid synthetic PoS block rejected by strict AcceptBlock");
        auto mi = mapBlockIndex.find(block.GetHash());
        BOOST_REQUIRE(mi != mapBlockIndex.end());
        delete mi->second;
        mapBlockIndex.erase(mi);
    }

    mapBlockIndex.erase(hFrom);
}

// ---------------------------------------------------------------------------
// 3. Preserved real fork-boundary vectors under native checks + era
// predicates, with unavailable history explicitly reported.
//
// Real history (UTXO set, previous transactions, stake-modifier chain) for
// h17650/17651/17691/17692 is NOT available in the preserved archive, so the
// chain-context checks cannot be run against these raw blocks; the fixture
// asserts the native no-history outcome instead of pretending to validate
// them. Context-free + native block-signature checks and the era predicates
// ARE available and are asserted directly.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(fork_boundary_vectors_native_checks_and_era_predicates)
{
    const std::string path = "test/vectors/fork_boundary_17650_17692.json";
    std::ifstream input(path.c_str(), std::ios::binary);
    BOOST_REQUIRE_MESSAGE(input.good(), "missing shared consensus fixture: " << path);
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    json_spirit::Value doc;
    BOOST_REQUIRE(json_spirit::read(text, doc));
    const json_spirit::Object root = doc.get_obj();
    const json_spirit::Array blocks = json_spirit::find_value(root, "blocks").get_array();
    BOOST_REQUIRE_EQUAL(blocks.size(), 4u);

    std::map<int, CBlock> parsed;
    for (const auto& row : blocks) {
        const json_spirit::Object o = row.get_obj();
        const int height = json_spirit::find_value(o, "height").get_int();
        const std::string hex = json_spirit::find_value(o, "raw_hex").get_str();
        CDataStream stream(ParseHex(hex), SER_NETWORK, PROTOCOL_VERSION);
        CBlock block;
        stream >> block;
        BOOST_REQUIRE(stream.empty());
        parsed[height] = block;
    }
    BOOST_REQUIRE_EQUAL(parsed.size(), 4u);

    // Era predicates (real heights): strict audit must require signature and
    // never assume-valid at all four boundary heights; default mode assumes
    // valid below the compiled pin and does not require the signature there.
    {
        StrictAuditGuard strictGuard(true);
        for (const int h : {17650, 17651, 17691, 17692}) {
            BOOST_CHECK(!IsConsensusAssumeValidHeight(h));
            BOOST_CHECK(IsBlockSignatureRequiredAtHeight(h));
        }
    }
    {
        StrictAuditGuard defaultGuard(false);
        for (const int h : {17650, 17651, 17691, 17692}) {
            BOOST_CHECK(IsConsensusAssumeValidHeight(h));
            BOOST_CHECK(!IsBlockSignatureRequiredAtHeight(h));
        }
    }

    // Native CheckBlockSignature on the real blocks:
    //   h17650 is pre-v5 (FORK_HEIGHT_V5=17651) and its PoS block signature
    //     is high-S. #520: block-signature verification has no era/S gate
    //     (original direct CKey::Verify/OpenSSL ECDSA_verify), so it verifies
    //     with no context at all.
    //   h17651/17691/17692 are v5-era; if signed, the signature verifies;
    //     tampering it flips the result.
    BOOST_CHECK_EQUAL((int)FORK_HEIGHT_V5, 17651);
    BOOST_CHECK_EQUAL((int)CRAPCHAIN_CUTOFF_BLOCK, 17691);

    BOOST_CHECK(parsed[17650].CheckBlockSignature());
    for (const int h : {17651, 17691, 17692}) {
        const CBlock& b = parsed[h];
        if (b.vchBlockSig.empty()) {
            BOOST_CHECK(!b.CheckBlockSignature());
        } else {
            BOOST_CHECK_MESSAGE(b.CheckBlockSignature(),
                                "v5-era real vector failed native CheckBlockSignature at height " << h);
            CBlock tampered = b;
            tampered.vchBlockSig[0] ^= 0x01;
            BOOST_CHECK(!tampered.CheckBlockSignature());
        }
    }

    // Native kernel check on the real coinstake: original history (txPrev on
    // disk, UTXO set, stake-modifier chain) is unavailable, so
    // CheckProofOfStake must fail closed rather than accept. This is the
    // documented "history unavailable" outcome, not a consensus failure.
    for (const int h : {17650, 17651, 17691, 17692}) {
        const CBlock& b = parsed[h];
        BOOST_REQUIRE_GT(b.vtx.size(), 1u);
        BOOST_REQUIRE(b.vtx[1].IsCoinStake());
        uint256 hp, tp;
        BOOST_CHECK_MESSAGE(!CheckProofOfStake(b.vtx[1], b.nBits, hp, tp),
                            "real vector kernel unexpectedly validated without history at height " << h);
    }
}

// ---------------------------------------------------------------------------
// 4. Block-633 high-S ECDSA backend compatibility (pre-Pharao predicate).
//
// Independent bounded archive verification (Dot #505) showed the three block
// 633 inputs that failed under -strictaudit are high-S DER P2PK signatures.
// The original OpenSSL backend accepted high-S before Pharao; the pinned
// libsecp256k1 verifier is low-S-only. These fixtures pin the exact mainnet
// block 633 digests/pubkeys/signatures, prove the failure is backend low-S
// enforcement, and check the narrowly scoped pre-Pharao normalization gate.
// ---------------------------------------------------------------------------
namespace {

// DER canonical P2PK signature (without hashtype byte) with S replaced by
// n - S. Used to construct the high-S twin of a low-S signature produced by
// CKey::Sign. Minimal DER integer encoding is preserved.
std::vector<unsigned char> NegateDerS(const std::vector<unsigned char>& der)
{
    static const unsigned char ORDER[32] = {
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xfe,
        0xba,0xae,0xdc,0xe6,0xaf,0x48,0xa0,0x3b,
        0xbf,0xd2,0x5e,0x8c,0xd0,0x36,0x41,0x41
    };
    BOOST_REQUIRE(der.size() > 8 && der[0] == 0x30);
    const unsigned int lenR = der[3];
    BOOST_REQUIRE_EQUAL(der[2], 0x02);
    const unsigned int sOff = 4 + lenR;
    BOOST_REQUIRE(der[sOff] == 0x02);
    const unsigned int lenS = der[sOff + 1];
    BOOST_REQUIRE_EQUAL(sOff + 2 + lenS, der.size());
    const unsigned char* sBytes = &der[sOff + 2];

    // Right-align S into 32 big-endian bytes (strip one 0x00 sign pad).
    unsigned char s32[32] = {0};
    unsigned int start = 0;
    if (lenS == 33 && sBytes[0] == 0x00) start = 1;
    BOOST_REQUIRE_LE(lenS - start, 32u);
    std::memcpy(s32 + 32 - (lenS - start), sBytes + start, lenS - start);

    unsigned char out32[32];
    int borrow = 0;
    for (int i = 31; i >= 0; --i) {
        int v = (int)ORDER[i] - (int)s32[i] - borrow;
        if (v < 0) { v += 256; borrow = 1; } else { borrow = 0; }
        out32[i] = (unsigned char)v;
    }
    BOOST_REQUIRE_EQUAL(borrow, 0);
    BOOST_REQUIRE(std::memcmp(out32, s32, 32) != 0);

    // Minimal DER INTEGER for out32.
    unsigned int lead = 0;
    while (lead < 31 && out32[lead] == 0) ++lead;
    std::vector<unsigned char> encS;
    if (out32[lead] & 0x80) encS.push_back(0x00);
    encS.insert(encS.end(), out32 + lead, out32 + 32);

    std::vector<unsigned char> out;
    out.push_back(0x30);
    const unsigned int total = 2 + lenR + 2 + encS.size();
    BOOST_REQUIRE_LE(total, 127u);
    out.push_back((unsigned char)total);
    out.push_back(0x02);
    out.push_back((unsigned char)lenR);
    out.insert(out.end(), der.begin() + 4, der.begin() + 4 + lenR);
    out.push_back(0x02);
    out.push_back((unsigned char)encS.size());
    out.insert(out.end(), encS.begin(), encS.end());
    return out;
}

// DER length of the S INTEGER (including any 0x00 sign pad). This is the
// original-byte policy input: nLenS <= 32 accepted at every height; nLenS > 32
// (S >= 2^255) accepted only when the resolved era height <= 17691.
int DerLenS(const std::vector<unsigned char>& der)
{
    if (der.size() < 8 || der[0] != 0x30) return -1;
    const unsigned int lenR = der[3];
    const unsigned int sOff = 4 + lenR;
    if (sOff + 2 > der.size() || der[sOff] != 0x02) return -1;
    return (int)der[sOff + 1];
}

// Build a uint256 whose raw bytes (the bytes CKey::Verify hands to the ECDSA
// backend) are exactly the given 32-byte hex digest.
uint256 DigestFromBytes(const std::string& hex)
{
    const std::vector<unsigned char> raw = ParseHex(hex);
    BOOST_REQUIRE_EQUAL(raw.size(), 32u);
    uint256 h;
    std::memcpy(h.begin(), &raw[0], 32);
    return h;
}

} // namespace

BOOST_AUTO_TEST_CASE(strict_high_s_prepharao_compat_controls)
{
    // Exact mainnet block 633 inputs from the bounded archive diagnostic.
    // hash_hex is the uint256 display (GetHex) order; uint256::SetHex restores
    // the internal byte order passed to the ECDSA backend.
    struct Row {
        const char* name;
        const char* hash_hex;
        const char* pubkey_hex;
        const char* der_high_hex;
        const char* der_low_hex;
        const char* other_pubkey_hex;
    };
    const Row rows[] = {
        {"67acfa7c:in0",
         "68ccb6ff66cde691e65de85951c5cf6cc2dc74ceeb9d208938409e8a9cc6ba81",
         "02ec6d976c8d779e17afbd3324bcfba342cb7dea9725da58af878088cadd671a93",
         "3046022100e14809615f2d77e1f62d2ac6e33a4a3304cdb9dfa0a3412beafde92e7704d4ad022100b21bab4f5147b6851b320f0043efa9bdd92c6670131ec45fbd45fcf4f03010dd",
         "3045022100e14809615f2d77e1f62d2ac6e33a4a3304cdb9dfa0a3412beafde92e7704d4ad02204de454b0aeb8497ae4cdf0ffbc105640e18276769c29dbdc028c6197e0063064",
         "0289294eeaac58089e837416036843b977adc2f94eb069474ff786f2ee7e0910bd"},
        {"67acfa7c:in11",
         "07e908f91755c37915faa7a3306f80c10ffc2604597601f0013c6cde7a92e8f1",
         "02ec6d976c8d779e17afbd3324bcfba342cb7dea9725da58af878088cadd671a93",
         "304502206cfe542ad4b176d1994a987c4d44aa6da9b6a96945b5b16db749cd463dc5a371022100f9f5b11350e6e4c72fc7766225dd99350513161766931cf65e45f781f682d9e3",
         "304402206cfe542ad4b176d1994a987c4d44aa6da9b6a96945b5b16db749cd463dc5a3710220060a4eecaf191b38d038899dda2266c9b59bc6cf48b58345618c670ad9b3675e",
         "0289294eeaac58089e837416036843b977adc2f94eb069474ff786f2ee7e0910bd"},
        {"5204e56e:in0",
         "afbafa53e40a054ef2e65fc94701336e9d21e6b3be00783f3ac99f7e80dcde8a",
         "0289294eeaac58089e837416036843b977adc2f94eb069474ff786f2ee7e0910bd",
         "3045022054e90dfd1cbbb18da3fa6e323ae357d6f0a21f3365ed7ea3ea3b9b078bd00909022100de9eb0d65daf56544cb3351a2cc37307fdbd4bc28a9ea27e0c3888e4a8b7a772",
         "3044022054e90dfd1cbbb18da3fa6e323ae357d6f0a21f3365ed7ea3ea3b9b078bd00909022021614f29a250a9abb34ccae5d33c8cf6bcf1912424a9fdbdb399d5a8277e99cf",
         "02ec6d976c8d779e17afbd3324bcfba342cb7dea9725da58af878088cadd671a93"},
    };

    for (const Row& r : rows) {
        uint256 hash;
        hash.SetHex(r.hash_hex);
        const std::vector<unsigned char> pub = ParseHex(r.pubkey_hex);
        const std::vector<unsigned char> otherPub = ParseHex(r.other_pubkey_hex);
        const std::vector<unsigned char> high = ParseHex(r.der_high_hex);
        const std::vector<unsigned char> low = ParseHex(r.der_low_hex);

        // The high-S twin is exactly n - S of the low-S form.
        BOOST_CHECK_MESSAGE(NegateDerS(low) == high,
                            r.name << ": high-S DER is not n-S twin of low-S");

        CKey key;
        BOOST_REQUIRE(key.SetPubKey(CPubKey(pub)));
        CKey otherKey;
        BOOST_REQUIRE(otherKey.SetPubKey(CPubKey(otherPub)));

        // Low-S-only backend rejects the original historical signature;
        // pre-Pharao normalization accepts it; the low-S twin passes both.
        BOOST_CHECK_MESSAGE(!key.Verify(hash, high, false),
                            r.name << ": default low-S gate must reject high-S");
        BOOST_CHECK_MESSAGE(key.Verify(hash, high, true),
                            r.name << ": pre-Pharao normalization must accept high-S");
        BOOST_CHECK_MESSAGE(key.Verify(hash, low, false),
                            r.name << ": low-S twin must verify without normalization");
        BOOST_CHECK_MESSAGE(key.Verify(hash, low, true),
                            r.name << ": low-S twin must verify with normalization enabled");

        // Wrong digest and wrong key controls reject in both modes.
        uint256 badHash = hash;
        reinterpret_cast<unsigned char*>(&badHash)[0] ^= 0x01;
        BOOST_CHECK(!key.Verify(badHash, high, true));
        BOOST_CHECK(!key.Verify(badHash, low, false));
        BOOST_CHECK(!otherKey.Verify(hash, high, true));
        BOOST_CHECK(!otherKey.Verify(hash, low, false));

        // Direct backend entry point matches CKey::Verify.
        const unsigned char* hp = reinterpret_cast<const unsigned char*>(&hash);
        BOOST_CHECK(!ECDSA_verify_secp256k1(hp, &high[0], high.size(),
                                            &pub[0], pub.size(), false));
        BOOST_CHECK(ECDSA_verify_secp256k1(hp, &high[0], high.size(),
                                           &pub[0], pub.size(), true));
        BOOST_CHECK(ECDSA_verify_secp256k1(hp, &low[0], low.size(),
                                           &pub[0], pub.size(), false));
    }

    // Era boundary through the native CheckSig entry point. SYNTHETIC tx/key:
    // pindexBest height 632 is the pre-Pharao context while validating block
    // 633; 17692 is above CRAPCHAIN_CUTOFF_BLOCK (17691).
    {
        BestStateGuard guard;
        CBlockIndex pre, post;
        pre.nHeight = 632;
        post.nHeight = CRAPCHAIN_CUTOFF_BLOCK + 1;

        CKey key;
        key.MakeNewKey(true);
        const valtype pub = key.GetPubKey().Raw();
        const CScript p2pk = MakeP2PK(pub);

        CTransaction tx;
        tx.nVersion = 1;
        tx.nTime = 1700000000;
        tx.nLockTime = 0;
        tx.vin.push_back(CTxIn(COutPoint(uint256(), 0), CScript()));
        tx.vout.push_back(CTxOut(1000, p2pk));

        uint256 sighash = SignatureHash(p2pk, tx, 0, SIGHASH_ALL);
        std::vector<unsigned char> sig;
        BOOST_REQUIRE(key.Sign(sighash, sig));
        const std::vector<unsigned char> low = sig;
        std::vector<unsigned char> high = NegateDerS(sig);
        BOOST_REQUIRE(high != low);
        std::vector<unsigned char> lowFull = low;
        lowFull.push_back((unsigned char)SIGHASH_ALL);
        std::vector<unsigned char> highFull = high;
        highFull.push_back((unsigned char)SIGHASH_ALL);

        pindexBest = &pre;
        BOOST_CHECK_MESSAGE(CheckSig(lowFull, pub, p2pk, tx, 0, SIGHASH_ALL),
                            "pre-Pharao low-S must verify");
        BOOST_CHECK_MESSAGE(CheckSig(highFull, pub, p2pk, tx, 0, SIGHASH_ALL),
                            "pre-Pharao high-S must verify");
        BOOST_CHECK_MESSAGE(VerifyScript(CScript() << highFull, p2pk, tx, 0, SIGHASH_ALL, pre.nHeight),
                            "pre-Pharao script path must accept high-S DER");

        pindexBest = &post;
        BOOST_CHECK_MESSAGE(CheckSig(lowFull, pub, p2pk, tx, 0, SIGHASH_ALL),
                            "post-Pharao low-S must still verify");
        // #520: the crypto layer is height-independent, exactly like the
        // original OpenSSL CKey::Verify. The post-Pharao low-S rule lives in
        // IsCanonicalSignature on the ORIGINAL DER bytes (EvalScript), so
        // CheckSig alone (crypto only) must accept high-S at every height...
        BOOST_CHECK_MESSAGE(CheckSig(highFull, pub, p2pk, tx, 0, SIGHASH_ALL),
                            "post-Pharao CheckSig must accept high-S (crypto is height-independent)");
        // ...while the full script path still enforces the original-byte
        // policy gate: nLenS > 32 (S >= 2^255) is rejected after 17691.
        BOOST_REQUIRE_EQUAL(DerLenS(high), 33);
        BOOST_CHECK_MESSAGE(!VerifyScript(CScript() << highFull, p2pk, tx, 0, SIGHASH_ALL, post.nHeight),
                            "post-Pharao script path must reject the 33-byte high-S DER");
        BOOST_CHECK_MESSAGE(VerifyScript(CScript() << lowFull, p2pk, tx, 0, SIGHASH_ALL, post.nHeight),
                            "post-Pharao script path must accept the low-S twin");

        // Wrong-digest controls in both eras.
        CTransaction badTx = tx;
        badTx.vout[0].nValue += 1;
        pindexBest = &pre;
        BOOST_CHECK(!CheckSig(lowFull, pub, p2pk, badTx, 0, SIGHASH_ALL));
        BOOST_CHECK(!CheckSig(highFull, pub, p2pk, badTx, 0, SIGHASH_ALL));
        pindexBest = &post;
        BOOST_CHECK(!CheckSig(lowFull, pub, p2pk, badTx, 0, SIGHASH_ALL));
        BOOST_CHECK(!CheckSig(highFull, pub, p2pk, badTx, 0, SIGHASH_ALL));
    }
}

// ---------------------------------------------------------------------------
// #520: original-byte policy + height-independent crypto, exact controlled
// vectors (Dot message ae8f0819).
//   A: 32-byte high-S S = floor(n/2)+1 -> policy accepts at 17691 AND 17692
//      (the post-Pharao rule rejects only nLenS > 32, not high-S itself).
//   B: 33-byte high-S S = 2^255       -> policy accepts <=17691, rejects 17692.
// Both are cryptographically valid; low-S twins verify; invalid controls fail.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(strict_script_high_s_original_semantics_controls)
{
    // Vector A: S = floor(n/2)+1, Slen 32 (high-S but canonical by length).
    {
        const uint256 digest = DigestFromBytes(
            "9c03da66167196a8e5b12c1101767c47cd12f4b1bd5d797ea5e9fa573f227b63");
        const std::vector<unsigned char> pub = ParseHex(
            "026d8e097ef05cb6daef33f27eef6348778ca7e973d3d0339d63ff6fcfc4f9574b");
        const std::vector<unsigned char> high = ParseHex(
            "3044022079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"
            "02207fffffffffffffffffffffffffffffff5d576e7357a4501ddfe92f46681b20a1");
        const std::vector<unsigned char> low = ParseHex(
            "3044022079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"
            "02207fffffffffffffffffffffffffffffff5d576e7357a4501ddfe92f46681b20a0");

        BOOST_REQUIRE_EQUAL(DerLenS(high), 32);
        BOOST_REQUIRE_EQUAL(DerLenS(low), 32);
        BOOST_CHECK(NegateDerS(low) == high);

        // Original-byte policy: Slen 32 passes at both heights.
        std::vector<unsigned char> highSig = high;
        highSig.push_back((unsigned char)SIGHASH_ALL);
        std::vector<unsigned char> lowSig = low;
        lowSig.push_back((unsigned char)SIGHASH_ALL);
        BOOST_CHECK_MESSAGE(IsCanonicalSignature(highSig, CRAPCHAIN_CUTOFF_BLOCK),
                            "A: Slen32 high-S must pass policy at 17691");
        BOOST_CHECK_MESSAGE(IsCanonicalSignature(highSig, CRAPCHAIN_CUTOFF_BLOCK + 1),
                            "A: Slen32 high-S must pass policy at 17692 (original rule is nLenS>32)");

        // Crypto: low-S-only backend rejects; OpenSSL-compatible accepts.
        CKey key;
        BOOST_REQUIRE(key.SetPubKey(CPubKey(pub)));
        BOOST_CHECK(!key.Verify(digest, high, false));
        BOOST_CHECK(key.Verify(digest, high, true));
        BOOST_CHECK(key.Verify(digest, low, false));
        BOOST_CHECK(key.Verify(digest, low, true));

        // Invalid controls: wrong digest, wrong key, unknown hashtype byte.
        uint256 badDigest = digest;
        badDigest.begin()[0] ^= 0x01;
        BOOST_CHECK(!key.Verify(badDigest, high, true));
        BOOST_CHECK(!key.Verify(badDigest, low, false));
        CKey otherKey;
        otherKey.MakeNewKey(true);
        BOOST_CHECK(!otherKey.Verify(digest, high, true));
        BOOST_CHECK(!otherKey.Verify(digest, low, false));
        std::vector<unsigned char> badHashType = high;
        badHashType.push_back(0x00);
        BOOST_CHECK(!IsCanonicalSignature(badHashType, CRAPCHAIN_CUTOFF_BLOCK));
    }

    // Vector B: S = 2^255, Slen 33 (0x00-padded); policy rejects > 17691.
    {
        const uint256 digest = DigestFromBytes(
            "0641998106234453aa5f9d6a3178f4f8fd640324d231d726a60d7ea4e907e868");
        const std::vector<unsigned char> pub = ParseHex(
            "0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798");
        const std::vector<unsigned char> high = ParseHex(
            "3045022079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"
            "0221008000000000000000000000000000000000000000000000000000000000000000");
        const std::vector<unsigned char> low = ParseHex(
            "3044022079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"
            "02207ffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141");

        BOOST_REQUIRE_EQUAL(DerLenS(high), 33);
        BOOST_REQUIRE_EQUAL(DerLenS(low), 32);
        BOOST_CHECK(NegateDerS(low) == high);

        std::vector<unsigned char> highSig = high;
        highSig.push_back((unsigned char)SIGHASH_ALL);
        std::vector<unsigned char> lowSig = low;
        lowSig.push_back((unsigned char)SIGHASH_ALL);
        BOOST_CHECK_MESSAGE(IsCanonicalSignature(highSig, CRAPCHAIN_CUTOFF_BLOCK),
                            "B: Slen33 high-S must pass policy at 17691 (pre-Pharao)");
        BOOST_CHECK_MESSAGE(!IsCanonicalSignature(highSig, CRAPCHAIN_CUTOFF_BLOCK + 1),
                            "B: Slen33 high-S must fail policy at 17692");
        BOOST_CHECK(IsCanonicalSignature(lowSig, CRAPCHAIN_CUTOFF_BLOCK + 1));

        CKey key;
        BOOST_REQUIRE(key.SetPubKey(CPubKey(pub)));
        BOOST_CHECK(!key.Verify(digest, high, false));
        BOOST_CHECK(key.Verify(digest, high, true));
        BOOST_CHECK(key.Verify(digest, low, false));
        BOOST_CHECK(key.Verify(digest, low, true));

        uint256 badDigest = digest;
        badDigest.begin()[0] ^= 0x01;
        BOOST_CHECK(!key.Verify(badDigest, high, true));
        CKey otherKey;
        otherKey.MakeNewKey(true);
        BOOST_CHECK(!otherKey.Verify(digest, high, true));
    }
}

// ---------------------------------------------------------------------------
// #507: real mainnet high-S PoS block signatures through the native
// CheckBlock/CheckBlockSignature path with explicit parent-height era context.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(pos_block_signature_high_s_era_controls)
{
    const std::string path = "test/vectors/pos_block_sigs_2847_17650.json";
    std::ifstream input(path.c_str(), std::ios::binary);
    BOOST_REQUIRE_MESSAGE(input.good(), "missing fixture: " << path);
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    json_spirit::Value doc;
    BOOST_REQUIRE(json_spirit::read(text, doc));
    const json_spirit::Array blocks =
        json_spirit::find_value(doc.get_obj(), "blocks").get_array();
    BOOST_REQUIRE_EQUAL(blocks.size(), 4u);

    CKey otherKey;
    otherKey.MakeNewKey(true);
    const CScript otherP2PK = MakeP2PK(otherKey.GetPubKey().Raw());

    for (const auto& row : blocks) {
        const json_spirit::Object o = row.get_obj();
        const int height = json_spirit::find_value(o, "height").get_int();
        const int parentHeight = json_spirit::find_value(o, "parent_height").get_int();
        const std::string hash9 = json_spirit::find_value(o, "hash9").get_str();
        const std::string sigHex = json_spirit::find_value(o, "blocksig_hex").get_str();
        const std::string pubHex = json_spirit::find_value(o, "pubkey_hex").get_str();
        const std::string rawHex = json_spirit::find_value(o, "raw_hex").get_str();

        CDataStream stream(ParseHex(rawHex), SER_NETWORK, PROTOCOL_VERSION);
        CBlock block;
        stream >> block;
        BOOST_REQUIRE(stream.empty());
        BOOST_CHECK_EQUAL(block.GetHash().ToString(), hash9);
        const std::vector<unsigned char> sig = ParseHex(sigHex);
        const std::vector<unsigned char> pub = ParseHex(pubHex);
        BOOST_CHECK(block.vchBlockSig == sig);
        BOOST_REQUIRE(block.vtx.size() > 1u);
        BOOST_REQUIRE(block.vtx[1].vout.size() > 1u);
        BOOST_CHECK(block.vtx[1].vout[1].scriptPubKey == MakeP2PK(pub));
        BOOST_CHECK_EQUAL(parentHeight, height - 1);

        const uint256 hash = block.GetHash();
        CKey key;
        BOOST_REQUIRE(key.SetPubKey(CPubKey(pub)));

        // #520: the native block-signature path has no S-value or era gate.
        // The historical high-S signature must verify through it; the pinned
        // low-S-only backend still rejects it when asked to, and allowHighS
        // restores the original OpenSSL acceptance. The low-S twin passes both.
        BOOST_CHECK_MESSAGE(!key.Verify(hash, sig, false),
                            "h" << height << ": low-S backend must reject historical high-S block sig");
        BOOST_CHECK_MESSAGE(key.Verify(hash, sig, true),
                            "h" << height << ": OpenSSL-compatible verify must accept historical high-S block sig");
        const std::vector<unsigned char> low = NegateDerS(sig);
        BOOST_CHECK(key.Verify(hash, low, false));
        BOOST_CHECK(key.Verify(hash, low, true));

        // Native block-signature path: no era/cutoff context exists.
        BOOST_CHECK_MESSAGE(block.CheckBlockSignature(),
                            "h" << height << ": native block signature must verify (no era gate)");
        BOOST_CHECK_MESSAGE(block.CheckBlock(true, true, true),
                            "h" << height << ": CheckBlock must accept the historical high-S block signature");

        // Low-S twin block verifies too.
        CBlock lowBlock = block;
        lowBlock.vchBlockSig = low;
        BOOST_CHECK(lowBlock.CheckBlockSignature());

        // Wrong digest: header nonce change changes GetHash().
        CBlock badDigest = block;
        badDigest.nNonce ^= 1;
        badDigest.fCachedHash = false;
        BOOST_CHECK(badDigest.GetHash() != hash);
        BOOST_CHECK(!badDigest.CheckBlockSignature());

        // Wrong key: coinstake vout[1] P2PK pubkey swapped.
        CBlock badKey = block;
        badKey.vtx[1].vout[1].scriptPubKey = otherP2PK;
        BOOST_CHECK(!badKey.CheckBlockSignature());
    }
}

// ---------------------------------------------------------------------------
// #507: explicit era context vs mutable global pindexBest (branch/reorg,
// restart, parallel CScriptCheck) and both script caches across the era.
// SYNTHETIC keys/transactions; heights use the real cutoff.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(era_context_branch_restart_parallel_and_caches)
{
    BestStateGuard guard;
    CBlockIndex pre, post, branch;
    pre.nHeight = 632;                          // same parent height as #505 block 633
    post.nHeight = CRAPCHAIN_CUTOFF_BLOCK + 1;  // 17692, post-Pharao
    branch.nHeight = 17695;                     // stale old-branch tip (reorg)

    CKey key;
    key.MakeNewKey(true);
    const valtype pub = key.GetPubKey().Raw();
    const CScript p2pk = MakeP2PK(pub);

    auto makeTx = [&](unsigned int t, unsigned int extra) {
        CTransaction tx;
        tx.nVersion = 1;
        tx.nTime = t;
        tx.nLockTime = 0;
        tx.vin.push_back(CTxIn(COutPoint(uint256(), 0), CScript()));
        tx.vout.push_back(CTxOut(1000 + extra, p2pk));
        return tx;
    };
    auto makeSigned = [&](unsigned int t, unsigned int extra,
                          std::vector<unsigned char>& highFull,
                          std::vector<unsigned char>& lowFull) {
        CTransaction tx = makeTx(t, extra);
        uint256 sh = SignatureHash(p2pk, tx, 0, SIGHASH_ALL);
        std::vector<unsigned char> s;
        BOOST_REQUIRE(key.Sign(sh, s));
        std::vector<unsigned char> h = NegateDerS(s);
        lowFull = s; lowFull.push_back((unsigned char)SIGHASH_ALL);
        highFull = h; highFull.push_back((unsigned char)SIGHASH_ALL);
        return tx;
    };

    std::vector<unsigned char> highFull, lowFull;
    CTransaction tx = makeSigned(1700000000, 0, highFull, lowFull);
    const CScript highSigScript = CScript() << highFull;

    // Branch/reorg: global pindexBest points at old branch tip 17695 while
    // the block being connected is pre-era (parent 632). Explicit context
    // accepts the historical high-S sig; the old global predicate would reject.
    pindexBest = &branch;
    BOOST_CHECK(EraAllowsHighS(pre.nHeight));
    BOOST_CHECK(!EraAllowsHighS(branch.nHeight));
    BOOST_CHECK_MESSAGE(VerifyScript(highSigScript, p2pk, tx, 0, SIGHASH_ALL, pre.nHeight),
                        "branch context: explicit pre-era must accept high-S");
    BOOST_CHECK_MESSAGE(CheckSig(highFull, pub, p2pk, tx, 0, SIGHASH_ALL, pre.nHeight),
                        "CheckSig explicit pre-era must accept high-S despite global post-era best");

    // Reverse: global pindexBest pre-era, explicit post-era context rejects
    // the 33-byte high-S DER at the original-byte policy gate. The crypto layer
    // (CheckSig) stays height-independent and accepts at every height (#520).
    pindexBest = &pre;
    BOOST_REQUIRE_EQUAL(DerLenS(highFull), 33);
    BOOST_CHECK_MESSAGE(!VerifyScript(highSigScript, p2pk, tx, 0, SIGHASH_ALL, post.nHeight),
                        "explicit post-era must reject the 33-byte high-S at policy");
    BOOST_CHECK(CheckSig(highFull, pub, p2pk, tx, 0, SIGHASH_ALL, post.nHeight));

    // Restart: no pindexBest at all. Explicit context still decides the policy
    // gate; default (-1) fails closed to post-era strict for the DER policy.
    // CheckSig itself is height-independent and needs no context.
    pindexBest = nullptr;
    BOOST_CHECK(VerifyScript(highSigScript, p2pk, tx, 0, SIGHASH_ALL, pre.nHeight));
    BOOST_CHECK(!VerifyScript(highSigScript, p2pk, tx, 0, SIGHASH_ALL, post.nHeight));
    BOOST_CHECK(!VerifyScript(highSigScript, p2pk, tx, 0, SIGHASH_ALL));
    BOOST_CHECK(CheckSig(highFull, pub, p2pk, tx, 0, SIGHASH_ALL));

    // Parallel queue capture: CScriptCheck captures its era at construction;
    // flipping global pindexBest afterwards does not change its result.
    pindexBest = &post;
    CScriptCheck preCheck(p2pk, highSigScript, tx, 0, SIGHASH_ALL, pre.nHeight);
    pindexBest = &pre;
    CScriptCheck postCheck(p2pk, highSigScript, tx, 0, SIGHASH_ALL, post.nHeight);
    pindexBest = &post;
    BOOST_CHECK_MESSAGE(preCheck(), "captured pre-era CScriptCheck must pass with global post-era best");
    pindexBest = &pre;
    BOOST_CHECK_MESSAGE(!postCheck(), "captured post-era CScriptCheck must fail with global pre-era best");

    // Whole-script cache (scriptVerifyCache) era keying: a pre-era warm
    // success is stored only under the pre-era bit, so a post-era lookup
    // misses and re-verification rejects the high-S input.
    std::vector<unsigned char> hf1, lf1;
    CTransaction txA = makeSigned(1700000100, 1, hf1, lf1);
    const uint256 txAHash = txA.GetHash();
    pindexBest = &pre;
    CScriptCheck warmPre(p2pk, CScript() << hf1, txA, 0, SIGHASH_ALL, pre.nHeight);
    BOOST_CHECK(warmPre());
    BOOST_CHECK(scriptVerifyCache.Get(txAHash, 0, true));
    BOOST_CHECK(!scriptVerifyCache.Get(txAHash, 0, false));
    pindexBest = &branch;
    BOOST_CHECK(!scriptVerifyCache.Get(txAHash, 0, false));
    CScriptCheck postAttempt(p2pk, CScript() << hf1, txA, 0, SIGHASH_ALL, post.nHeight);
    BOOST_CHECK_MESSAGE(!postAttempt(),
                        "warm pre-era whole-script cache must not let post-era accept high-S");

    // Post-era low-S warm is cached under the post-era bit only.
    std::vector<unsigned char> hf2, lf2;
    CTransaction txB = makeSigned(1700000200, 2, hf2, lf2);
    pindexBest = &post;
    CScriptCheck postLow(p2pk, CScript() << lf2, txB, 0, SIGHASH_ALL, post.nHeight);
    BOOST_CHECK(postLow());
    BOOST_CHECK(scriptVerifyCache.Get(txB.GetHash(), 0, false));
    BOOST_CHECK(!scriptVerifyCache.Get(txB.GetHash(), 0, true));
}

// ---------------------------------------------------------------------------
// #520: equal-trust tip ordering is UNGATED by height (Dot #523 correction).
// 96bf97a introduced the lower-hash tiebreak in the same commit as the
// 2186941 drift gate, but the branch has no height condition; a671708f only
// changes the drift (90s) and the reorg rate limit (2 min); 1c068f4 / 9fb88bb
// prefer the earlier timestamp first, then the lower hash. These tests pin the
// exact branch ordering, the 2-minute runtime rule, and that the code never
// consults a height or the global tip to make the ordering decision.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(equal_trust_tip_ordering_ungated_and_restart)
{
    uint256 hashLow, hashHigh;
    hashLow.SetHex("00000000000000000000000000000000000000000000000000000000000000aa");
    hashHigh.SetHex("00000000000000000000000000000000000000000000000000000000000000ff");

    CBlockIndex a, b;
    a.phashBlock = &hashHigh;
    b.phashBlock = &hashLow;

    // Earlier block time wins regardless of hash, in both directions.
    a.nTime = 1000; b.nTime = 1001;
    BOOST_CHECK(PreferEqualTrustTip(a, b));
    BOOST_CHECK(!PreferEqualTrustTip(b, a));

    // Equal time: lower hash wins, in both directions.
    a.nTime = 1000; b.nTime = 1000;
    BOOST_CHECK(PreferEqualTrustTip(b, a));   // b = lower hash
    BOOST_CHECK(!PreferEqualTrustTip(a, b));

    // Identical candidate (same time, same hash): never preferred, so an
    // equal-trust branch cannot churn on itself.
    BOOST_CHECK(!PreferEqualTrustTip(a, a));

    // No height gate: the same rule applies below 2186941 and above it.
    a.nHeight = 2; b.nHeight = 1;
    a.nTime = 1000; b.nTime = 1001;
    BOOST_CHECK(PreferEqualTrustTip(a, b));
    a.nHeight = FORK_HEIGHT_V5_4 + 100; b.nHeight = FORK_HEIGHT_V5_4 + 99;
    BOOST_CHECK(PreferEqualTrustTip(a, b));
    a.nHeight = 2000000; b.nHeight = 1999999;   // pre-V5.4, equal trust
    BOOST_CHECK(PreferEqualTrustTip(a, b));

    // The helper does not read the global tip: flipping pindexBest leaves the
    // ordering unchanged (branch/reorg safety).
    BestStateGuard guard;
    pindexBest = &b;
    BOOST_CHECK(PreferEqualTrustTip(a, b));
    pindexBest = &a;
    BOOST_CHECK(PreferEqualTrustTip(a, b));

    // Equal-trust reorg rate limit: strictly greater than 2 minutes.
    BOOST_CHECK(!EqualTrustReorgAllowed(1000, 1000 - 120));  // exactly 2 min -> blocked
    BOOST_CHECK(EqualTrustReorgAllowed(1000, 1000 - 121));   // 2 min + 1s -> allowed
    BOOST_CHECK(EqualTrustReorgAllowed(1000, 0));            // first ever -> allowed

    // Restart: the limiter state is an in-memory static initialised to 0, so a
    // restarted node may take the lawful equal-trust branch immediately; the
    // ordering rule itself is unchanged by the restart.
    BOOST_CHECK(EqualTrustReorgAllowed(1700000000, 0));
    a.nTime = 2000; b.nTime = 2001;
    BOOST_CHECK(PreferEqualTrustTip(a, b));
}

BOOST_AUTO_TEST_SUITE_END()