// Copyright (c) 2026 Cryptographic Triangles developers
// Distributed under the MIT/X11 software license.
#ifndef TRI_MARKET_SNAPSHOT_QT_H
#define TRI_MARKET_SNAPSHOT_QT_H

#include "market_snapshot_json.h"
#include <QByteArray>

namespace tri_market {
inline bool parseSnapshot(const QByteArray& bytes, std::string_view network,
                          int64_t now, Snapshot& output)
{
    return parseSnapshotJson(std::string_view(bytes.constData(), bytes.size()),
                             network, now, output);
}
} // namespace tri_market
#endif
