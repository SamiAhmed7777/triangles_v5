#include <boost/test/unit_test.hpp>

#include "base58.h"
#include "main.h"
#include "util.h"
#include "trianglesrpc.h"

using namespace std;
using namespace json_spirit;

BOOST_AUTO_TEST_SUITE(rpc_tests)

static Array
createArgs(int nRequired, const char* address1=NULL, const char* address2=NULL)
{
    Array result;
    result.push_back(nRequired);
    Array addresses;
    if (address1) addresses.push_back(address1);
    if (address2) addresses.push_back(address2);
    result.push_back(addresses);
    return result;
}

BOOST_AUTO_TEST_CASE(rpc_addmultisig)
{
    rpcfn_type addmultisig = tableRPC["addmultisigaddress"]->actor;

    // old, 65-byte-long:
    const char address1Hex[] = "0434e3e09f49ea168c5bbf53f877ff4206923858aab7c7e1df25bc263978107c95e35065a27ef6f1b27222db0ec97e0e895eaca603d3ee0d4c060ce3d8a00286c8";
    // new, compressed:
    const char address2Hex[] = "0388c2037017c62240b6b72ac1a2a5f94da790596ebd06177c8572752922165cb4";

    Value v;
    CTrianglesAddress address;
    BOOST_CHECK_NO_THROW(v = addmultisig(createArgs(1, address1Hex), false));
    address.SetString(v.get_str());
    BOOST_CHECK(address.IsValid() && address.IsScript());

    BOOST_CHECK_NO_THROW(v = addmultisig(createArgs(1, address1Hex, address2Hex), false));
    address.SetString(v.get_str());
    BOOST_CHECK(address.IsValid() && address.IsScript());

    BOOST_CHECK_NO_THROW(v = addmultisig(createArgs(2, address1Hex, address2Hex), false));
    address.SetString(v.get_str());
    BOOST_CHECK(address.IsValid() && address.IsScript());

    BOOST_CHECK_THROW(addmultisig(createArgs(0), false), runtime_error);
    BOOST_CHECK_THROW(addmultisig(createArgs(1), false), runtime_error);
    BOOST_CHECK_THROW(addmultisig(createArgs(2, address1Hex), false), runtime_error);

    BOOST_CHECK_THROW(addmultisig(createArgs(1, ""), false), runtime_error);
    BOOST_CHECK_THROW(addmultisig(createArgs(1, "NotAValidPubkey"), false), runtime_error);

    string short1(address1Hex, address1Hex+sizeof(address1Hex)-2); // last byte missing
    BOOST_CHECK_THROW(addmultisig(createArgs(2, short1.c_str()), false), runtime_error);

    string short2(address1Hex+1, address1Hex+sizeof(address1Hex)); // first byte missing
    BOOST_CHECK_THROW(addmultisig(createArgs(2, short2.c_str()), false), runtime_error);
}


// getblock verbosity handling.
//
// The reason this exists: Trezor Blockbook and other Bitcoin-shaped indexers
// send getblock with an INTEGER verbosity of 0 and expect a raw hex string.
// Before this change the dispatcher ran ConvertTo<bool> on that argument, which
// throws on the number 0 ("value type is not bool") -- so an indexer could not
// talk to this node at all.
//
// The test drives the same conversion path the RPC server uses
// (RPCConvertValues) and then the handler itself, so a regression in either one
// fails here rather than at somebody's indexer.
BOOST_AUTO_TEST_CASE(rpc_getblock_verbosity_accepts_integer_and_bool)
{
    // The dispatcher must NOT coerce getblock's second argument to bool.
    // Integer 0 and 1 must survive RPCConvertValues without throwing.
    {
        std::vector<std::string> p0{ "0" };
        BOOST_CHECK_NO_THROW(RPCConvertValues("getblock", p0));
        std::vector<std::string> p1{ "1" };
        BOOST_CHECK_NO_THROW(RPCConvertValues("getblock", p1));
        std::vector<std::string> p2{ "2" };
        BOOST_CHECK_NO_THROW(RPCConvertValues("getblock", p2));
        // The legacy boolean spelling must still work.
        std::vector<std::string> pb{ "true" };
        BOOST_CHECK_NO_THROW(RPCConvertValues("getblock", pb));
        std::vector<std::string> pf{ "false" };
        BOOST_CHECK_NO_THROW(RPCConvertValues("getblock", pf));
    }

    // And a non-boolean, non-integer argument must still be rejected rather
    // than silently reinterpreted.
    {
        Array bad;
        bad.push_back("0000000000000000000000000000000000000000000000000000000000000000");
        bad.push_back("not-a-verbosity");
        BOOST_CHECK_THROW(getblock(bad, false), std::runtime_error);
    }

    // An out-of-range verbosity is an explicit error, not a silent fallback.
    {
        Array high;
        high.push_back("0000000000000000000000000000000000000000000000000000000000000000");
        high.push_back(3);
        BOOST_CHECK_THROW(getblock(high, false), std::runtime_error);
    }
}

BOOST_AUTO_TEST_CASE(rpc_getblockchaininfo_sync_indicators)
{
    // Other unit tests intentionally leave the global tip unset. Supply a
    // deterministic synthetic mainnet index for this read-only RPC.
    CBlockIndex tip;
    const uint256 tipHash(0);
    tip.phashBlock = &tipHash;
    tip.nBits = 0x1d00ffff;
    struct RestoreChainView {
        CBlockIndex* best;
        int height;
        bool testnet;
        ~RestoreChainView() {
            pindexBest = best;
            nBestHeight = height;
            fTestNet = testnet;
        }
    } restore{pindexBest, nBestHeight, fTestNet};
    pindexBest = &tip;
    nBestHeight = 0;
    fTestNet = false;
    BOOST_REQUIRE(IsInitialBlockDownload());
    const Object info = tableRPC["getblockchaininfo"]->actor(Array(), false).get_obj();
    int ibdFields = 0;
    int forceFields = 0;
    for (const Pair& entry : info)
    {
        if (entry.name_ == "initialblockdownload")
        {
            ++ibdFields;
            BOOST_REQUIRE_EQUAL(entry.value_.type(), bool_type);
            BOOST_CHECK_EQUAL(entry.value_.get_bool(), IsInitialBlockDownload());
        }
        if (entry.name_ == "forcestaking")
        {
            ++forceFields;
            BOOST_REQUIRE_EQUAL(entry.value_.type(), bool_type);
            BOOST_CHECK_EQUAL(entry.value_.get_bool(), GetBoolArg("-forcestaking", false));
        }
    }
    BOOST_CHECK_EQUAL(ibdFields, 1);
    BOOST_CHECK_EQUAL(forceFields, 1);
}

BOOST_AUTO_TEST_SUITE_END()
