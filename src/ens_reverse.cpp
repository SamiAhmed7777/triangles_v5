// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's ENS reverse-record rules and the resolver bridge.
#include "ens_reverse.h"

#include "base58.h"
#include "util.h"
#include "wallet.h"

#include <algorithm>

namespace triens {

namespace {

// The base58 address of a destination.
std::string DestinationToString(const CTxDestination& dest)
{
    return CTrianglesAddress(dest).ToString();
}

} // namespace

bool WalletHoldsAddress(const CWallet& wallet, const std::string& address)
{
    if (address.empty()) return false;
    CTrianglesAddress parsed;
    if (!parsed.SetString(address)) return false;
    if (!parsed.IsValid()) return false;
    // IsMine covers the wallet's keys AND its keypool: a keypool entry
    // has a real key row and has not been handed out, so it is a real
    // wallet address. An address that is merely in the address book is
    // NOT held.
    return ::IsMine(wallet, parsed.Get());
}

std::optional<std::string> StoredName(const CWallet& wallet, const std::string& address)
{
    for (const auto& entry : wallet.mapAddressBook) {
        if (DestinationToString(entry.first) != address) continue;
        // A plain label is not an ENS name, so it is not a reverse record.
        if (!CanonicalName(entry.second)) return std::nullopt;
        return entry.second;
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>> ListNames(const CWallet& wallet)
{
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& entry : wallet.mapAddressBook) {
        if (!CanonicalName(entry.second)) continue;
        out.emplace_back(DestinationToString(entry.first), entry.second);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool SetNameChecked(CWallet& wallet, const std::string& address, const std::string& canonical_name,
                    const std::string& resolved, std::string* error)
{
    const auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };

    // One name, one address. Storing the same name against a second
    // address would make the reverse lookup ambiguous: which of the two
    // is the name's owner? The store is keyed by address, so nothing
    // upstream would catch it.
    for (const auto& entry : wallet.mapAddressBook) {
        if (entry.second == canonical_name && DestinationToString(entry.first) != address) {
            return fail("That ENS name is already stored for " + DestinationToString(entry.first) + ".");
        }
    }

    // Forward-check BEFORE storing.
    if (resolved.empty()) return fail("Could not resolve that ENS name.");
    if (resolved != address) return fail("That ENS name does not resolve to that address.");

    // The store is the wallet's address book: the label of an address is
    // the name. Legacy-compatible, address-keyed, no new row type.
    CTrianglesAddress dest;
    if (!dest.SetString(address)) return fail("That address is not a valid Triangles address.");
    if (!wallet.SetAddressBookName(dest.Get(), canonical_name)) {
        return fail("Could not store the ENS name.");
    }
    return true;
}

bool LookupNameChecked(const CWallet& wallet, const std::string& address,
                       const std::string& resolved, ReverseMatch* out, std::string* error)
{
    const auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    const auto name = StoredName(wallet, address);
    if (!name) return fail("This wallet holds no ENS name for that address.");
    if (resolved.empty()) return fail("Could not verify the stored ENS name.");
    if (resolved != address) return fail("The stored ENS name no longer resolves to that address.");
    if (out) *out = ReverseMatch{address, *name};
    return true;
}

} // namespace triens
