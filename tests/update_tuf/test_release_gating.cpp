// Transport-policy negative control: this target deliberately does NOT define
// TRIANGLES_UPDATE_INSECURE_TESTING. It must behave as a production build.
#include "updateclient.h"

#include <QCoreApplication>
#include <QString>

#include <cstdio>

using namespace update;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    int failures = 0;
    int checks = 0;
    const auto check = [&](bool condition) {
        ++checks;
        if (!condition)
            ++failures;
    };

    check(!UpdateManager::allowInsecureUpdateConfig());
    QString err;
    check(UpdateManager::repositorySchemeAllowed(
        QStringLiteral("https://updates.example.invalid/metadata/"),
        QStringLiteral("https://updates.example.invalid/targets/"), false, &err));
    check(!UpdateManager::repositorySchemeAllowed(
        QStringLiteral("file:///tmp/synthetic-metadata/"),
        QStringLiteral("file:///tmp/synthetic-targets/"),
        UpdateManager::allowInsecureUpdateConfig(), &err));

    const QString v = QStringLiteral("6.2.6.9");
    check(checkPackageTargetName("windows-x64", "nsis", v,
        "Cryptographic-Triangles-6.2.6.9-win-x64-setup.exe", false, &err));
    check(checkPackageTargetName("linux-x64", "deb", v,
        "cryptographic-triangles_6.2.6.9_amd64.deb", false, &err));
    check(checkPackageTargetName("macos-arm64", "dmg", v,
        "Cryptographic-Triangles-v6.2.6.9-macos-arm64.dmg", false, &err));
    check(!checkPackageTargetName("windows-x64", "nsis", v,
        "Cryptographic-Triangles-6.2.6.9-win-x64-setup.exe:payload", false, &err));
    check(!checkPackageTargetName("windows-x64", "nsis", v,
        "Cryptographic-Triangles-6.2.6.8-win-x64-setup.exe", false, &err));
    check(!checkPackageTargetName("windows-x64", "package", v,
        "triangles_v5-6.2.6.9-windows-x64-package.bin", false, &err));
    check(!checkPackageTargetName("macos-x64", "dmg", v,
        "Cryptographic-Triangles-v6.2.6.9-macos-arm64.dmg", false, &err));
    check(productionPackageForPlatform("linux-arm64").isEmpty());

    // Merely defining QT_DEBUG must not alter the explicit opt-in policy.
#if defined(QT_DEBUG)
    std::printf("QT_DEBUG is defined; policy must remain production-strict\n");
#endif
    std::printf("release gating: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
