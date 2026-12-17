// Standalone public-fixture tests; no daemon, dependencies, test wallet or network.
#include "ens_record.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

std::string Hex(const triens::Base58Payload& bytes)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const unsigned char byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}

void Valid(std::string record, const std::string& expected)
{
    const auto result = triens::ParseRecord(record, false);
    Require(result.has_value(), "valid record rejected");
    Require(Hex(*result) == expected, "payload differs");
    std::transform(record.begin(), record.end(), record.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    Require(triens::ParseRecord(record, false) == result, "hex casing differs");
    Require(!triens::ParseRecord(record, true), "testnet lookup accepted");
}

void Reject(std::string_view record)
{
    Require(!triens::ParseRecord(record, false), "malformed record accepted");
}

} // namespace

int main()
{
    try {
        Require(triens::coin_type == 2223, "wrong ENS coin type");
        const std::string p2pkh = "0x76a914e52ad667f06016fd1e318eb99fed679aacbe300f88ac";
        const std::string p2sh = "0xa914000102030405060708090a0b0c0d0e0f1011121387";
        Valid(p2pkh, "41e52ad667f06016fd1e318eb99fed679aacbe300f");
        Valid(p2sh, "1c000102030405060708090a0b0c0d0e0f10111213");
        Valid("0x76a9142a91c3ab2010e32be5c9076822c59aca191a189688ac",
              "412a91c3ab2010e32be5c9076822c59aca191a1896");

        // Test every possible byte value in every payload position, in both
        // supported script types. No private material is generated.
        constexpr char digits[] = "0123456789abcdef";
        for (unsigned int i = 0; i < 256; ++i) {
            std::string hash;
            for (unsigned int j = 0; j < 20; ++j) {
                unsigned int b = (i + j * 17) % 256;
                hash.push_back(digits[b >> 4]);
                hash.push_back(digits[b & 15]);
            }
            Valid("0x76a914" + hash + "88ac", "41" + hash);
            Valid("0xa914" + hash + "87", "1c" + hash);
        }

        for (const std::string& invalid : {
            std::string{}, std::string{"0x"}, p2pkh.substr(0, 51), p2pkh + "00",
            p2sh.substr(0, 46), p2sh + "0000", p2pkh.substr(2), " " + p2pkh,
            p2sh + "\n", std::string{"0x"} + std::string(40, 'a'),
            std::string{"0x0014"} + std::string(40, 'a'),
            std::string{"0x"} + std::string(5000, 'a'),
            std::string{"0x76a913"} + p2pkh.substr(8),
            std::string{"0xa915"} + p2sh.substr(6),
            p2pkh.substr(0, 50) + "ad", p2pkh.substr(0, 48) + "87ac",
            p2sh.substr(0, 46) + "88",
            std::string{"0y"} + p2pkh.substr(2),
            std::string{"0x76a914z"} + p2pkh.substr(9),
            std::string{"0x76a914ez"} + p2pkh.substr(10)
        }) Reject(invalid);
        std::string nul = p2pkh;
        nul[10] = '\0';
        Reject(nul);
        std::cout << "PASS: 515 valid payload fixtures, case variants and testnet rejections; "
                     "21 malformed records rejected\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
