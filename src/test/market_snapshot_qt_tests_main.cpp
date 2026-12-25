// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#include "qt/market_snapshot_qt.h"
#include <cstdlib>
#include <iostream>

using namespace tri_market;
#define CHECK(condition) do { if (!(condition)) { std::cerr << "Failed: " << #condition << '\n'; return EXIT_FAILURE; } } while (false)

int main()
{
    constexpr int64_t now = 1800000000;
    const QByteArray json = R"({"version":"TRI-MARKET/1","network":"mainnet","asOf":1800000000,"quotes":{"BTC":{"price":"0.00000001","source":"reference","tradeCount":0},"ETH":{"price":"0.000035710000000001","source":"reported-settlement","tradeCount":2}}})";
    Snapshot parsed;
    CHECK(parseSnapshot(json, "mainnet", now, parsed));
    CHECK(parsed.quotes.at("BTC").price == "0.00000001");
    CHECK(parsed.quotes.count("USDT") == 0);
    CHECK(parsed.quotes.at("ETH").price == "0.000035710000000001");
    CHECK(!parseSnapshot(json, "mainnet", 0, parsed));
    CHECK(!parseSnapshot(json, "mainnet", maxSafeInteger + 1, parsed));
    QByteArray extra = json;
    extra.replace("{\"version\"", "{\"extra\":true,\"version\"");
    CHECK(!parseSnapshot(extra, "mainnet", now, parsed));
    extra = json;
    extra.replace("{\"price\"", "{\"extra\":true,\"price\"");
    CHECK(!parseSnapshot(extra, "mainnet", now, parsed));
    CHECK(parseSnapshot(json, "mainnet", now + 3601, parsed));
    CHECK(status(parsed, "mainnet", now + 3601) == Status::Stale);
    CHECK(!parseSnapshot(json, "testnet", now, parsed));
    CHECK(!parseSnapshot(json, "mainnet", now - 61, parsed));
    CHECK(!parseSnapshot(QByteArray(maxSnapshotBytes + 1, ' '), "mainnet", now, parsed));
    CHECK(!parseSnapshot("[]", "mainnet", now, parsed));
    CHECK(!parseSnapshot("{", "mainnet", now, parsed));
    for (auto bad : {"0.00000001", "null", "\"01\"", "\"0\"", "\"1e-8\""}) {
        QByteArray invalid = json;
        invalid.replace("\"0.00000001\"", bad);
        CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    }
    QByteArray invalid = json;
    invalid.replace("1800000000", "1800000000.5");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    invalid = json;
    invalid.replace("\"tradeCount\":2", "\"tradeCount\":1000001");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    invalid = json;
    invalid.replace("\"tradeCount\":2", "\"tradeCount\":0");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    invalid = json;
    invalid.replace("\"reference\"", "\"verified\"");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));

    // The same raw bytes must not be interpreted differently by the Qt
    // importer and the Rust wallet's integer/duplicate-field checks.
    for (const auto* token : {"1800000000.0", "1.8e9", "1800000000.00000001"}) {
        invalid = json;
        invalid.replace("1800000000", token);
        CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    }
    invalid = json;
    invalid.replace("\"tradeCount\":2", "\"tradeCount\":3,\"tradeCount\":2");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    invalid = json;
    invalid.replace("\"asOf\":1800000000", "\"asOf\":1,\"as\\u004ff\":1800000000");
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    invalid = json;
    invalid.append(QByteArray("\0junk", 5));
    CHECK(!parseSnapshot(invalid, "mainnet", now, parsed));
    CHECK(parsed.quotes.at("BTC").price == "0.00000001");
    std::cout << "Market snapshot Qt import validation passed\n";
}
