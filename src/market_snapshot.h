// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#ifndef TRI_MARKET_SNAPSHOT_H
#define TRI_MARKET_SNAPSHOT_H

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace tri_market {
constexpr int64_t maxSafeInteger = 9007199254740991LL;
constexpr int64_t maxTradeCount = 1000000;
constexpr int64_t maxAgeSeconds = 3600;
constexpr int64_t futureToleranceSeconds = 60;

struct Quote {
    std::string price;
    std::string source;
    int64_t tradeCount = 0;
};

struct Snapshot {
    std::string version;
    std::string network;
    int64_t asOf = 0;
    std::map<std::string, Quote> quotes;
};

enum class Status { Invalid, Fresh, Stale };

inline bool validPrice(std::string_view price)
{
    if (price.empty() || price.size() > 37)
        return false;
    const auto dot = price.find('.');
    const auto whole = dot == price.npos ? price.size() : dot;
    if (whole == 0 || whole > 18 || (whole > 1 && price.front() == '0'))
        return false;
    if (dot != price.npos && (price.size() - dot - 1 == 0 || price.size() - dot - 1 > 18))
        return false;
    bool positive = false;
    for (size_t i = 0; i < price.size(); ++i) {
        if (i == dot)
            continue;
        if (price[i] < '0' || price[i] > '9')
            return false;
        positive |= price[i] != '0';
    }
    return positive;
}

inline bool validQuote(const Quote& quote)
{
    if (!validPrice(quote.price) || quote.tradeCount < 0 || quote.tradeCount > maxTradeCount)
        return false;
    return (quote.source == "reference" && quote.tradeCount == 0)
        || (quote.source == "reported-settlement" && quote.tradeCount > 0);
}

inline Status status(const Snapshot& snapshot, std::string_view network, int64_t now)
{
    if (snapshot.version != "TRI-MARKET/1"
        || (network != "mainnet" && network != "testnet")
        || snapshot.network != network
        || now <= 0 || now > maxSafeInteger
        || snapshot.asOf <= 0 || snapshot.asOf > maxSafeInteger
        || snapshot.asOf - now > futureToleranceSeconds)
        return Status::Invalid;
    for (const auto& item : snapshot.quotes) {
        if ((item.first != "BTC" && item.first != "ETH" && item.first != "USDT")
            || !validQuote(item.second))
            return Status::Invalid;
    }
    return now - snapshot.asOf > maxAgeSeconds ? Status::Stale : Status::Fresh;
}
} // namespace tri_market
#endif
