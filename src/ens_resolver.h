// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
#ifndef TRIANGLES_ENS_RESOLVER_H
#define TRIANGLES_ENS_RESOLVER_H

#include "ens_record.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/sha.h>

namespace triens {

constexpr uint64_t kEthChainId = 1;
constexpr uint32_t kTriCoinType = 2223;

struct Candidate {
    std::string name;
    std::string address;
    std::string record;
    uint64_t chainId = 0;
    uint32_t coinType = 0;
    std::string blockNumber;
    std::string blockHash;
};

inline std::optional<std::string> CanonicalName(std::string_view input)
{
    if (input.size() > 253) return std::nullopt;
    std::string name(input);
    for (char& c : name) {
        if (c < 0x20 || c > 0x7e) return std::nullopt;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (name.empty() || name.back() != 'h' || name.size() < 5 || name.compare(name.size() - 4, 4, ".eth") != 0)
        return std::nullopt;
    std::size_t start = 0;
    std::size_t labels = 0;
    while (start <= name.size()) {
        std::size_t dot = name.find('.', start);
        if (dot == std::string::npos) dot = name.size();
        const std::size_t len = dot - start;
        if (len == 0 || len > 63) return std::nullopt;
        const std::string_view label(name.data() + start, len);
        if (label.front() == '-' || label.back() == '-' || label.compare(0, 4, "xn--") == 0)
            return std::nullopt;
        for (char c : label) {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return std::nullopt;
        }
        ++labels;
        if (dot == name.size()) break;
        start = dot + 1;
    }
    if (labels < 2) return std::nullopt;
    return name;
}

inline bool ValidBlockNumber(const std::string& n)
{
    static constexpr char kMax[] = "115792089237316195423570985008687907853269984665640564039457584007913129639935";
    if (n.empty() || n.size() > 78) return false;
    if (n.size() > 1 && n[0] == '0') return false;
    for (char c : n) if (c < '0' || c > '9') return false;
    return n.size() < 78 || n <= kMax;
}

inline bool LowerHex(std::string_view s)
{
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

inline std::string Base58Check(const Base58Payload& payload)
{
    std::array<unsigned char, 25> bytes{};
    std::copy(payload.begin(), payload.end(), bytes.begin());
    std::array<unsigned char, 32> first{}, second{};
    SHA256(bytes.data(), 21, first.data());
    SHA256(first.data(), 32, second.data());
    bytes[21] = second[0]; bytes[22] = second[1]; bytes[23] = second[2]; bytes[24] = second[3];
    static constexpr char kAlphabet[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    std::vector<unsigned char> digits;
    for (unsigned char b : bytes) {
        unsigned int carry = b;
        for (unsigned char& d : digits) {
            carry += static_cast<unsigned int>(d) << 8;
            d = static_cast<unsigned char>(carry % 58);
            carry /= 58;
        }
        while (carry) { digits.push_back(static_cast<unsigned char>(carry % 58)); carry /= 58; }
    }
    std::string out;
    for (std::size_t i = digits.size(); i > 0; --i) out.push_back(kAlphabet[digits[i - 1]]);
    for (unsigned char b : bytes) {
        if (b != 0) break;
        out.push_back(kAlphabet[0]);
    }
    return out;
}

inline bool ValidateCandidate(const Candidate& c, std::string_view requestedName,
                              const Candidate* previous, std::string* error)
{
    auto fail = [&](const char* msg) { if (error) *error = msg; return false; };
    const auto canonical = CanonicalName(requestedName);
    if (!canonical) return fail("Not a valid ENS name.");
    if (std::string(requestedName) != *canonical) return fail("Requested ENS name is not canonical.");
    if (c.name != *canonical) return fail("The resolver returned a different name.");
    if (c.chainId != kEthChainId) return fail("ENS resolution must start on Ethereum Mainnet.");
    if (c.coinType != kTriCoinType) return fail("That ENS record is not for TRI.");
    if (!ValidBlockNumber(c.blockNumber)) return fail("The resolver returned an invalid block number.");
    if (c.blockHash.size() != 66 || c.blockHash.compare(0, 2, "0x") != 0 ||
        !LowerHex(std::string_view(c.blockHash).substr(2)) ||
        c.blockHash.compare(2, 64, std::string(64, '0')) == 0)
        return fail("The resolver returned an invalid block hash.");
    if (c.record.size() < 2 || c.record.compare(0, 2, "0x") != 0 ||
        !LowerHex(std::string_view(c.record).substr(2)))
        return fail("The ENS record is not a valid TRI address.");
    const auto payload = ParseRecord(c.record, false);
    if (!payload) return fail("The ENS record is not a valid TRI address.");
    if (Base58Check(*payload) != c.address) return fail("ENS record and displayed TRI address differ");
    if (c.address.size() < 26 || c.address.size() > 35) return fail("The resolver returned an invalid TRI address.");
    if (previous) {
        if (previous->name != c.name || previous->address != c.address || previous->record != c.record)
            return fail("The ENS record changed. Look up again and confirm.");
        if (previous->blockNumber.size() > c.blockNumber.size() ||
            (previous->blockNumber.size() == c.blockNumber.size() && previous->blockNumber > c.blockNumber))
            return fail("The ENS record went backwards. Look up again and confirm.");
        if (previous->blockNumber == c.blockNumber && previous->blockHash != c.blockHash)
            return fail("The ENS block changed. Look up again and confirm.");
    }
    return true;
}

} // namespace triens

#endif // TRIANGLES_ENS_RESOLVER_H
