// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_RPCENS_H
#define TRIANGLES_RPCENS_H

#include "json/json_compat.h"
#include "ens_resolver.h"

namespace triens {
std::optional<Candidate> ResolveNameCandidate(const std::string& canonicalName,
                                              bool recheck, std::string& error);
}

json_spirit::Value resolveens(const json_spirit::Array& params, bool fHelp);
json_spirit::Value getensrecord(const json_spirit::Array& params, bool fHelp);
json_spirit::Value validatename(const json_spirit::Array& params, bool fHelp);
json_spirit::Value lookupens(const json_spirit::Array& params, bool fHelp);
json_spirit::Value setensname(const json_spirit::Array& params, bool fHelp);
json_spirit::Value listensnames(const json_spirit::Array& params, bool fHelp);

#endif // TRIANGLES_RPCENS_H
