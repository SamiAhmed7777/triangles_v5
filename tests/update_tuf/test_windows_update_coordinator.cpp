// Real Windows process handoff, application-directory switch and relaunch.
// Disposable fixture only. No production wallet data or private keys.
#include "windows_update_coordinator.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
using namespace update;
static QByteArray read(const QString& p) {
    QFile f(p); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static bool write(const QString& p,const QByteArray& bytes) {
    QFile f(p); return f.open(QIODevice::WriteOnly|QIODevice::Truncate)
        && f.write(bytes)==bytes.size() && f.flush();
}
static ManagedFile entry(const QString& relative,const QByteArray& bytes) {
    return {relative,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()),
            static_cast<quint64>(bytes.size())};
}
static ManagedDirectoryPlan planFor(const QString& root,const QString& scenario,const QByteArray& fixture) {
    ManagedDirectoryPlan p;
    p.installedDirectory=root+"/app"; p.stagedDirectory=root+"/stage";
    p.nonce=QString(64,'b'); p.protectedDataDirectories=QStringList{root+"/data"};
    const QByteArray next=scenario=="bad-image" ? QByteArray("not an executable") : fixture;
    p.installedInventory={entry("triangles-qt.exe",fixture),entry("edition.txt","old")};
    p.stagedInventory={entry("triangles-qt.exe",next),entry("edition.txt","new")};
    return p;
}
static int receiver(const QStringList& args) {
    if (args.size()!=8) return 2;
    HANDLE parent=nullptr,pipe=nullptr,ready=nullptr;
    ShutdownNonce receipt{};
    if (!decodeShutdownReceiver(args[2].toStdString(),args[3].toStdString(),args[4].toStdString(),
                                args[5].toStdString(),parent,pipe,ready,receipt)) return 2;
    const auto root=args[6], scenario=args[7];
    const auto plan=planFor(root,scenario,read(QCoreApplication::applicationFilePath()));
    QString error;
    const auto result=runManagedWindowsUpdate(plan,parent,pipe,ready,receipt,
        {"--restarted",root,scenario},10000,scenario=="no-ready" ? 300 : 10000,&error);
    return write(root+"/result.txt",QByteArray::number(static_cast<int>(result))) ? 0 : 3;
}
static int sender(const QStringList& args) {
    if (args.size()!=5) return 2;
    WindowsShutdownHandoff handoff;
    if (!handoff.launchReceiver(args[2].toStdWString(),{args[3].toStdWString(),args[4].toStdWString()})) return 3;
    if (args[4]=="no-receipt") { handoff.finish(false); return 0; }
    return handoff.finish(true) ? 0 : 4;
}
static int restarted(const QStringList& args) {
    if (args.size()<4) return 2;
    const auto edition=read(QCoreApplication::applicationDirPath()+"/edition.txt");
    if (!write(args[2]+"/restarted.txt",edition)) return 3;
    if (args[3]!="no-ready") {
        for (const auto& arg:args)
            if (arg.startsWith("-tri-update-ready=") && !signalManagedUpdateReady(arg.mid(QStringLiteral("-tri-update-ready=").size()).toStdString())) return 4;
    }
    QThread::msleep(1600);
    return 0;
}
static bool scenario(const QString& name,ManagedUpdateResult expected) {
    QTemporaryDir tmp;
    if (!tmp.isValid()) return false;
    const QString root=QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(tmp.path()).canonicalFilePath()));
    const QString helper=QCoreApplication::applicationFilePath();
    const QByteArray fixture=read(helper);
    const auto plan=planFor(root,name,fixture);
    const QString app=plan.installedDirectory+"/triangles-qt.exe";
    const QString newExe=plan.stagedDirectory+"/triangles-qt.exe";
    if (fixture.isEmpty() || !QDir().mkpath(plan.installedDirectory)
        || !QDir().mkpath(plan.stagedDirectory) || !QDir().mkpath(root+"/data")
        || !QFile::copy(helper,app)
        || !(name=="bad-image" ? write(newExe,"not an executable") : QFile::copy(helper,newExe))
        || !write(plan.installedDirectory+"/edition.txt","old")
        || !write(plan.stagedDirectory+"/edition.txt","new")
        || !write(root+"/data/wallet.dat","unchanged wallet sentinel")) return false;
    QProcess senderProcess;
    senderProcess.start(app,{"--parent",helper,root,name});
    if (!senderProcess.waitForStarted(5000) || !senderProcess.waitForFinished(12000)
        || senderProcess.exitStatus()!=QProcess::NormalExit || senderProcess.exitCode()!=0)
        return false;
    QElapsedTimer timer; timer.start();
    QByteArray result;
    while (timer.elapsed()<15000) {
        result=read(root+"/result.txt");
        if (!result.isEmpty()) break;
        QThread::msleep(20);
    }
    if (result!=QByteArray::number(static_cast<int>(expected))) return false;
    WindowsManagedTransaction tx(plan);
    const bool switched=expected==ManagedUpdateResult::Installed || expected==ManagedUpdateResult::RecoveryRequired;
    const bool rolledBack=expected==ManagedUpdateResult::RolledBack;
    if (read(plan.installedDirectory+"/edition.txt")!=(switched?"new":"old")
        || read(root+"/data/wallet.dat")!="unchanged wallet sentinel") return false;
    if (switched && read(tx.backupDirectory()+"/edition.txt")!="old") return false;
    if (rolledBack && read(tx.failedDirectory()+"/edition.txt")!="new") return false;
    if (expected!=ManagedUpdateResult::Refused) {
        timer.restart();
        QByteArray relaunched;
        while (timer.elapsed()<5000) {
            relaunched=read(root+"/restarted.txt");
            if (!relaunched.isEmpty()) break;
            QThread::msleep(20);
        }
        if (relaunched!=(switched?"new":"old")) return false;
        QThread::msleep(1800); // allow the disposable exact child to exit
    } else if (QFileInfo::exists(root+"/restarted.txt")) return false;
    return true;
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const auto args=app.arguments();
    if (args.size()>1 && args[1]=="--update-shutdown-receiver") return receiver(args);
    if (args.size()>1 && args[1]=="--parent") return sender(args);
    if (args.size()>1 && args[1]=="--restarted") return restarted(args);
    int failures=0;
    for (const auto& pair : {qMakePair(QString("healthy"),ManagedUpdateResult::Installed),
                            qMakePair(QString("bad-image"),ManagedUpdateResult::RolledBack),
                            qMakePair(QString("no-ready"),ManagedUpdateResult::RecoveryRequired),
                            qMakePair(QString("no-receipt"),ManagedUpdateResult::Refused)}) {
        const bool passed=scenario(pair.first,pair.second);
        std::printf("%s: %s\n",qPrintable(pair.first),passed?"PASS":"FAIL"); failures+=passed?0:1;
    }
    return failures?1:0;
}
