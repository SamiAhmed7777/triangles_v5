// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#include "market_snapshot_json.h"
#include <cstdlib>
#include <iostream>

using namespace tri_market;
#define CHECK(condition) do { if (!(condition)) { std::cerr << "Failed: " << #condition << '\n'; return EXIT_FAILURE; } } while (false)

int main()
{
    CHECK(validPrice("0.000000000000000001"));
    CHECK(validPrice("999999999999999999.999999999999999999"));
    CHECK(validPrice("123.4500"));
    for (auto bad : {"", "01", "00.1", "0", "0.000", ".1", "1.", "-1", "1e-8", " 1", "1\n", "1.2.3", "1000000000000000000", "0.0000000000000000001"})
        CHECK(!validPrice(bad));
    constexpr int64_t now = 1797750000;
    Snapshot s{"TRI-MARKET/1", "mainnet", now,
        {{"BTC", {"0.00000001", "reference", 0}},
         {"USDT", {"0.125000", "reported-settlement", 3}}}};
    CHECK(status(s, "mainnet", now) == Status::Fresh);
    CHECK(status(s, "testnet", now) == Status::Invalid);
    CHECK(status(s, "mainnet", now + 3600) == Status::Fresh);
    CHECK(status(s, "mainnet", now + 3601) == Status::Stale);
    CHECK(status(s, "mainnet", now - 60) == Status::Fresh);
    CHECK(status(s, "mainnet", now - 61) == Status::Invalid);
    CHECK(status(s, "mainnet", -1) == Status::Invalid);
    CHECK(status(s, "mainnet", maxSafeInteger + 1) == Status::Invalid);
    s.quotes["BTC"].tradeCount = 1;
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    s.quotes["BTC"].tradeCount = 0;
    s.quotes["USDT"].tradeCount = 1000000;
    CHECK(status(s, "mainnet", now) == Status::Fresh);
    s.quotes["USDT"].tradeCount = 1000001;
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    s.quotes["USDT"].tradeCount = 0;
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    s.quotes["USDT"] = {"1.5", "verified", 2};
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    s.quotes.clear();
    CHECK(status(s, "mainnet", now) == Status::Fresh);
    s.quotes["USD"] = {"1", "reference", 0};
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    s.quotes.clear();
    s.version = "TRI-MARKET/2";
    CHECK(status(s, "mainnet", now) == Status::Invalid);
    // Exact synthetic fixture used by TRI7's shared parser test. Do not
    // silently coerce decimal/exponent tokens to integer fields or accept
    // duplicate decoded keys (including escaped spellings).
    const std::string fixture = R"({"version":"TRI-MARKET/1","network":"mainnet","asOf":1800000000,"quotes":{"BTC":{"price":"0.00000001","source":"reference","tradeCount":0},"ETH":{"price":"0.000035710000000001","source":"reported-settlement","tradeCount":2}}})";
    constexpr int64_t fixtureNow = 1800000000;
    Snapshot imported;
    CHECK(parseSnapshotJson(fixture, "mainnet", fixtureNow, imported));
    CHECK(imported.quotes.at("BTC").price == "0.00000001");
    CHECK(imported.quotes.at("ETH").price == "0.000035710000000001");
    CHECK(imported.quotes.count("USDT") == 0);
    CHECK(status(imported, "mainnet", fixtureNow + 3601) == Status::Stale);
    CHECK(!parseSnapshotJson(fixture, "testnet", fixtureNow, imported));
    const auto replaced = [&](std::string_view from, std::string_view to) {
        std::string copy = fixture;
        copy.replace(copy.find(from), from.size(), to);
        return copy;
    };
    for (const auto& invalid : {
        replaced("1800000000", "1800000000.0"),
        replaced("1800000000", "1.8e9"),
        replaced("1800000000", "1800000000.00000001"),
        replaced("\"asOf\":1800000000", "\"asOf\":1,\"asOf\":1800000000"),
        replaced("\"asOf\":1800000000", "\"asOf\":1,\"as\\u004ff\":1800000000"),
        replaced("\"tradeCount\":0", "\"tradeCount\":0.0"),
        replaced("\"tradeCount\":0", "\"tradeCount\":-0"),
        replaced("\"tradeCount\":2", "\"tradeCount\":3,\"tradeCount\":2"),
        replaced("\"price\":\"0.00000001\"", "\"price\":\"99\",\"price\":\"0.00000001\""),
        std::string("\xef\xbb\xbf") + fixture,
        fixture + " trailing",
        fixture + std::string("\0junk", 5)
    }) {
        CHECK(!parseSnapshotJson(invalid, "mainnet", fixtureNow, imported));
        CHECK(imported.quotes.at("BTC").price == "0.00000001");
    }
    std::cout << "Market snapshot validation passed\n";
}
