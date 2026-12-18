#include "updatepolicy.h"

#include <QCryptographicHash>
#include <QJsonValue>
#include <QSysInfo>

namespace update {

QString Version::canonical() const
{
    QStringList s;
    for (quint64 p : parts)
        s << QString::number(p);
    return s.join('.');
}

bool Version::operator<(const Version &o) const
{
    const int n = qMin(parts.size(), o.parts.size());
    for (int i = 0; i < n; ++i) {
        if (parts[i] != o.parts[i])
            return parts[i] < o.parts[i];
    }
    return parts.size() < o.parts.size();
}

int componentsForProduct(const QString &product)
{
    return product == QStringLiteral("triangles_v5") ? 4 : 3;
}

bool parseVersion(int components, const QString &value, Version &out, QString *err)
{
    const QStringList parts = value.split('.');
    if (parts.size() != components) {
        if (err) *err = QStringLiteral("noncanonical version");
        return false;
    }
    Version v;
    for (const QString &p : parts) {
        if (p.isEmpty() || p.size() > 9) {
            if (err) *err = QStringLiteral("noncanonical version");
            return false;
        }
        for (QChar c : p) {
            if (c < '0' || c > '9') {
                if (err) *err = QStringLiteral("noncanonical version");
                return false;
            }
        }
        if (p.size() > 1 && p.startsWith('0')) {
            if (err) *err = QStringLiteral("noncanonical version");
            return false;
        }
        bool ok = false;
        const quint64 n = p.toULongLong(&ok);
        if (!ok) {
            if (err) *err = QStringLiteral("noncanonical version");
            return false;
        }
        v.parts.append(n);
    }
    out = v;
    return true;
}

QString sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

bool isHex64(const QString &value)
{
    if (value.size() != 64)
        return false;
    for (QChar c : value) {
        const ushort u = c.unicode();
        const bool digit = (u >= '0' && u <= '9');
        const bool lower = (u >= 'a' && u <= 'f');
        const bool upper = (u >= 'A' && u <= 'F');
        if (!digit && !lower && !upper)
            return false;
    }
    return true;
}

bool parseCustom(const QJsonObject &obj, TargetCustom &out, QString *err)
{
    static const QStringList fields = {
        QStringLiteral("schema"), QStringLiteral("product"), QStringLiteral("channel"),
        QStringLiteral("version"), QStringLiteral("platform"), QStringLiteral("package")
    };
    if (obj.size() != fields.size()) {
        if (err) *err = QStringLiteral("unsupported schema");
        return false;
    }
    for (const QString &f : fields) {
        if (!obj.contains(f)) {
            if (err) *err = QStringLiteral("unsupported schema");
            return false;
        }
    }
    const QJsonValue schemaVal = obj.value(QStringLiteral("schema"));
    if (!schemaVal.isDouble()) {
        if (err) *err = QStringLiteral("unsupported schema");
        return false;
    }
    const double d = schemaVal.toDouble();
    if (d != 1.0) {
        if (err) *err = QStringLiteral("unsupported schema");
        return false;
    }
    for (const QString &f : fields) {
        if (f == QStringLiteral("schema"))
            continue;
        if (!obj.value(f).isString()) {
            if (err) *err = QStringLiteral("unsupported schema");
            return false;
        }
    }
    TargetCustom c;
    c.schema = 1;
    c.product = obj.value(QStringLiteral("product")).toString();
    c.channel = obj.value(QStringLiteral("channel")).toString();
    c.version = obj.value(QStringLiteral("version")).toString();
    c.platform = obj.value(QStringLiteral("platform")).toString();
    c.package = obj.value(QStringLiteral("package")).toString();
    out = c;
    return true;
}

bool checkTargetMetadata(const LocalPolicy &local, const TargetCustom &custom,
                         quint64 length, const QString &sha256, QString *err)
{
    if (local.channel != QStringLiteral("stable")) {
        if (err) *err = QStringLiteral("unsupported channel");
        return false;
    }
    if (custom.schema != 1) {
        if (err) *err = QStringLiteral("unsupported schema");
        return false;
    }
    if (custom.product != local.product || custom.channel != local.channel ||
        custom.platform != local.platform || custom.package != local.package) {
        if (err) *err = QStringLiteral("incompatible target");
        return false;
    }
    const int components = componentsForProduct(local.product);
    Version candidate, installed, highWater;
    if (!parseVersion(components, custom.version, candidate, err) ||
        !parseVersion(components, local.installed, installed, err) ||
        !parseVersion(components, local.highWater, highWater, err))
        return false;
    if (!(installed < candidate)) {
        if (err) *err = QStringLiteral("not newer");
        return false;
    }
    if (candidate < highWater) {
        if (err) *err = QStringLiteral("below high-water");
        return false;
    }
    if (length == 0 || length > (quint64)512 * 1024 * 1024) {
        if (err) *err = QStringLiteral("incorrect length");
        return false;
    }
    if (!isHex64(sha256)) {
        if (err) *err = QStringLiteral("invalid digest");
        return false;
    }
    return true;
}

bool checkPayloadIntegrity(quint64 length, const QString &sha256,
                           const QByteArray &payload, QString *err)
{
    if (length == 0 || length != (quint64)payload.size()) {
        if (err) *err = QStringLiteral("incorrect length");
        return false;
    }
    if (!isHex64(sha256)) {
        if (err) *err = QStringLiteral("invalid digest");
        return false;
    }
    if (sha256Hex(payload) != sha256.toLower()) {
        if (err) *err = QStringLiteral("hash mismatch");
        return false;
    }
    return true;
}

QString currentPlatform()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows-x64");
#elif defined(Q_OS_MACOS)
    return QSysInfo::currentCpuArchitecture().contains(QStringLiteral("arm"))
        ? QStringLiteral("macos-arm64")
        : QStringLiteral("macos-x64");
#else
    return QStringLiteral("linux-x64");
#endif
}

} // namespace update
