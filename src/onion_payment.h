// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_ONION_PAYMENT_H
#define TRIANGLES_ONION_PAYMENT_H

#include "base58.h"

#include <string>

namespace onionpayment {

// Opt-in receiving address advertisement: only an explicitly configured,
// existing mainnet P2PKH address is accepted. Testnet, P2SH, malformed or
// non-canonical values are refused without touching the wallet or network.
inline bool ParseConfiguredAddress(const std::string& value, bool testnet, std::string* out)
{
    if (testnet || value.empty() || !out) return false;
    CTrianglesAddress addr(value);
    CKeyID keyID;
    if (!addr.IsValid() || addr.ToString() != value || !addr.GetKeyID(keyID)) return false;
    *out = value;
    return true;
}

// A walletaddr response is accepted only from an authenticated outbound peer
// whose address is the exact requested v3 onion host (no substring matches,
// no inbound peers).
inline bool IsExactOutboundOnionPeer(bool inbound, const std::string& peerHost,
                                     const std::string& requestedHost, bool validOnion)
{
    return !inbound && validOnion && !requestedHost.empty() && peerHost == requestedHost;
}

} // namespace onionpayment

#endif // TRIANGLES_ONION_PAYMENT_H
