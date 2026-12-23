// Real disposable Windows processes exercise the same inherited-handle
// shutdown transport intended for a detached updater. No wallet binaries,
// installers, real wallet files, trust roots, or network are used here.
#include "windows_shutdown_handoff.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QElapsedTimer>
#include <cstdio>

using namespace update;

static int receiver(const QStringList& args)
{
    if (args.size() != 8)
        return 2;
    HANDLE parent = nullptr, pipe = nullptr, ready = nullptr;
    ShutdownNonce nonce{};
    if (!decodeShutdownReceiver(args[2].toStdString(), args[3].toStdString(),
                                args[4].toStdString(), args[5].toStdString(),
                                parent, pipe, ready, nonce))
        return 2;
    const QString scenario = args[7];
    if (scenario == "wrong-nonce")
        nonce[0] ^= 1;
    const auto expectedImage = scenario == "wrong-image"
        ? (QCoreApplication::applicationFilePath() + ".absent").toStdWString()
        : QCoreApplication::applicationFilePath().toStdWString();
    const bool ok = waitForVerifiedShutdown(parent, pipe, ready, expectedImage, nonce,
                                             scenario == "timeout" ? 200 : 10000);
    QFile report(args[6]);
    if (!report.open(QIODevice::WriteOnly))
        return 2;
    const QByteArray result = ok ? QByteArrayLiteral("accepted") : QByteArrayLiteral("refused");
    if (report.write(result) != result.size() || !report.flush())
        return 2;
    report.close();
    return 0;
}

static int sender(const QStringList& args)
{
    if (args.size() != 4)
        return 2;
    const QString scenario = args[2];
    WindowsShutdownHandoff handoff;
    if (!handoff.launchReceiver(QCoreApplication::applicationFilePath().toStdWString(),
                                 {args[3].toStdWString(), scenario.toStdWString()}))
        return 3;
    if (scenario == "wrong-image")
        return 2;
    if (scenario == "no-receipt")
        return handoff.finish(false) ? 2 : 0;
    if (!handoff.finish(true))
        return 2;
    if (handoff.finish(true))
        return 2; // a receipt must be one-shot
    if (scenario == "timeout")
        QThread::msleep(1000);
    return scenario == "bad-exit" ? 7 : 0;
}

static bool runScenario(const QString& name, bool permitted, int expectedExit)
{
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return false;
    // A deliberate space in the path tests safe argv quoting without a shell.
    const QString reportPath = tmp.filePath("shutdown result.txt");
    QProcess parent;
    parent.start(QCoreApplication::applicationFilePath(), {"--simulate-parent", name, reportPath});
    if (!parent.waitForStarted(5000) || !parent.waitForFinished(12000)
        || parent.exitStatus() != QProcess::NormalExit || parent.exitCode() != expectedExit)
        return false;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 12000) {
        QFile report(reportPath);
        if (report.open(QIODevice::ReadOnly)) {
            const QByteArray result = report.readAll();
            if (result == "accepted" || result == "refused")
                return (result == "accepted") == permitted;
        }
        QThread::msleep(20);
    }
    return false;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() > 1 && args[1] == "--update-shutdown-receiver")
        return receiver(args);
    if (args.size() > 1 && args[1] == "--simulate-parent")
        return sender(args);

    int failures = 0;
    const auto run = [&](const QString& name, bool allowed, int exitCode) {
        const bool passed = runScenario(name, allowed, exitCode);
        std::printf("%s: %s\n", qPrintable(name), passed ? "PASS" : "FAIL");
        failures += passed ? 0 : 1;
    };
    run("clean", true, 0);
    run("no-receipt", false, 0);
    run("bad-exit", false, 7);
    run("wrong-nonce", false, 0);
    run("wrong-image", false, 3);
    run("timeout", false, 0);
    return failures == 0 ? 0 : 1;
}
