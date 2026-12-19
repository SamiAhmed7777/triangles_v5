// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's ENS resolver bridge - declarations.
#ifndef TRIANGLES_ENS_BRIDGE_H
#define TRIANGLES_ENS_BRIDGE_H

#include <string>

namespace triens {

// Where the resolver bridge lives and how to reach it.
struct BridgeConfig {
    // The bridge runtime (node) and the bridge script it runs.
    std::string node;
    std::string script;
    // The resolver endpoint. HTTPS only.
    std::string endpoint;
    // Empty when the configuration is usable; otherwise the reason.
    std::string error;

    // Read the configuration from the environment. The operator must set
    // TRI_ENS_NODE, TRI_ENS_BRIDGE and TRI_ENS_RPC_URL explicitly.
    static BridgeConfig Read();

    // True when the configuration can be used.
    bool Valid() const;
};

// Run the bridge with the given request and read its reply.
//
// The reply is bounded (4096 bytes), the read is bounded, and the child
// is reaped against a deadline: a bridge that prints its reply and then
// hangs must not block the wallet.
//
// Returns false with a reason in `error` on any failure.
bool RunBridge(const BridgeConfig& config, const std::string& request,
               std::string* reply, std::string* error);

} // namespace triens

#endif // TRIANGLES_ENS_BRIDGE_H
