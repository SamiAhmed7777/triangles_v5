/*
 * W.J. van der Laan 2011-2012
 */
#include "trianglesgui.h"
#include "clientmodel.h"
#include "walletmodel.h"
#include "optionsmodel.h"
#include "guiutil.h"
#include "guiconstants.h"

#include "introdialog.h"
#include "init.h"
#ifdef _WIN32
#include "update/windows_shutdown_handoff.h"
#endif
#include "ui_interface.h"
#include "qtipcserver.h"

#include <QApplication>
#include <QMessageBox>
#include <QTextCodec>
#include <QLocale>
#include <QTranslator>
#include <QSplashScreen>
#include <QLibraryInfo>
#include <QTimer>

#if defined(TRIANGLES_NEED_QT_PLUGINS) && !defined(_TRIANGLES_QT_PLUGINS_INCLUDED)
#define _TRIANGLES_QT_PLUGINS_INCLUDED
#define __INSURE__
#include <QtPlugin>
Q_IMPORT_PLUGIN(qcncodecs)
Q_IMPORT_PLUGIN(qjpcodecs)
Q_IMPORT_PLUGIN(qtwcodecs)
Q_IMPORT_PLUGIN(qkrcodecs)
Q_IMPORT_PLUGIN(qtaccessiblewidgets)
#endif

// Need a global reference for the notifications to find the GUI
static TrianglesGUI *guiref;
static QSplashScreen *splashref;

static void ThreadSafeMessageBox(const std::string& message, const std::string& caption, int style)
{
    // Message from network thread
    if(guiref)
    {
        bool modal = (style & CClientUIInterface::MODAL);
        // in case of modal message, use blocking connection to wait for user to click OK
        QMetaObject::invokeMethod(guiref, "error",
                                   modal ? GUIUtil::blockingGUIThreadConnection() : Qt::QueuedConnection,
                                   Q_ARG(QString, QString::fromStdString(caption)),
                                   Q_ARG(QString, QString::fromStdString(message)),
                                   Q_ARG(bool, modal));
    }
    else
    {
        printf("%s: %s\n", caption.c_str(), message.c_str());
        fprintf(stderr, "%s: %s\n", caption.c_str(), message.c_str());
    }
}

static bool ThreadSafeAskFee(int64_t nFeeRequired, const std::string& strCaption)
{
    if(!guiref)
        return false;
    if(nFeeRequired < MIN_TX_FEE || nFeeRequired <= nTransactionFee || fDaemon)
        return true;
    bool payFee = false;

    QMetaObject::invokeMethod(guiref, "askFee", GUIUtil::blockingGUIThreadConnection(),
                               Q_ARG(qint64, nFeeRequired),
                               Q_ARG(bool*, &payFee));

    return payFee;
}

static void ThreadSafeHandleURI(const std::string& strURI)
{
    if(!guiref)
        return;

    QMetaObject::invokeMethod(guiref, "handleURI", GUIUtil::blockingGUIThreadConnection(),
                               Q_ARG(QString, QString::fromStdString(strURI)));
}

static void InitMessage(const std::string &message)
{
    if(splashref)
    {
        splashref->showMessage(QString::fromStdString(message), Qt::AlignBottom|Qt::AlignHCenter, QColor("#E22104"));
        QApplication::instance()->processEvents();
    }
}

static void QueueShutdown()
{
    QMetaObject::invokeMethod(QCoreApplication::instance(), "quit", Qt::QueuedConnection);
}

/*
   Translate string to current locale using Qt.
 */
static std::string Translate(const char* psz)
{
    return QCoreApplication::translate("Triangles-core", psz).toStdString();
}

/* Handle runaway exceptions. Shows a message box with the problem and quits the program.
 */
static void handleRunawayException(std::exception *e)
{
    PrintExceptionContinue(e, "Runaway exception");
    QMessageBox::critical(0, "Runaway exception", TrianglesGUI::tr("A fatal error occurred. Triangles can no longer continue safely and will quit.") + QString("\n\n") + QString::fromStdString(strMiscWarning));
    exit(1);
}

#ifndef TRIANGLES_QT_TEST
int main(int argc, char *argv[])
{
    // Do this early as we don't want to bother initializing if we are just calling IPC
    ipcScanRelay(argc, argv);

#if QT_VERSION < 0x050000
    // Internal string conversion is all UTF-8
    QTextCodec::setCodecForTr(QTextCodec::codecForName("UTF-8"));
    QTextCodec::setCodecForCStrings(QTextCodec::codecForTr());
#endif

    Q_INIT_RESOURCE(triangles);
    QApplication app(argc, argv);

    // Install global event filter that makes sure that long tooltips can be word-wrapped
    app.installEventFilter(new GUIUtil::ToolTipToRichTextFilter(TOOLTIP_WRAP_THRESHOLD, &app));

    // Command-line options take precedence:
    ParseParameters(argc, argv);

    // Application identification (must be set before IntroDialog uses QSettings)
    app.setOrganizationName("Triangles");
    //XXX app.setOrganizationDomain("");
    if(GetBoolArg("-testnet")) // Separate UI settings for testnet
        app.setApplicationName("Triangles-Qt-testnet");
    else
        app.setApplicationName("Triangles-Qt");

    // Show data directory selection dialog on first run (unless -datadir was passed)
    if (!IntroDialog::pickDataDirectory())
        return 0;

    // ... then triangles.conf:
    if (!std::filesystem::is_directory(GetDataDir(false)))
    {
        // This message can not be translated, as translation is not initialized yet
        // (which not yet possible because lang=XX can be overridden in triangles.conf in the data directory)
        QMessageBox::critical(0, "Triangles",
                              QString("Error: Specified data directory \"%1\" does not exist.").arg(QString::fromStdString(mapArgs["-datadir"])));
        return 1;
    }
    ReadConfigFile(mapArgs, mapMultiArgs);

    // ... then GUI settings:
    OptionsModel optionsModel;

    // Get desired locale (e.g. "de_DE") from command line or use system locale
    QString lang_territory = QString::fromStdString(GetArg("-lang", QLocale::system().name().toStdString()));
    QString lang = lang_territory;
    // Convert to "de" only by truncating "_DE"
    lang.truncate(lang_territory.lastIndexOf('_'));

    QTranslator qtTranslatorBase, qtTranslator, translatorBase, translator;
    // Load language files for configured locale:
    // - First load the translator for the base language, without territory
    // - Then load the more specific locale translator

    // Load e.g. qt_de.qm
    if (qtTranslatorBase.load("qt_" + lang, QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(&qtTranslatorBase);

    // Load e.g. qt_de_DE.qm
    if (qtTranslator.load("qt_" + lang_territory, QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(&qtTranslator);

    // Load e.g. triangles_de.qm (shortcut "de" needs to be defined in triangles.qrc)
    if (translatorBase.load(lang, ":/translations/"))
        app.installTranslator(&translatorBase);

    // Load e.g. triangles_de_DE.qm (shortcut "de_DE" needs to be defined in triangles.qrc)
    if (translator.load(lang_territory, ":/translations/"))
        app.installTranslator(&translator);

    // Subscribe to global signals from core
    uiInterface.ThreadSafeMessageBox.connect(ThreadSafeMessageBox);
    uiInterface.ThreadSafeAskFee.connect(ThreadSafeAskFee);
    uiInterface.ThreadSafeHandleURI.connect(ThreadSafeHandleURI);
    uiInterface.InitMessage.connect(InitMessage);
    uiInterface.QueueShutdown.connect(QueueShutdown);
    uiInterface.Translate.connect(Translate);

    // Show help message immediately after parsing command-line options (for "-lang") and setting locale,
    // but before showing splash screen.
    if (mapArgs.count("-?") || mapArgs.count("--help"))
    {
        GUIUtil::HelpMessageBox help;
        help.showOrPrint();
        return 1;
    }

    // Startup-only edition artwork. Keep the wallet header/icon unchanged.
    // Bound the high-resolution source to a normal desktop splash width.
    QSplashScreen splash(QPixmap(":/images/splash").scaledToWidth(720, Qt::SmoothTransformation), 0);
    if (GetBoolArg("-splash", true) && !GetBoolArg("-min"))
    {
        splash.show();
        splashref = &splash;
    }

    app.processEvents();

    app.setQuitOnLastWindowClosed(false);

    // Auto-resume an interrupted reindex (for example a bootstrap block-file
    // import cut short by closing the wallet): the REINDEX_INCOMPLETE marker
    // means the derived chain database is partial, so rebuild it again instead
    // of failing startup with "Restart with -reindex".
    if (!GetBoolArg("-reindex", false) &&
        std::filesystem::exists(GetDataDir() / "REINDEX_INCOMPLETE"))
    {
        mapArgs["-reindex"] = "1";
    }

    try
    {
        // Regenerate startup link, to fix links to old versions
        if (GUIUtil::GetStartOnSystemStartup())
            GUIUtil::SetStartOnSystemStartup(true);

        InitMessage(_("Preparing interface..."));
        TrianglesGUI window;
        guiref = &window;
        if(AppInit2())
        {
            {
                // Put this in a block, so that the Model objects are cleaned up before
                // calling Shutdown().

                ClientModel clientModel(&optionsModel);
                WalletModel walletModel(pwalletMain.get(), &optionsModel);

                window.setClientModel(&clientModel);
                window.setWalletModel(&walletModel);

                // If -min option passed, start window minimized.
                if(GetBoolArg("-min"))
                {
                    window.showMinimized();
                }
                else
                {
                    window.show();
                }

                if (splashref)
                    splash.finish(&window);

                // Place this here as guiref has to be defined if we don't want to lose URIs
                ipcInit(argc, argv);
#ifdef _WIN32
                // The detached, authenticated update coordinator gives the
                // exact new process an inherited readiness event. Signal it
                // only after wallet/core initialization and the normal GUI
                // enters its event loop; ordinary launches have no handle.
                const auto updateReady = GetArg("-tri-update-ready", std::string());
                if (!updateReady.empty()) {
                    QTimer::singleShot(0, &app, [updateReady]() {
                        if (!ShutdownRequested())
                            update::signalManagedUpdateReady(updateReady);
                    });
                }
#endif

                app.exec();

                window.hide();
                window.setClientModel(0);
                window.setWalletModel(0);
                window.setMessageModel(0);
                guiref = 0;
            }
            // Shutdown the core and its threads, but don't exit Triangles-Qt here
            #ifdef _WIN32
            if (update::classicWindowsUpdateHandoff().isArmed())
                RequireUpdateShutdownDurability();
            #endif
            Shutdown(NULL);
        }
        else
        {
            return 1;
        }
    } catch (std::exception& e) {
        handleRunawayException(&e);
    } catch (...) {
        handleRunawayException(NULL);
    }
#ifdef _WIN32
    // This is the normal Qt return path, after model destruction, core
    // shutdown and the wallet window scope. A watchdog never reaches here.
    // There is no armed session until a separately reviewed installer
    // prepares one; ordinary launches and closes have no side effects.
    auto& updateHandoff = update::classicWindowsUpdateHandoff();
    if (updateHandoff.isArmed()) {
        if (!updateHandoff.finish(ShutdownCompletedNormally()))
            MarkShutdownFailure();
    }
#endif
    // A failed database flush is not a successful process exit. An updater
    // must never interpret a shutdown failure as permission to install.
    return ShutdownExitCode();
}
#endif // TRIANGLES_QT_TEST
