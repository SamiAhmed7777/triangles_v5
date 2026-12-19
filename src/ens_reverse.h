// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_ENS_REVERSE_H
#define TRIANGLES_ENS_REVERSE_H

#include "ens_resolver.h"

#include <optional>
#include <string>

namespace triens {

// Two-stage wallet-local reverse decision.
// Stage 1: held-address gate. This MUST run before any resolver callback.
// Stage 2: resolve the stored canonical name and validate the returned
// candidate against the shared ENS rules, then require it to match the
// queried address. The callback is never invoked when the address is not held.
template <typename ResolveFn>
std::optional<std::string> ReverseLookup(bool held, const std::string& storedName,
                                          const std::string& queriedAddress,
                                          ResolveFn resolve, std::string* error = nullptr)
{
    auto fail = [&](const char* msg) { if (error) *error = msg; return std::nullopt; };
    if (!held) return fail("That address is not held by this wallet.");
    const auto canonical = CanonicalName(storedName);
    if (!canonical) return fail("Not a valid ENS name.");
    if (storedName != *canonical) return fail("Stored ENS name is not canonical.");
    if (queriedAddress.size() < 26 || queriedAddress.size() > 35 || queriedAddress[0] != 'T')
        return fail("The queried address is not a canonical TRI address.");
    const auto candidate = resolve(storedName);
    if (!candidate) return fail("The stored ENS name could not be resolved.");
    if (!ValidateCandidate(*candidate, storedName, nullptr, error))
        return std::nullopt;
    if (candidate->address != queriedAddress)
        return fail("The stored ENS name no longer resolves to that address.");
    return storedName;
}

} // namespace triens

#endif // TRIANGLES_ENS_REVERSE_H
