// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#ifndef TRI_MARKET_SNAPSHOT_QT_H
#define TRI_MARKET_SNAPSHOT_QT_H
#include "market_snapshot.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <cmath>
#include <utility>

namespace tri_market {
constexpr int maxSnapshotBytes = 4096;

inline bool readInteger(const QJsonValue& value, int64_t& output)
{
    if (!value.isDouble())
        return false;
    const double n = value.toDouble();
    if (!std::isfinite(n) || n < 0 || n > static_cast<double>(maxSafeInteger)
        || std::floor(n) != n)
        return false;
    output = static_cast<int64_t>(n);
    return true;
}

// All fields in a snapshot are claims by its producer, not chain evidence.
inline bool parseSnapshot(const QByteArray& bytes, std::string_view network,
                          int64_t now, Snapshot& output)
{
    if (bytes.size() > maxSnapshotBytes || bytes.isEmpty())
        return false;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonObject root = document.object();
    if (root.size() != 4 || !root.value("version").isString() || !root.value("network").isString()
        || !root.value("quotes").isObject())
        return false;
    Snapshot candidate;
    candidate.version = root.value("version").toString().toStdString();
    candidate.network = root.value("network").toString().toStdString();
    if (!readInteger(root.value("asOf"), candidate.asOf))
        return false;
    const QJsonObject quotes = root.value("quotes").toObject();
    for (auto it = quotes.constBegin(); it != quotes.constEnd(); ++it) {
        if (!it.value().isObject())
            return false;
        const QJsonObject fields = it.value().toObject();
        if (fields.size() != 3 || !fields.value("price").isString() || !fields.value("source").isString())
            return false;
        Quote quote;
        quote.price = fields.value("price").toString().toStdString();
        quote.source = fields.value("source").toString().toStdString();
        if (!readInteger(fields.value("tradeCount"), quote.tradeCount))
            return false;
        candidate.quotes.emplace(it.key().toStdString(), quote);
    }
    if (status(candidate, network, now) == Status::Invalid)
        return false;
    output = std::move(candidate);
    return true;
}
} // namespace tri_market
#endif
