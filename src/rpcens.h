// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's ENS RPC verbs - the shared entry points.
#ifndef TRIANGLES_RPCENS_H
#define TRIANGLES_RPCENS_H

#include "ens_resolver.h"

#include <string>

// Resolve an ENS name through the configured bridge and validate the
// reply against the current chain rules.
//
// Throws a JSON-RPC error on any failure, so callers get the same error
// behaviour the RPC verbs themselves have.
triens::Candidate ResolveEnsName(const std::string& name);

#endif // TRIANGLES_RPCENS_H
