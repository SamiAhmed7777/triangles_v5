// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// Wallet-local ENS reverse records (the classic's twin of tri7's
// `src/ens_reverse.rs`).
//
// WHY THIS EXISTS: the ENS reverse-record mechanism is EVM-only. The
// reverse registrars are deployed on Ethereum Mainnet and EVM L2s, and the
// reverse namespace is `<hex(evm-address)>.addr.reverse`. A TRI address has
// no EVM counterpart, so there is no ENS reverse namespace it can claim.
// (EIP-181: "Anyone can configure a name to resolve to an address,
// regardless of ownership of that address. Reverse records allow the owner
// of an address to claim a name as authoritative for that address." - the
// claim is made in the reverse registrar of the chain the address belongs
// to.)
//
// So the wallet keeps its OWN name records, in the wallet's existing
// address book (mapAddressBook), and applies the same discipline the ENS
// reverse registrar applies:
//
//   * A name record may only be stored against an address the wallet
//     HOLDS.
//   * A stored name is only ever RETURNED after it forward-resolves to
//     that same address. The ENS docs are explicit that a reverse record
//     alone is not enough: "After retrieving a name from reverse
//     resolution, you must verify it by performing a forward resolution on
//     that name to confirm it still resolves to the original address."
//
// The owner's rule falls out structurally: the set of names the wallet can
// reverse-lookup is exactly the set it stores, and it can only store a
// name against an address it holds. A caller cannot make the wallet
// reverse-lookup an address it does not hold - the refusal happens
// LOCALLY, BEFORE any resolver query, so nothing leaks.
#ifndef TRIANGLES_ENS_REVERSE_H
#define TRIANGLES_ENS_REVERSE_H

#include "ens_resolver.h"

#include <optional>
#include <string>
#include <vector>

class CWallet;

namespace triens {

// The addresses the wallet holds.
//
// A keypool address counts as HELD: its key row exists and it has not
// been handed out, so it is a real wallet address. An address that is
// merely in the ADDRESS BOOK (someone else's address we labelled) is NOT
// held.
bool WalletHoldsAddress(const CWallet& wallet, const std::string& address);

// The wallet's own name record for an address, if it has one and the
// label is a canonical ENS name.
std::optional<std::string> StoredName(const CWallet& wallet, const std::string& address);

// The wallet's own name records, sorted by address.
std::vector<std::pair<std::string, std::string>> ListNames(const CWallet& wallet);

// Store a name for an address the wallet holds.
//
// Fails when the address is not held, when the name is not canonical, when
// the name is already stored against a different held address (one name,
// one address - the store is keyed by address, so nothing upstream would
// catch the ambiguity), or when the name does not forward-resolve to that
// address.
//
// The forward check happens BEFORE the write: a name that does not
// resolve to the address it is stored against is never stored, so it can
// never be returned later.
//
// `forward_resolve` returns the address the name resolves to, or an empty
// string when the lookup fails. It is supplied by the caller so this
// module does not depend on the resolver transport.
bool SetNameChecked(CWallet& wallet, const std::string& address, const std::string& canonical_name,
                    const std::string& resolved, std::string* error);

// The result of a reverse lookup.
struct ReverseMatch {
    std::string address;
    std::string name;
};

// Reverse-lookup an address: the name the wallet holds for it.
//
// The order matters, and it is the whole point:
//
//   1. Is the address held? If NOT, refuse - and make NO resolver query,
//      so nothing about addresses the wallet does not hold ever leaves
//      the machine.
//   2. Is there a stored name for it? If not, there is nothing to return.
//   3. Forward-resolve that name and confirm it still resolves to THIS
//      address. A record that changed, or that never matched, is not
//      returned.
//
// `forward_resolve` returns the address the name resolves to, or an empty
// string when the lookup fails.
bool LookupNameChecked(const CWallet& wallet, const std::string& address,
                       const std::string& resolved, ReverseMatch* out, std::string* error);

// Store the wallet's own name for an address it holds.
//
// The forward check happens BEFORE the write: a name that does not
// resolve to the address it is stored against is never stored, so it can
// never be returned later.
//
// `forward_resolve` returns the address the name resolves to, or an empty
// string when the lookup fails.
template <typename ForwardResolve>
bool SetName(CWallet& wallet, const std::string& address, const std::string& name,
             ForwardResolve&& forward_resolve, std::string* error)
{
    const auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!WalletHoldsAddress(wallet, address)) {
        return fail("That address is not held by this wallet.");
    }
    const auto canonical = CanonicalName(name);
    if (!canonical) return fail("Not a valid ENS name.");
    const std::string resolved = forward_resolve(*canonical);
    return SetNameChecked(wallet, address, *canonical, resolved, error);
}

// Reverse-lookup an address: the name the wallet holds for it.
//
// The order matters, and it is the whole point:
//
//   1. Is the address held? If NOT, refuse - and make NO resolver query,
//      so nothing about addresses the wallet does not hold ever leaves
//      the machine.
//   2. Is there a stored name for it? If not, there is nothing to return.
//   3. Forward-resolve that name and confirm it still resolves to THIS
//      address. A record that changed, or that never matched, is not
//      returned.
//
// `forward_resolve` returns the address the name resolves to, or an empty
// string when the lookup fails.
template <typename ForwardResolve>
bool LookupName(const CWallet& wallet, const std::string& address,
                ForwardResolve&& forward_resolve, ReverseMatch* out, std::string* error)
{
    const auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!WalletHoldsAddress(wallet, address)) {
        return fail("That address is not held by this wallet.");
    }
    const auto name = StoredName(wallet, address);
    if (!name) return fail("This wallet holds no ENS name for that address.");
    const std::string resolved = forward_resolve(*name);
    return LookupNameChecked(wallet, address, resolved, out, error);
}

} // namespace triens

#endif // TRIANGLES_ENS_REVERSE_H
