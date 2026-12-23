#ifndef TRIANGLES_UPDATE_POLICY_H
#define TRIANGLES_UPDATE_POLICY_H

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QtGlobal>

namespace update {

/// Upper bound for a single update payload, in bytes.
///
/// This is the SAME bound the native `tri-update-verifier` helper enforces on
/// `--length` (MAX_TARGET_BYTES there) and the same bound the Rust twin
/// (tri7, MAX_TARGET_BYTES) applies. It is declared once here so the client
/// and the policy code cannot drift apart.
constexpr quint64 kMaxTargetBytes = (quint64)512 * 1024 * 1024;

struct Version {
    QVector<quint64> parts;
    QString canonical() const;
    bool operator==(const Version &o) const { return parts == o.parts; }
    bool operator<(const Version &o) const;
    bool operator>(const Version &o) const { return o < *this; }
    bool operator<=(const Version &o) const { return !(o < *this); }
    bool operator>=(const Version &o) const { return !(*this < o); }
};

int componentsForProduct(const QString &product);
bool parseVersion(int components, const QString &value, Version &out, QString *err = nullptr);
QString sha256Hex(const QByteArray &data);
bool isHex64(const QString &value);

struct TargetCustom {
    int schema = 0;
    QString product;
    QString channel;
    QString version;
    QString platform;
    QString package;
};

bool parseCustom(const QJsonObject &obj, TargetCustom &out, QString *err = nullptr);

struct LocalPolicy {
    QString product;
    QString channel;
    QString platform;
    QString package;
    QString installed;
    QString highWater;
};

/// Post-authentication target policy (mirrors tests/update_policy and
/// UPDATE-SECURITY.md). Returns false with *err set on any refusal.
bool checkTargetMetadata(const LocalPolicy &local, const TargetCustom &custom,
                         quint64 length, const QString &sha256, QString *err = nullptr);
bool checkPayloadIntegrity(quint64 length, const QString &sha256,
                           const QByteArray &payload, QString *err = nullptr);
QString currentPlatform();
/// Release packaging is a local allowlist; an authenticated generic target
/// is not a production installer. Synthetic targets require explicit test opt-in.
QString productionPackageForPlatform(const QString &platform);
bool checkPackageTargetName(const QString &platform, const QString &package,
                            const QString &version, const QString &target,
                            bool allowSyntheticFixture, QString *err = nullptr);

} // namespace update

#endif // TRIANGLES_UPDATE_POLICY_H
