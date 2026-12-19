// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The shared ENS rules for the classic wallet.
//
// This is the C++ TWIN of tri7's `src/ens_resolver.rs`. Both wallets
// implement the SAME rules and validate against the SAME vector file
// (docs/reference/ens-vectors.json in the tri7 repo, copied into this
// repo at src/test/ens-vectors.json), so the two implementations cannot
// drift: a rule enforced differently on either side fails BOTH suites.
//
// WHY THE RULES ARE WHAT THEY ARE (ENS spec: EIP-181, EIP-2304, ENSIP-11,
// ENSIP-19):
//
//  * A forward record is bytes in the chain's NATIVE format. For TRI that
//    is the 25-byte P2PKH script `76 a9 14 <hash160> 88 ac` (or the 23-byte
//    P2SH form `a9 14 <hash160> 87`). The base58 ADDRESS is then
//    `base58(version || hash160 || checksum4)` with version 65 for P2PKH
//    and 28 for P2SH - the version byte is part of the ADDRESS, not of
//    the record.
//  * Resolution always starts on Ethereum Mainnet (chain id 1); the
//    destination chain is chosen by the SLIP-44 coin type. TRI is 2223.
//  * "Anyone can configure a name to resolve to an address, regardless of
//    ownership of that address" (EIP-181). A forward record is a LOOKUP,
//    never a proof of ownership.
//  * A reverse record alone is never enough: it must be forward-checked.
//
// The reverse direction (a name for an address the wallet holds) is
// wallet-local here - see `ens_reverse.h`.
#ifndef TRIANGLES_ENS_RESOLVER_H
#define TRIANGLES_ENS_RESOLVER_H

#include "ens_record.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

namespace triens {

// Ethereum Mainnet - resolution always starts there.
constexpr uint64_t eth_chain_id = 1;
// SLIP-0044 coin type for TRI is in ens_record.h (`triens::coin_type`,
// the registered 2223 - not the legacy wallet derivation index 2222).
// The suffixes this wallet resolves. Deliberately narrow: every suffix
// here is a promise that the resolver protocol handles it.
constexpr std::array<const char*, 1> supported_suffixes{"eth"};

struct Candidate {
    std::string name;
    std::string address;
    std::string record;
    uint64_t chain_id{0};
    uint32_t coin_type{0};
    std::string block_number;
    std::string block_hash;
};

// The canonical form of a name, or nullopt if it is not a name we
// resolve.
//
// Lowercase, ASCII, at least two labels, a supported suffix, and no label
// that is empty, over 63 chars, starts or ends with '-', is a punycode
// 'xn--' label, or holds a character outside [a-z0-9-].
inline std::optional<std::string> CanonicalName(std::string_view name)
{
    if (name.size() > 253) return std::nullopt;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) > 0x7f) return std::nullopt;
    }
    std::string lower;
    lower.reserve(name.size());
    for (const char c : name) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    std::vector<std::string_view> labels;
    size_t start = 0;
    while (true) {
        const size_t dot = lower.find('.', start);
        if (dot == std::string::npos) {
            labels.push_back(std::string_view(lower).substr(start));
            break;
        }
        labels.push_back(std::string_view(lower).substr(start, dot - start));
        start = dot + 1;
    }
    if (labels.size() < 2) return std::nullopt;

    const std::string_view& suffix = labels.back();
    bool suffix_ok = false;
    for (const char* s : supported_suffixes) {
        if (suffix == s) { suffix_ok = true; break; }
    }
    if (!suffix_ok) return std::nullopt;

    for (const std::string_view& label : labels) {
        if (label.empty() || label.size() > 63) return std::nullopt;
        if (label.front() == '-' || label.back() == '-') return std::nullopt;
        if (label.rfind("xn--", 0) == 0) return std::nullopt;
        for (const char c : label) {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            if (!ok) return std::nullopt;
        }
    }
    return lower;
}

// True when the text is a canonical ENS name - the thing sendtoaddress
// resolves. A base58 address is NOT a name and is used as-is.
inline bool LooksLikeAName(std::string_view text)
{
    // A base58 TRI address never has a dot; a name always does. That is
    // what separates "resolve this" from "use this address".
    return text.find('.') != std::string_view::npos;
}

// A canonical decimal with no leading zeros, at most 78 digits.
inline bool ValidBlockNumber(std::string_view n)
{
    if (n.empty() || n.size() > 78) return false;
    if (n.size() > 1 && n.front() == '0') return false;
    for (const char c : n) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// Lowercase hex, exactly `bytes` bytes.
//
// The BLOCK HASH is lowercase-only, but the RECORD is not: the
// pre-existing `ens_record.h` ParseRecord accepts uppercase hex (and
// its test asserts that), so the record's casing is deliberately
// permissive while the block hash's is not.
inline bool ValidBlockHash(std::string_view hash)
{
    if (hash.size() != 2 + 2 * 32) return false;
    if (hash[0] != '0' || hash[1] != 'x') return false;
    bool all_zero = true;
    for (size_t i = 2; i < hash.size(); ++i) {
        const char c = hash[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
        if (c != '0') all_zero = false;
    }
    return !all_zero;
}

// The TRI destination a record decodes to, as a base58 address, or
// nullopt.
//
// ONLY the exact P2PKH and P2SH script forms decode. A bare public key, a
// bare 20-byte Ethereum address, a testnet form, or anything else is
// refused - a mis-decoded record would send money to the wrong place.
//
// `encode` is the wallet's existing Base58Check encoder, so the address
// this produces is exactly the wallet's own.
template <typename Encode>
inline std::optional<std::string> DestinationFromRecord(std::string_view record, Encode&& encode)
{
    const auto payload = ParseRecord(record, /*testnet=*/false);
    if (!payload) return std::nullopt;
    return encode(*payload);
}

// Validate a candidate against the current rules.
//
// `previous` applies the re-check rule: a later candidate must not change
// the recipient and must not go backwards in block height. A changed
// recipient is REFUSED - the operator must look up again and confirm.
//
// `encode` produces the base58 address for a payload (the wallet's own
// encoder).
template <typename Encode>
inline bool ValidateCandidate(const Candidate& c, std::string_view name,
                               const Candidate* previous, std::string* error, Encode&& encode)
{
    const auto fail = [error](const char* msg) {
        if (error) *error = msg;
        return false;
    };

    const auto canonical = CanonicalName(name);
    if (!canonical) return fail("Not a valid ENS name.");
    if (c.name != *canonical) return fail("The resolver returned a different name.");
    if (c.chain_id != eth_chain_id) return fail("ENS resolution must start on Ethereum Mainnet.");
    if (c.coin_type != triens::coin_type) return fail("That ENS record is not for TRI.");
    if (!ValidBlockNumber(c.block_number)) return fail("The resolver returned an invalid block number.");
    if (!ValidBlockHash(c.block_hash)) return fail("The resolver returned an invalid block hash.");

    const auto decoded = DestinationFromRecord(c.record, std::forward<Encode>(encode));
    if (!decoded) return fail("The ENS record is not a valid TRI address.");
    // The record must decode to EXACTLY the address that was displayed. A
    // resolver that shows one address and records another is the exact
    // attack the record/address pairing exists to catch.
    if (*decoded != c.address) return fail("ENS record and displayed TRI address differ");

    if (previous) {
        if (previous->name != c.name || previous->address != c.address || previous->record != c.record) {
            return fail("The ENS record changed. Look up again and confirm.");
        }
        // A block number must not go backwards.
        if (previous->block_number.size() == c.block_number.size()) {
            if (previous->block_number > c.block_number) {
                return fail("The ENS record went backwards. Look up again and confirm.");
            }
        } else if (previous->block_number.size() > c.block_number.size()) {
            return fail("The ENS record went backwards. Look up again and confirm.");
        }
    }
    return true;
}

} // namespace triens

#endif // TRIANGLES_ENS_RESOLVER_H
