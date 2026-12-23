// Windows native rename/transaction acceptance on disposable directories.
// No wallet binaries, funds, keys, network, or real installer execution.
#include "windows_managed_transaction.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdio>

using namespace update;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); } } while(0)
#define CHECK_OK(x) do { if (!(x)) { ++failures; std::fprintf(stderr,"FAIL %d: %s (%s)\n",__LINE__,#x,qPrintable(error)); } } while(0)

static bool write(const QString& path,const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(bytes)==bytes.size() && f.flush();
}
static QByteArray read(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll();
}
static ManagedFile entry(const QString& relative,const QByteArray& bytes) {
    return {relative,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()),
            static_cast<quint64>(bytes.size())};
}

struct Fixture {
    QTemporaryDir temp;
    QString root;
    ManagedDirectoryPlan plan;
    QString wallet;
    Fixture() {
        CHECK(temp.isValid());
        root = QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(temp.path()).canonicalFilePath()));
        plan.installedDirectory = root + "/app";
        plan.stagedDirectory = root + "/stage";
        plan.nonce = QString(64,'a');
        plan.protectedDataDirectories = QStringList{root + "/data"};
        wallet = root + "/data/wallet.dat";
        plan.installedInventory = {entry("wallet.exe","old application"),entry("lib/runtime.dll","old runtime")};
        plan.stagedInventory = {entry("wallet.exe","new application"),entry("lib/runtime.dll","new runtime"),entry("new.txt","new file")};
        CHECK(write(plan.installedDirectory+"/wallet.exe","old application"));
        CHECK(write(plan.installedDirectory+"/lib/runtime.dll","old runtime"));
        CHECK(write(plan.stagedDirectory+"/wallet.exe","new application"));
        CHECK(write(plan.stagedDirectory+"/lib/runtime.dll","new runtime"));
        CHECK(write(plan.stagedDirectory+"/new.txt","new file"));
        CHECK(write(wallet,"disposable wallet unchanged"));
    }
    void walletUnchanged() const {
        CHECK(read(wallet)=="disposable wallet unchanged");
    }
};

static void activateAndRollback()
{
    Fixture f;
    WindowsManagedTransaction tx(f.plan);
    QString error;
    CHECK_OK(tx.prepare(&error));
    CHECK_OK(tx.activatePrepared(&error));
    CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="new application");
    CHECK(read(tx.backupDirectory()+"/wallet.exe")=="old application");
    CHECK(!QFileInfo::exists(f.plan.stagedDirectory));
    f.walletUnchanged();
    CHECK_OK(tx.recoverOrRollback(&error));
    CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="old application");
    CHECK(read(tx.failedDirectory()+"/wallet.exe")=="new application");
    CHECK(!QFileInfo::exists(tx.backupDirectory()));
    CHECK_OK(tx.recoverOrRollback(&error));
    f.walletUnchanged();
}

static void confirmRetainsVerifiedOldCopy()
{
    Fixture f;
    WindowsManagedTransaction tx(f.plan);
    QString error;
    CHECK_OK(tx.prepare(&error));
    CHECK_OK(tx.activatePrepared(&error));
    CHECK_OK(tx.confirm(&error));
    CHECK_OK(tx.recoverOrRollback(&error));
    CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="new application");
    CHECK(read(tx.backupDirectory()+"/wallet.exe")=="old application");
    f.walletUnchanged();
}

static void interruptedRenameRecoversOld()
{
    Fixture f;
    WindowsManagedTransaction tx(f.plan);
    QString error;
    CHECK_OK(tx.prepare(&error));
    // Simulate interruption after the first same-volume rename but before
    // activating the staged copy or writing a later marker.
    CHECK(QDir().rename(f.plan.installedDirectory,tx.backupDirectory()));
    CHECK_OK(tx.recoverOrRollback(&error));
    CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="old application");
    CHECK(read(f.plan.stagedDirectory+"/wallet.exe")=="new application");
    f.walletUnchanged();
}

static void interruptedRollbackRecoversOld()
{
    Fixture f;
    WindowsManagedTransaction tx(f.plan);
    QString error;
    CHECK_OK(tx.prepare(&error));
    CHECK_OK(tx.activatePrepared(&error));
    CHECK(QDir().rename(f.plan.installedDirectory,tx.failedDirectory()));
    CHECK_OK(tx.recoverOrRollback(&error));
    CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="old application");
    CHECK(read(tx.failedDirectory()+"/wallet.exe")=="new application");
    f.walletUnchanged();
}

static void refusalCases()
{
    const auto verifyUnchanged = [](const Fixture& f) {
        CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="old application");
        f.walletUnchanged();
    };
    {
        Fixture f;
        CHECK(write(f.plan.installedDirectory+"/unknown-user-file.txt","keep me"));
        WindowsManagedTransaction tx(f.plan);
        CHECK(!tx.prepare());
        CHECK(read(f.plan.installedDirectory+"/unknown-user-file.txt")=="keep me");
        verifyUnchanged(f);
    }
    {
        Fixture f;
        CHECK(write(f.plan.stagedDirectory+"/unexpected.txt","unexpected"));
        WindowsManagedTransaction tx(f.plan);
        CHECK(!tx.prepare());
        verifyUnchanged(f);
    }
    {
        Fixture f;
        CHECK(write(f.plan.installedDirectory+"/customdata/wallet.dat","keep custom wallet"));
        f.plan.protectedDataDirectories.append(f.plan.installedDirectory+"/customdata");
        WindowsManagedTransaction tx(f.plan);
        CHECK(!tx.prepare());
        CHECK(read(f.plan.installedDirectory+"/customdata/wallet.dat")=="keep custom wallet");
        verifyUnchanged(f);
    }
    {
        Fixture f;
        CHECK(write(f.plan.stagedDirectory+"/wallet.exe","tampered"));
        WindowsManagedTransaction tx(f.plan);
        CHECK(!tx.prepare());
        verifyUnchanged(f);
    }
    {
        Fixture f;
        WindowsManagedTransaction tx(f.plan);
        CHECK(write(tx.backupDirectory()+"/collision.txt","do not overwrite"));
        CHECK(!tx.prepare());
        CHECK(read(tx.backupDirectory()+"/collision.txt")=="do not overwrite");
        verifyUnchanged(f);
    }
    {
        Fixture f;
        WindowsManagedTransaction tx(f.plan);
        CHECK(!tx.recoverOrRollback()); // no durable prepared record
        verifyUnchanged(f);
    }
    {
        Fixture f;
        WindowsManagedTransaction tx(f.plan);
        QString error;
        CHECK_OK(tx.prepare(&error));
        CHECK_OK(tx.activatePrepared(&error));
        // Never roll back using a copy that no longer matches its trusted inventory.
        CHECK(write(tx.backupDirectory()+"/wallet.exe","bad old backup"));
        CHECK(!tx.recoverOrRollback());
        CHECK(read(f.plan.installedDirectory+"/wallet.exe")=="new application");
        CHECK(read(tx.backupDirectory()+"/wallet.exe")=="bad old backup");
        f.walletUnchanged();
    }
}

int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    activateAndRollback();
    confirmRetainsVerifiedOldCopy();
    interruptedRenameRecoversOld();
    interruptedRollbackRecoversOld();
    refusalCases();
    std::printf("managed transaction acceptance: %d failures\n",failures);
    return failures == 0 ? 0 : 1;
}
