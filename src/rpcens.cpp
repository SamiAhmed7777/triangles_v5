// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's ENS RPC verbs.
//
// These are the SAME verbs tri7 exposes, with the same names, the same
// parameters and the same result shapes (docs/ens-wallet-surface-spec.md
// §3):
//
//   resolveens <name>              forward: a name -> a TRI address
//   getensrecord <name> [key]       the text records of a name
//   validatename <name>             the canonical form, and whether it resolves
//   lookupens <address>             reverse: the name the WALLET HOLDS for it
//   setensname <address> <name>     store the wallet's own name record
//   listensnames                    the wallet's own name records
//
// The reverse verbs are WALLET-SCOPED: a name can only be looked up for an
// address the wallet holds, and the refusal happens locally, before any
// resolver query, so nothing about addresses the wallet does not hold
// leaves the machine.
#include "ens_bridge.h"
#include "ens_resolver.h"
#include "ens_reverse.h"

#include "base58.h"
#include "init.h"
#include "json/json_compat.h"
#include "trianglesrpc.h"
#include "util.h"
#include "wallet.h"

#include <memory>
#include <stdexcept>
#include <string>

namespace {

// The wallet's own base58check encoder.
std::string EncodePayload(const triens::Base58Payload& payload)
{
    return EncodeBase58Check(std::vector<unsigned char>(payload.begin(), payload.end()));
}

// The bridge configuration, read once per call. A missing configuration
// is a clear error, not a silent empty answer.
bool BridgeReady(triens::BridgeConfig* config)
{
    *config = triens::BridgeConfig::Read();
    if (!config->Valid()) return false;
    return true;
}

// Resolve a name through the bridge and validate the reply.
//
// Returns the validated candidate, or throws a JSON-RPC error.
// The result of a forward lookup: the validated candidate AND the text
// records the resolver returned with it.
struct Resolution {
    triens::Candidate candidate;
    json_spirit::Object text;
};

Resolution ResolveNameWithText(const std::string& name)
{
    const auto canonical = triens::CanonicalName(name);
    if (!canonical) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Not a valid ENS name.");
    }

    triens::BridgeConfig config;
    if (!BridgeReady(&config)) {
        throw JSONRPCError(RPC_WALLET_ERROR,
            "Configure an explicit HTTPS ENS RPC endpoint and a trusted runtime.");
    }

    std::string reply;
    std::string error;
    if (!triens::RunBridge(config, *canonical, &reply, &error)) {
        throw JSONRPCError(RPC_WALLET_ERROR, error);
    }

    // The reply is a bounded JSON document. The compat layer's Object is
    // a vector of pairs, so the fields are looked up by scanning.
    json_spirit::Value parsed;
    if (!json_spirit::read(reply, parsed) || parsed.type() != json_spirit::obj_type) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response.");
    }
    const json_spirit::Object obj = parsed.get_obj();

    const auto field = [](const json_spirit::Object& o, const char* key) -> const json_spirit::Value* {
        for (const auto& pair : o) {
            if (pair.name_ == key) return &pair.value_;
        }
        return nullptr;
    };

    const json_spirit::Value* v_ok = field(obj, "ok");
    if (!v_ok || v_ok->type() != json_spirit::bool_type) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response.");
    }
    if (!v_ok->get_bool()) {
        throw JSONRPCError(RPC_WALLET_ERROR, "ENS lookup failed. Check trusted resolver configuration.");
    }
    // The reply carries EXACTLY these fields. An unexpected field is a
    // refusal, not a shrug: a resolver that starts sending something we
    // do not understand is a resolver we cannot reason about.
    {
        static const char* kKnownTop[] = {"ok", "candidate", "error", "text"};
        for (const auto& pair : obj) {
            bool known = false;
            for (const char* k : kKnownTop) {
                if (pair.name_ == k) { known = true; break; }
            }
            if (!known) {
                throw JSONRPCError(RPC_WALLET_ERROR,
                    "Invalid ENS bridge response: unexpected field.");
            }
        }
    }

    const json_spirit::Value* v_candidate = field(obj, "candidate");
    if (!v_candidate || v_candidate->type() != json_spirit::obj_type) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Missing ENS candidate.");
    }
    const json_spirit::Object c = v_candidate->get_obj();
    {
        static const char* kKnownCandidate[] = {"name", "address", "record", "chainId",
                                               "coinType", "blockNumber", "blockHash"};
        for (const auto& pair : c) {
            bool known = false;
            for (const char* k : kKnownCandidate) {
                if (pair.name_ == k) { known = true; break; }
            }
            if (!known) {
                throw JSONRPCError(RPC_WALLET_ERROR,
                    "Invalid ENS bridge response: unexpected candidate field.");
            }
        }
    }

    const auto get_str = [&c, &field](const char* key, const char* what) -> std::string {
        const json_spirit::Value* v = field(c, key);
        if (!v || v->type() != json_spirit::str_type) {
            throw JSONRPCError(RPC_WALLET_ERROR, std::string("Invalid ENS bridge response: missing ") + what + ".");
        }
        return v->get_str();
    };
    const auto get_int = [&c, &field](const char* key, const char* what) -> uint64_t {
        const json_spirit::Value* v = field(c, key);
        if (!v || v->type() != json_spirit::int_type) {
            throw JSONRPCError(RPC_WALLET_ERROR, std::string("Invalid ENS bridge response: missing ") + what + ".");
        }
        return static_cast<uint64_t>(v->get_int64());
    };

    // The text records, if the resolver sent them. They are OPTIONAL: a
    // resolver that only answers the address record is fine. The keys
    // and values are bounded so a resolver cannot make the wallet
    // allocate without limit.
    json_spirit::Object text;
    {
        const json_spirit::Value* v_text = field(obj, "text");
        if (v_text) {
            if (v_text->type() != json_spirit::obj_type) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response: bad text records.");
            }
            text = v_text->get_obj();
            if (text.size() > 64) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response: too many text records.");
            }
            for (const auto& pair : text) {
                if (pair.name_.size() > 256 || pair.value_.type() != json_spirit::str_type) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response: bad text record.");
                }
                if (pair.value_.get_str().size() > 4096) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Invalid ENS bridge response: text record too long.");
                }
            }
        }
    }

    triens::Candidate candidate;
    candidate.name = get_str("name", "name");
    candidate.address = get_str("address", "address");
    candidate.record = get_str("record", "record");
    candidate.chain_id = get_int("chainId", "chainId");
    candidate.coin_type = static_cast<uint32_t>(get_int("coinType", "coinType"));
    candidate.block_number = get_str("blockNumber", "blockNumber");
    candidate.block_hash = get_str("blockHash", "blockHash");

    std::string error_msg;
    if (!triens::ValidateCandidate(candidate, *canonical, nullptr, &error_msg, EncodePayload)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error_msg);
    }
    Resolution out;
    out.candidate = candidate;
    out.text = text;
    return out;
}

triens::Candidate ResolveName(const std::string& name)
{
    return ResolveNameWithText(name).candidate;
}

// The forward-resolve used by the reverse verbs: the address a name
// resolves to, or an empty string when the lookup fails.
std::string ForwardResolveTo(const std::string& name)
{
    try {
        return ResolveName(name).address;
    } catch (const std::exception&) {
        return std::string();
    }
}

json_spirit::Object CandidateToObject(const triens::Candidate& c)
{
    json_spirit::Object obj;
    obj.push_back(json_spirit::Pair("name", c.name));
    obj.push_back(json_spirit::Pair("address", c.address));
    obj.push_back(json_spirit::Pair("record", c.record));
    obj.push_back(json_spirit::Pair("chainId", static_cast<int64_t>(c.chain_id)));
    obj.push_back(json_spirit::Pair("coinType", static_cast<int64_t>(c.coin_type)));
    obj.push_back(json_spirit::Pair("blockNumber", c.block_number));
    obj.push_back(json_spirit::Pair("blockHash", c.block_hash));
    return obj;
}

} // namespace

triens::Candidate ResolveEnsName(const std::string& name)
{
    return ResolveName(name);
}

json_spirit::Value resolveens(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw std::runtime_error(
        "resolveens <name>\n"
        "Resolves an ENS name to a Triangles address.\n"
        "The name must be a canonical ENS name (for example alice.eth).\n"
        "Resolution starts on Ethereum Mainnet; the record must be for TRI (coin type 2223)\n"
        "and must decode to exactly the address that is returned.");

    const triens::Candidate c = ResolveName(params[0].get_str());
    return json_spirit::Value(CandidateToObject(c));
}

json_spirit::Value getensrecord(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() < 1 || params.size() > 2)
        throw std::runtime_error(
        "getensrecord <name> [key]\n"
        "Returns the text records of an ENS name.\n"
        "Without a key, the whole map is returned.");

    // The text records come from the resolver. The name is still
    // resolved and validated first, so a malformed name is refused
    // before any resolver query.
    const Resolution resolution = ResolveNameWithText(params[0].get_str());
    const triens::Candidate& c = resolution.candidate;
    const json_spirit::Object& text = resolution.text;

    // The text records the resolver returned. A resolver that does not
    // supply them has none, and that is reported as an empty map - not
    // as a fabricated value.
    const std::string& wanted = params.size() == 2 ? params[1].get_str() : std::string();

    json_spirit::Object obj;
    obj.push_back(json_spirit::Pair("name", c.name));
    if (params.size() == 2) {
        // A single key: the value, or an empty string when the name has
        // no such record.
        std::string value;
        for (const auto& pair : text) {
            if (pair.name_ == wanted) {
                value = pair.value_.get_str();
                break;
            }
        }
        obj.push_back(json_spirit::Pair("key", wanted));
        obj.push_back(json_spirit::Pair("value", value));
    } else {
        json_spirit::Object records;
        for (const auto& pair : text) {
            records.push_back(json_spirit::Pair(pair.name_, pair.value_.get_str()));
        }
        obj.push_back(json_spirit::Pair("text", json_spirit::Value(records)));
    }
    return json_spirit::Value(obj);
}

json_spirit::Value validatename(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw std::runtime_error(
        "validatename <name>\n"
        "Returns the canonical form of an ENS name and whether it resolves.\n"
        "This never spends and never signs.");

    const std::string input = params[0].get_str();
    const auto canonical = triens::CanonicalName(input);
    json_spirit::Object obj;
    if (!canonical) {
        obj.push_back(json_spirit::Pair("name", input));
        obj.push_back(json_spirit::Pair("canonical", false));
        obj.push_back(json_spirit::Pair("resolves", false));
        return json_spirit::Value(obj);
    }
    obj.push_back(json_spirit::Pair("name", *canonical));
    obj.push_back(json_spirit::Pair("canonical", true));
    try {
        const triens::Candidate c = ResolveName(input);
        obj.push_back(json_spirit::Pair("resolves", true));
        obj.push_back(json_spirit::Pair("address", c.address));
    } catch (const std::exception&) {
        obj.push_back(json_spirit::Pair("resolves", false));
    }
    return json_spirit::Value(obj);
}

json_spirit::Value lookupens(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() != 1)
        throw std::runtime_error(
        "lookupens <address>\n"
        "Returns the ENS name this wallet holds for an address.\n"
        "Only addresses this wallet HOLDS can be looked up; the refusal happens\n"
        "locally, before any resolver query. The stored name is forward-checked\n"
        "before it is returned.");

    if (!pwalletMain) {
        throw JSONRPCError(RPC_WALLET_ERROR, "No wallet is loaded.");
    }
    const std::string address = params[0].get_str();

    triens::ReverseMatch match;
    std::string error;
    if (!triens::LookupName(*pwalletMain, address, ForwardResolveTo, &match, &error)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error);
    }
    json_spirit::Object obj;
    obj.push_back(json_spirit::Pair("address", match.address));
    obj.push_back(json_spirit::Pair("name", match.name));
    obj.push_back(json_spirit::Pair("forwardChecked", true));
    return json_spirit::Value(obj);
}

json_spirit::Value setensname(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() != 2)
        throw std::runtime_error(
        "setensname <address> <name>\n"
        "Stores this wallet's own ENS name for an address it holds.\n"
        "The name must resolve to that address before it is stored.");

    if (!pwalletMain) {
        throw JSONRPCError(RPC_WALLET_ERROR, "No wallet is loaded.");
    }
    const std::string address = params[0].get_str();
    const std::string name = params[1].get_str();

    std::string error;
    if (!triens::SetName(*pwalletMain, address, name, ForwardResolveTo, &error)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, error);
    }
    json_spirit::Object obj;
    obj.push_back(json_spirit::Pair("address", address));
    obj.push_back(json_spirit::Pair("name", triens::CanonicalName(name).value_or(name)));
    return json_spirit::Value(obj);
}

json_spirit::Value listensnames(const json_spirit::Array& params, bool fHelp)
{
    if (fHelp || params.size() != 0)
        throw std::runtime_error(
        "listensnames\n"
        "Lists this wallet's own ENS name records.");

    if (!pwalletMain) {
        throw JSONRPCError(RPC_WALLET_ERROR, "No wallet is loaded.");
    }
    json_spirit::Array out;
    for (const auto& entry : triens::ListNames(*pwalletMain)) {
        json_spirit::Object item;
        item.push_back(json_spirit::Pair("address", entry.first));
        item.push_back(json_spirit::Pair("name", entry.second));
        out.push_back(json_spirit::Value(item));
    }
    return json_spirit::Value(out);
}
