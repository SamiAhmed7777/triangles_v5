// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_ENS_BRIDGE_H
#define TRIANGLES_ENS_BRIDGE_H

#include "ens_resolver.h"

#include <optional>
#include <string>

namespace triens {

// Run one bounded desktop bridge request with a cleared child environment
// (only TRI_ENS_RPC_URL), a 15s deadline and a 4096-byte output cap.
bool RunBridge(const std::string& request, std::string& response, std::string& error);

// Parse a bridge reply and validate the candidate against the shared rules.
std::optional<Candidate> ParseAndValidateReply(const std::string& response,
                                               const std::string& requestedName,
                                               const Candidate* previous,
                                               std::string& error);

} // namespace triens

#endif // TRIANGLES_ENS_BRIDGE_H
