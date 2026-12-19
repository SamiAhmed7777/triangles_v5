// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#include "rpcens.h"
#include "ens_bridge.h"
#include "ens_reverse.h"
#include "wallet.h"
#include "base58.h"
#include "trianglesrpc.h"
#include "main.h"
#include "init.h"

#include "json/nlohmann_json.hpp"

#include <string>

using namespace json_spirit;
using namespace std;

namespace triens {

std::optional<Candidate> ResolveNameCandidate(const std::string& canonicalName, bool recheck,
                                              std::string& error)
{
    nlohmann::json lookup{{"action", "lookup"}, {"name", canonicalName}};
    std::string response;
    if (!RunBridge(lookup.dump(), response, error)) return std::nullopt;
    auto candidate = ParseAndValidateReply(response, canonicalName, nullptr, error);
    if (!candidate || !recheck) return candidate;
    nlohmann::json prev{{"name", candidate->name}, {"address", candidate->address},
                        {"record", candidate->record}, {"coinType", candidate->coinType},
                        {"chainId", candidate->chainId}, {"blockNumber", candidate->blockNumber},
                        {"blockHash", candidate->blockHash}};
    nlohmann::json request{{"action", "recheck"}, {"candidate", prev}};
    if (!RunBridge(request.dump(), response, error)) return std::nullopt;
    return ParseAndValidateReply(response, canonicalName, &*candidate, error);
}

} // namespace triens

namespace {

Object CandidateJSON(const triens::Candidate& c)
{
    Object o;
    o.push_back(Pair("name", c.name));
    o.push_back(Pair("address", c.address));
    o.push_back(Pair("record", c.record));
    o.push_back(Pair("chainId", static_cast<int64_t>(c.chainId)));
    o.push_back(Pair("coinType", static_cast<int64_t>(c.coinType)));
    o.push_back(Pair("blockNumber", c.blockNumber));
    o.push_back(Pair("blockHash", c.blockHash));
    return o;
}

bool HeldByWallet(const std::string& address, CTrianglesAddress& out)
{
    if (!pwalletMain) return false;
    out = CTrianglesAddress(address);
    return out.IsValid() && out.ToString() == address && IsMine(*pwalletMain, out.Get());
}

void RequireWallet()
{
    if (!pwalletMain) throw JSONRPCError(RPC_WALLET_ERROR, "No wallet is loaded.");
}

} // namespace

Value resolveens(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw runtime_error("resolveens <name>\nResolve a canonical .eth name to a TRI address.");
    const std::string raw = params[0].get_str();
    const auto canonical = triens::CanonicalName(raw);
    if (!canonical || *canonical != raw)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid ENS name");
    std::string error;
    const auto c = triens::ResolveNameCandidate(*canonical, false, error);
    if (!c) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error);
    return CandidateJSON(*c);
}

Value validatename(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw runtime_error("validatename <name>\nReturn canonical/resolve status for an ENS name.");
    const std::string raw = params[0].get_str();
    const auto canonical = triens::CanonicalName(raw);
    Object o;
    o.push_back(Pair("name", canonical ? *canonical : raw));
    o.push_back(Pair("canonical", canonical && *canonical == raw));
    if (!canonical || *canonical != raw) {
        o.push_back(Pair("resolves", false));
        return o;
    }
    std::string error;
    const auto c = triens::ResolveNameCandidate(*canonical, false, error);
    o.push_back(Pair("resolves", c.has_value()));
    if (c) o.push_back(Pair("address", c->address));
    return o;
}

Value getensrecord(const Array& params, bool fHelp)
{
    if (fHelp || params.size() < 1 || params.size() > 2)
        throw runtime_error("getensrecord <name> [key]\nENS text records are not supported by the configured address bridge.");
    throw JSONRPCError(RPC_MISC_ERROR, "ENS text records are not supported by the configured address bridge");
}

Value lookupens(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw runtime_error("lookupens <address>\nReturn the wallet-held ENS name for an address after forward verification.");
    RequireWallet();
    const std::string address = params[0].get_str();
    CTrianglesAddress addr;
    if (!HeldByWallet(address, addr))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "That address is not held by this wallet.");
    std::string stored;
    {
        LOCK(pwalletMain->cs_wallet);
        auto it = pwalletMain->mapAddressBook.find(addr.Get());
        if (it != pwalletMain->mapAddressBook.end()) stored = it->second;
    }
    std::string error;
    const auto name = triens::ReverseLookup(true, stored, address, [&](const std::string& n) {
        return triens::ResolveNameCandidate(n, false, error);
    }, &error);
    if (!name) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error);
    Object o;
    o.push_back(Pair("address", addr.ToString()));
    o.push_back(Pair("name", *name));
    return o;
}

Value setensname(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 2)
        throw runtime_error("setensname <address> <name>\nStore a wallet-local ENS name for a held address after forward verification.");
    RequireWallet();
    const std::string address = params[0].get_str();
    const std::string raw = params[1].get_str();
    CTrianglesAddress addr;
    if (!HeldByWallet(address, addr))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "That address is not held by this wallet.");
    const auto canonical = triens::CanonicalName(raw);
    if (!canonical || *canonical != raw)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid ENS name");
    std::string error;
    const auto c = triens::ResolveNameCandidate(*canonical, false, error);
    if (!c) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error);
    const CTrianglesAddress resolvedAddress(c->address);
    if (!resolvedAddress.IsValid() || resolvedAddress.ToString() != addr.ToString())
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "That ENS name does not resolve to that address.");
    {
        LOCK(pwalletMain->cs_wallet);
        for (const auto& kv : pwalletMain->mapAddressBook) {
            if (kv.second == *canonical && CTrianglesAddress(kv.first).ToString() != addr.ToString())
                throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "That ENS name is already stored for another address.");
        }
    }
    if (!pwalletMain->SetAddressBookName(addr.Get(), *canonical))
        throw JSONRPCError(RPC_WALLET_ERROR, "Could not store ENS name.");
    Object o;
    o.push_back(Pair("address", addr.ToString()));
    o.push_back(Pair("name", *canonical));
    return o;
}

Value listensnames(const Array& params, bool fHelp)
{
    if (fHelp || params.size() != 0)
        throw runtime_error("listensnames\nList wallet-local ENS name records.");
    RequireWallet();
    Array out;
    LOCK(pwalletMain->cs_wallet);
    for (const auto& kv : pwalletMain->mapAddressBook) {
        const auto canonical = triens::CanonicalName(kv.second);
        if (!canonical || *canonical != kv.second) continue;
        Object o;
        o.push_back(Pair("address", CTrianglesAddress(kv.first).ToString()));
        o.push_back(Pair("name", kv.second));
        out.push_back(o);
    }
    return out;
}
