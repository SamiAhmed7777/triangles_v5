// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#include "market_snapshot.h"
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
    std::cout << "Market snapshot validation passed\n";
}
