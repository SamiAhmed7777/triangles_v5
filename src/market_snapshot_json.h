// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#ifndef TRI_MARKET_SNAPSHOT_JSON_H
#define TRI_MARKET_SNAPSHOT_JSON_H

#include "market_snapshot.h"
#include "json/nlohmann_json.hpp"
#include <set>
#include <utility>
#include <vector>

namespace tri_market {
constexpr int maxSnapshotBytes = 4096;

inline bool readSnapshotInteger(const nlohmann::json& value, int64_t& output)
{
    // Use the JSON number's type, not a rounded double. An integer field
    // must have an unsigned integer token (as the Rust importer requires
    // for tradeCount); decimal/exponent tokens and negative zero are refused.
    if (!value.is_number_unsigned())
        return false;
    const auto n = value.get<uint64_t>();
    if (n > static_cast<uint64_t>(maxSafeInteger))
        return false;
    output = static_cast<int64_t>(n);
    return true;
}

// All fields are producer claims, not chain evidence. Parse the exact input
// once; duplicate decoded property names must not silently replace values.
inline bool parseSnapshotJson(std::string_view bytes, std::string_view network,
                              int64_t now, Snapshot& output)
{
    if (bytes.empty() || bytes.size() > maxSnapshotBytes || bytes.find('\0') != bytes.npos
        || bytes.substr(0, 3) == "\xef\xbb\xbf")
        return false;
    using Json = nlohmann::json;
    std::vector<std::set<std::string>> objectKeys;
    bool duplicate = false;
    const auto root = Json::parse(bytes.begin(), bytes.end(),
        [&](int, Json::parse_event_t event, Json& value) {
            switch (event) {
            case Json::parse_event_t::object_start:
                objectKeys.emplace_back();
                break;
            case Json::parse_event_t::key:
                if (!objectKeys.back().insert(value.get<std::string>()).second)
                    duplicate = true;
                break;
            case Json::parse_event_t::object_end:
                objectKeys.pop_back();
                break;
            default:
                break;
            }
            return true;
        }, false);
    if (root.is_discarded() || duplicate || !root.is_object() || root.size() != 4
        || !root.contains("version") || !root.at("version").is_string()
        || !root.contains("network") || !root.at("network").is_string()
        || !root.contains("asOf") || !root.contains("quotes") || !root.at("quotes").is_object())
        return false;

    Snapshot candidate;
    candidate.version = root.at("version").get<std::string>();
    candidate.network = root.at("network").get<std::string>();
    if (!readSnapshotInteger(root.at("asOf"), candidate.asOf))
        return false;
    const auto& quotes = root.at("quotes");
    for (auto it = quotes.begin(); it != quotes.end(); ++it) {
        const auto& fields = it.value();
        if (!fields.is_object() || fields.size() != 3
            || !fields.contains("price") || !fields.at("price").is_string()
            || !fields.contains("source") || !fields.at("source").is_string()
            || !fields.contains("tradeCount"))
            return false;
        Quote quote;
        quote.price = fields.at("price").get<std::string>();
        quote.source = fields.at("source").get<std::string>();
        if (!readSnapshotInteger(fields.at("tradeCount"), quote.tradeCount))
            return false;
        candidate.quotes.emplace(it.key(), std::move(quote));
    }
    if (status(candidate, network, now) == Status::Invalid)
        return false;
    output = std::move(candidate);
    return true;
}
} // namespace tri_market
#endif
