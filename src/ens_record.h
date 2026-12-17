// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_ENS_RECORD_H
#define TRIANGLES_ENS_RECORD_H

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace triens {

// SLIP-0044 / EIP-2304: use TRI's registered 2223, not the legacy wallet
// derivation index 2222. Only mainnet P2PKH and P2SH are supported.
constexpr unsigned int coin_type = 2223;
using Base58Payload = std::array<unsigned char, 21>;

inline int HexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Convert an exact, raw EIP-2304 hex script from an ENS-aware resolver to
// the payload of a TRI mainnet Base58Check address. The caller must pass
// the actual wallet network; no testnet conversion or fallback is allowed.
// This is NOT an ENS lookup, a proof of ownership, or permission to send.
// The GUI must still use the wallet's existing EncodeBase58Check, validate
// the resulting address and ask the user to confirm the full address.
inline std::optional<Base58Payload> ParseRecord(std::string_view record, bool testnet)
{
    if (testnet || (record.size() != 52 && record.size() != 48) ||
        record[0] != '0' || (record[1] != 'x' && record[1] != 'X')) {
        return std::nullopt;
    }

    const std::size_t script_size = (record.size() - 2) / 2;
    std::array<unsigned char, 25> script{};
    for (std::size_t i = 0; i < script_size; ++i) {
        const int hi = HexNibble(record[2 + 2 * i]);
        const int lo = HexNibble(record[3 + 2 * i]);
        if (hi < 0 || lo < 0) return std::nullopt;
        script[i] = static_cast<unsigned char>((hi << 4) | lo);
    }

    Base58Payload result{};
    std::size_t hash_offset;
    if (script_size == 25 && script[0] == 0x76 && script[1] == 0xa9 &&
        script[2] == 0x14 && script[23] == 0x88 && script[24] == 0xac) {
        result[0] = 65; // CTrianglesAddress::PUBKEY_ADDRESS
        hash_offset = 3;
    } else if (script_size == 23 && script[0] == 0xa9 && script[1] == 0x14 &&
               script[22] == 0x87) {
        result[0] = 28; // CTrianglesAddress::SCRIPT_ADDRESS
        hash_offset = 2;
    } else {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < 20; ++i) result[i + 1] = script[hash_offset + i];
    return result;
}

} // namespace triens

#endif // TRIANGLES_ENS_RECORD_H
