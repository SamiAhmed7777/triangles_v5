/*
 * Qt5 Triangles GUI.
 *
 * W.J. van der Laan 2011-2012
 * The Bitcoin developers 2011-2012
 * The Triangles Team 2014-2015 
 */
#include "trianglesgui.h"
#include "ui_mainwindow.h"
#include "transactiontablemodel.h"
#include "addressbookpage.h"
#include "messagepage.h"
#include "sendcoinsdialog.h"

#include "dialog_move_handler.h"
#include "optionsdialog.h"
#include "aboutdialog.h"

#include "signmessagepage.h"
#include "verifymessagepage.h"
#include "clientmodel.h"
#include "walletmodel.h"
#include "messagemodel.h"
#include "editaddressdialog.h"

#include "optionsmodel.h"
#include "transactiondescdialog.h"
#include "addresstablemodel.h"
#include "transactionview.h"
#include "overviewpage.h"
#include "trianglesunits.h"
#include "guiconstants.h"
#include "askpassphrasedialog.h"
#include "hdseeddialog.h"
#include "outlinedlabel.h"
#include "notificator.h"
#include "guiutil.h"
#include "rpcconsole.h"
#include "ui_interface.h"
#include "main.h"
#include "init.h"
#include "util.h"
//#include "message_box_dialog.h"
#include "wallet.h"
#include "tor/tor_embedded.h"
#include "tor/onion_v3.h"
#include "i2p/i2p_embedded.h"

#ifdef Q_OS_MAC
#include "macdockiconhandler.h"
#endif

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QMainWindow>
#include <QMenuBar>
#include <QMenu>
#include <QIcon>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QToolBar>
#include <QStatusBar>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QStackedWidget>
#include <QDateTime>
#include <QMovie>
#include <QFileDialog>
#include <QStandardPaths>
#include <QTimer>
#include <QClipboard>
#include <QToolTip>
#include <QDragEnterEvent>
#if QT_VERSION < 0x050000
#include <QUrl>
#endif
#include <QMimeData>
#include <QStyle>
#include <QStyleFactory>
#include <QTextStream>
#include <QTextDocument>
#include <QSettings>
#include <QGuiApplication>
#include <QListWidget>
#include <QPainter>
#include <QScreen>
//#include <QSound>
#include <QSizeGrip>

#include <iostream>
#include <atomic>
#include <memory>
extern std::unique_ptr<CWallet> pwalletMain;
extern int64_t nLastCoinStakeSearchInterval;
extern unsigned int nTargetSpacing;
double GetPoSKernelPS();
const QString TrianglesGUI::DEFAULT_WALLET = "~Default";

TrianglesGUI::TrianglesGUI(bool fIsTestnet, QWidget *parent):
    QMainWindow(parent),
    ui(new Ui::MainWindow),
    clientModel(0),
    walletModel(0),
    messageModel(0),
    encryptWalletAction(0),
    changePassphraseAction(0),
    unlockWalletAction(0),
    unlockWalletStakingAction(0),
    lockWalletAction(0),
    aboutQtAction(0),
    trayIcon(0),
    notificator(0),
    rpcConsole(0),
    prevBlocks(0),
    walletTransactionSyncing(false),
    walletTransactionSyncPending(0)
{

    ui->setupUi(this);
    setWindowFlags(Qt::CustomizeWindowHint | Qt::FramelessWindowHint | Qt::Window);

    ui->wCaption->installEventFilter(new DialogMoveHandler(this));

    this->setStyleSheet(".TrianglesGUI \
                        QToolTip \
                        {\
                             color: #e32105;\
                             border: 1px solid #3d0e04;\
                             background-color: #000;\
                             /*padding: 10px 10px;*/\
                             border-radius: 3px;\
                             /*opacity: 200;*/\
                             min-height: 20px;\
                             /*min-width:60px;*/\
                        }\
                        QComboBox::drop-down {\
                        subcontrol-origin: padding;\
                        subcontrol-position: top right;\
                        /*width: 15px;*/\
                        border-left-width: 1px;\
                        border-left-color: #e32105;\
                        border-left-style: solid;\
                        }\
                        QComboBox::down-arrow {\
                        image: url(:/icons/down_arrow);\
                        }\
                        QMenu {\
                             background-color: #000; \
                             border: 1px solid #e32105;\
                             color: #e32105;\
                         }\
                         \
                         QMenu::item {\
                             background-color: transparent;\
                         }\
                         \
                         QMenu::item:selected {\
                             background-color: #3d0e04;\
                         }\
                        \
                        QScrollBar:horizontal {\
                             border: 1px solid #e32105;\
                             background: #000;\
                             height: 15px;\
                             margin: 0px 16px 0 16px;\
                        }\
                        \
                        QScrollBar::handle:horizontal\
                        {\
                              border: 1px solid #e32105;\
                              background: #1c1c1c;\
                              min-height: 20px;\
                              /*border-radius: 2px;*/\
                        }\
                        \
                        QScrollBar::add-line:horizontal {\
                              border: 1px solid #e32105;\
                              /*border-radius: 2px;*/\
                              background: #1c1c1c;\
                              width: 14px;\
                              subcontrol-position: right;\
                              subcontrol-origin: margin;\
                        }\
                        \
                        QScrollBar::sub-line:horizontal {\
                              border: 1px solid #e32105;\
                              /*border-radius: 2px;*/\
                              background: #1c1c1c;\
                              width: 14px;\
                             subcontrol-position: left;\
                             subcontrol-origin: margin;\
                        }\
                        \
                        QScrollBar::right-arrow:horizontal, QScrollBar::left-arrow:horizontal\
                        {\
                              border: 1px solid #e32105;\
                              width: 1px;\
                              height: 1px;\
                              background: #e32105;\
                        }\
                        \
                        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal\
                        {\
                              background: none;\
                        }\
                        \
                        QScrollBar:vertical\
                        {\
                              background: #000;\
                              width: 15px;\
                              margin: 16px 0 16px 0;\
                              border: 1px solid #e32105;\
                        }\
                        \
                        QScrollBar::handle:vertical\
                        {\
                              border: 1px solid #e32105;\
                              background: #1c1c1c;\
                              min-height: 20px;\
                              /*border-radius: 2px;*/\
                        }\
                        \
                        QScrollBar::add-line:vertical\
                        {\
                              border: 1px solid #e32105;\
                              /*border-radius: 2px;*/\
                              background: #1c1c1c;\
                              height: 14px;\
                              subcontrol-position: bottom;\
                              subcontrol-origin: margin;\
                        }\
                        \
                        QScrollBar::sub-line:vertical\
                        {\
                              border: 1px solid #e32105;\
                              /*border-radius: 2px;*/\
                              background: #1c1c1c;\
                              height: 14px;\
                              subcontrol-position: top;\
                              subcontrol-origin: margin;\
                        }\
                        \
                        QScrollBar::up-arrow:vertical, QScrollBar::down-arrow:vertical\
                        {\
                              border: 1px solid #e32105;\
                              width: 1px;\
                              height: 1px;\
                              background: #e32105;\
                        }\
                        \
                        \
                        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical\
                        {\
                              background: none;\
                        }\
                        ");

#ifndef Q_OS_MAC
    if (!fIsTestnet)
    {
        setWindowTitle(tr("Cryptographic Triangles Classic") + " - " + tr("Wallet"));
        QApplication::setWindowIcon(QIcon(":icons/triangles"));
        setWindowIcon(QIcon(":icons/triangles"));
    }
    else
    {
        setWindowTitle(tr("Cryptographic Triangles Classic") + " - " + tr("Wallet") + " " + tr("[testnet]"));
        QApplication::setWindowIcon(QIcon(":icons/triangles"));
        setWindowIcon(QIcon(":icons/triangles_testnet"));
    }
#else
    setUnifiedTitleAndToolBarOnMac(true);
    QApplication::setAttribute(Qt::AA_DontShowIconsInMenus);

    if (!fIsTestnet)
        MacDockIconHandler::instance()->setIcon(QIcon(":icons/triangles"));
    else
        MacDockIconHandler::instance()->setIcon(QIcon(":icons/triangles_testnet"));
#endif
    // Accept D&D of URIs
    setAcceptDrops(true);

    // Create actions for the toolbar, menu bar and tray/dock icon
    // Needs walletFrame to be initialized
    createActions(fIsTestnet);


    // Create system tray icon and notification
    createTrayIcon();

    // Create tabs
    centralWidget = ui->stackedWidget;
    overviewPage = new OverviewPage();
    {
      transactionsPage = new QWidget(this);
      QHBoxLayout* hl = new QHBoxLayout(transactionsPage);
      QFrame* frameMain = new QFrame(transactionsPage);
      hl->addWidget(frameMain);
      frameMain->setFrameShape(QFrame::NoFrame);
      QVBoxLayout *vbox = new QVBoxLayout(frameMain);
      transactionView = new TransactionView(transactionsPage);
      vbox->addWidget(transactionView);
      frameMain->setLayout(vbox);
    }
    addressBookPage = new AddressBookPage(AddressBookPage::ForEditing, AddressBookPage::SendingTab, centralWidget);

    receiveCoinsPage = new AddressBookPage(AddressBookPage::ForEditing, AddressBookPage::ReceivingTab, centralWidget);

    sendCoinsPage = 0;
    messagePage = 0;
	signMessagePage = 0;
    verifyMessagePage = 0;
    centralWidget->addWidget(overviewPage);
    centralWidget->addWidget(transactionsPage);
    centralWidget->addWidget(addressBookPage);
    centralWidget->addWidget(receiveCoinsPage);

    QSizeGrip* grip = new QSizeGrip(this);
    grip->setStyleSheet("width: 6px; height: 6px; image: url(:/res/icons/handle.png);");
    ui->horizontalLayout_8->addWidget(grip, 0, Qt::AlignBottom | Qt::AlignRight);


    // Status bar notification icons
    QFrame *frameBlocks = new QFrame();
    frameBlocks->setContentsMargins(0,0,0,0);
    frameBlocks->setMinimumWidth(56);
    frameBlocks->setMaximumWidth(56);
    QHBoxLayout *frameBlocksLayout = new QHBoxLayout(frameBlocks);
    frameBlocksLayout->setContentsMargins(3,0,3,0);
    frameBlocksLayout->setSpacing(3);
    labelEncryptionIcon = ui->label_encryption;
    labelStakingIcon = ui->label_staking;
    labelConnectionsIcon = ui->label_connections;
    labelBlocksIcon = ui->label_synced;

    if (GetBoolArg("-staking", true))
    {
        QTimer *timerStakingIcon = new QTimer(labelStakingIcon);
        connect(timerStakingIcon, SIGNAL(timeout()), this, SLOT(updateStakingIcon()));
        timerStakingIcon->start(30 * 1000);
        updateStakingIcon();
    }

    // Onion address in status bar (hidden until populated, click to copy)
    labelOnionAddress = ui->label_onion;
    labelOnionAddress->setVisible(false);
    labelOnionAddress->setCursor(Qt::PointingHandCursor);
    labelOnionAddress->installEventFilter(this);

    labelI2PAddress = ui->label_i2p;
    labelI2PAddress->setVisible(false);
    labelI2PAddress->setCursor(Qt::PointingHandCursor);
    labelI2PAddress->installEventFilter(this);

    // V3 indicator next to staking icon (hidden until onion is active)
    labelV3Icon = ui->label_v3;
    labelV3Icon->setVisible(false);

    // HD indicator next to lock icon (always visible; color reflects state)
    labelHdIcon = ui->label_hd;
    labelHdIcon->setVisible(true);
    updateHDStatus();

    // Tor icon next to onion address in the stacked address group (hidden until populated)
    labelTorIcon = ui->label_tor_icon;
    labelTorIcon->setVisible(false);
    labelTorIcon->setCursor(Qt::PointingHandCursor);
    labelTorIcon->installEventFilter(this);

    QTimer *timerOnion = new QTimer(this);
    connect(timerOnion, SIGNAL(timeout()), this, SLOT(updateOnionAddress()));
    timerOnion->start(5000);
    updateOnionAddress();

    // I2P address in status bar (hidden until populated, click to copy)
    labelI2PAddress = ui->label_i2p;
    labelI2PAddress->setVisible(false);
    labelI2PAddress->setCursor(Qt::PointingHandCursor);
    labelI2PAddress->installEventFilter(this);

    labelI2PIcon = ui->label_i2p_icon;
    labelI2PIcon->setVisible(false);
    QTimer *timerI2P = new QTimer(this);
    connect(timerI2P, SIGNAL(timeout()), this, SLOT(updateI2PAddress()));
    timerI2P->start(5000);
    updateI2PAddress();

    QTimer *timerShutdown = new QTimer(this);
    connect(timerShutdown, SIGNAL(timeout()), this, SLOT(detectShutdown()));
    timerShutdown->start(200);

    // Progress bar and label for blocks download
    progressBarLabel = ui->label_synchronization;
    progressBarLabel->setVisible(false);
    ui->label_blocks->setVisible(false);
    progressBar = ui->progressBar;
    progressBar->setAlignment(Qt::AlignCenter);
    progressBar->setVisible(false);

    // Override style sheet for progress bar for styles that have a segmented progress bar,
    // as they make the text unreadable (workaround for issue #1071)
    // See https://qt-project.org/doc/qt-4.8/gallery.html
    QString curStyle = QApplication::style()->metaObject()->className();

    syncIconMovie = new QMovie(":/movies/update_spinner", "mng", this);

    // Clicking on a transaction on the overview page simply sends you to transaction history page
    connect(overviewPage, SIGNAL(transactionClicked(QModelIndex)), this, SLOT(gotoHistoryPage()));
    connect(overviewPage, SIGNAL(transactionClicked(QModelIndex)), transactionView, SLOT(focusTransaction(QModelIndex)));

    // Double-clicking on a transaction on the transaction history page shows details
    connect(transactionView, SIGNAL(doubleClicked(QModelIndex)), transactionView, SLOT(showDetails()));

    connect(openRPCConsoleAction, SIGNAL(triggered()), this, SLOT(openRPCConsole()));

    // Clicking on "Verify Message" in the address book sends you to the verify message tab
    connect(addressBookPage, SIGNAL(verifyMessage(QString)), this, SLOT(gotoVerifyMessageTab(QString)));
    // Clicking on "Sign Message" in the receive coins page sends you to the sign message tab
    connect(receiveCoinsPage, SIGNAL(signMessage(QString)), this, SLOT(gotoSignMessageTab(QString)));

    // Install event filter to be able to catch status tip events (QEvent::StatusTip)
    this->installEventFilter(this);
    ui->pushButton_Overview->installEventFilter(this);
    gotoOverviewPage();
}

TrianglesGUI::~TrianglesGUI()
{
    if(trayIcon) // Hide tray icon, as deleting will let it linger until quit (on Ubuntu)
        trayIcon->hide();
#ifdef Q_OS_MAC
    delete appMenuBar;
#endif
    delete ui;
}

void TrianglesGUI::createActions(bool fIsTestnet)
{
    QActionGroup *tabGroup = new QActionGroup(this);

    overviewAction = new QAction(QIcon(":/menu_16/overview"), tr("&Overview"), this);
    overviewAction->setStatusTip(tr("Show general overview of wallet"));
    overviewAction->setToolTip(overviewAction->statusTip());
    overviewAction->setCheckable(true);
    tabGroup->addAction(overviewAction);

    sendCoinsAction = new QAction(QIcon(":/menu_16/send"), tr("&Send Triangles"), this);
    sendCoinsAction->setStatusTip(tr("Send coins to a Triangles address"));
    sendCoinsAction->setToolTip(sendCoinsAction->statusTip());
    sendCoinsAction->setCheckable(true);
    tabGroup->addAction(sendCoinsAction);

    receiveCoinsAction = new QAction(QIcon(":/menu_16/receive"), tr("&Receive Triangles"), this);
    receiveCoinsAction->setStatusTip(tr("Show the list of addresses for receiving payments"));
    receiveCoinsAction->setToolTip(receiveCoinsAction->statusTip());
    receiveCoinsAction->setCheckable(true);
    tabGroup->addAction(receiveCoinsAction);

    historyAction = new QAction(QIcon(":/menu_16/transactions"), tr("&Transactions"), this);
    historyAction->setStatusTip(tr("Browse transaction history"));
    historyAction->setToolTip(historyAction->statusTip());
    historyAction->setCheckable(true);
    tabGroup->addAction(historyAction);

    addressBookAction = new QAction(QIcon(":/menu_16/addressbook"), tr("&Address Book"), this);
    addressBookAction->setStatusTip(tr("Edit the list of stored addresses and labels"));
    addressBookAction->setToolTip(addressBookAction->statusTip());
    addressBookAction->setCheckable(true);
    tabGroup->addAction(addressBookAction);

    messageAction = new QAction(QIcon(":/menu_16/edit"), tr("&Messages"), this);
    messageAction->setToolTip(tr("View and Send Encrypted messages"));
    messageAction->setCheckable(true);
    tabGroup->addAction(messageAction);
    connect(overviewAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(overviewAction, SIGNAL(triggered()), this, SLOT(gotoOverviewPage()));
    connect(sendCoinsAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(sendCoinsAction, SIGNAL(triggered()), this, SLOT(gotoSendCoinsPage()));
    connect(receiveCoinsAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(receiveCoinsAction, SIGNAL(triggered()), this, SLOT(gotoReceiveCoinsPage()));
    connect(historyAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(historyAction, SIGNAL(triggered()), this, SLOT(gotoHistoryPage()));
    connect(addressBookAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(addressBookAction, SIGNAL(triggered()), this, SLOT(gotoAddressBookPage()));
    connect(messageAction, SIGNAL(triggered()), this, SLOT(showNormalIfMinimized()));
    connect(messageAction, SIGNAL(triggered()), this, SLOT(gotoMessagePage()));

    quitAction = new QAction(QIcon(":/menu_16/exit"), tr("E&xit Triangles wallet"), this);
    quitAction->setStatusTip(tr("Quit application"));
    quitAction->setMenuRole(QAction::QuitRole);
    if (!fIsTestnet)
        aboutAction = new QAction(QIcon(":/menu_16/triangles_menu"), tr("&About Cryptographic Triangles Classic"), this);
    else
        aboutAction = new QAction(QIcon(":/icons/triangles_testnet"), tr("&About Cryptographic Triangles Classic"), this);
    aboutAction->setStatusTip(tr("Show information about Triangles"));
    aboutAction->setMenuRole(QAction::AboutRole);
    aboutQtAction = new QAction(QIcon(":/menu_16/triangles_menu"), tr("About &Qt"), this);
    aboutQtAction->setStatusTip(tr("Show information about Qt"));
    aboutQtAction->setMenuRole(QAction::AboutQtRole);
    optionsAction = new QAction(QIcon(":/menu_16/options"), tr("&Options..."), this);
    optionsAction->setStatusTip(tr("Modify configuration options for Triangles"));
    optionsAction->setMenuRole(QAction::PreferencesRole);
    if (!fIsTestnet)
        toggleHideAction = new QAction(QIcon(":/menu_16/triangles_menu"), tr("&Show / Hide Triangles wallet"), this);
    else
        toggleHideAction = new QAction(QIcon(":/icons/triangles_testnet"), tr("&Show / Hide Triangles wallet"), this);
    toggleHideAction->setStatusTip(tr("Show or hide the main Window"));

    encryptWalletAction = new QAction(QIcon(":/menu_16/lock"), tr("&Encrypt Wallet..."), this);
    encryptWalletAction->setStatusTip(tr("Encrypt the private keys that belong to your wallet"));
    encryptWalletAction->setCheckable(true);
    backupWalletAction = new QAction(QIcon(":/menu_16/export"), tr("&Backup Wallet..."), this);
    backupWalletAction->setStatusTip(tr("Backup wallet to another location"));
    changePassphraseAction = new QAction(QIcon(":/menu_16/passphrase"), tr("&Change Passphrase..."), this);
    changePassphraseAction->setStatusTip(tr("Change the passphrase used for wallet encryption"));
    hdSeedAction = new QAction(QIcon(":/menu_16/passphrase"), tr("&Seed Phrase (HD Backup)..."), this);
    hdSeedAction->setStatusTip(tr("Generate, restore, or back up your 24-word HD seed phrase"));
    unlockWalletAction = new QAction(QIcon(":/menu_16/unlock"), tr("&Unlock Wallet..."), this);
    unlockWalletAction->setStatusTip(tr("Unlock wallet"));
    unlockWalletStakingAction = new QAction(QIcon(":/menu_16/unlock"), tr("&Unlock Wallet for staking..."), this);
    unlockWalletStakingAction->setStatusTip(tr("Unlock wallet for staking"));
    lockWalletAction = new QAction(QIcon(":/menu_16/lock"), tr("&Lock Wallet"), this);
    lockWalletAction->setStatusTip(tr("Lock wallet"));
    signMessageAction = new QAction(QIcon(":/menu_16/sign"), tr("Sign &message..."), this);
    signMessageAction->setStatusTip(tr("Sign messages with your Triangles addresses to prove you own them"));
    verifyMessageAction = new QAction(QIcon(":/menu_16/verify"), tr("&Verify message..."), this);
    verifyMessageAction->setStatusTip(tr("Verify messages to ensure they were signed with specified Triangles addresses"));

    exportAction = new QAction(QIcon(":/menu_16/export"), tr("&Export..."), this);
    exportAction->setStatusTip(tr("Export the data in the current tab to a file"));
    exportAction->setToolTip(exportAction->statusTip());
    openRPCConsoleAction = new QAction(QIcon(":/menu_16/debug"), tr("&Debug window"), this);
    openRPCConsoleAction->setStatusTip(tr("Open debugging and diagnostic console"));

    connect(quitAction, SIGNAL(triggered()), this, SLOT(requestShutdown()));
    connect(aboutAction, SIGNAL(triggered()), this, SLOT(aboutClicked()));    
    connect(aboutQtAction, SIGNAL(triggered()), qApp, SLOT(aboutQt()));
    connect(optionsAction, SIGNAL(triggered()), this, SLOT(optionsClicked()));
    connect(toggleHideAction, SIGNAL(triggered()), this, SLOT(toggleHidden()));
    connect(encryptWalletAction, SIGNAL(triggered(bool)), this, SLOT(encryptWallet(bool)));
    connect(backupWalletAction, SIGNAL(triggered()), this, SLOT(backupWallet()));
    connect(changePassphraseAction, SIGNAL(triggered()), this, SLOT(changePassphrase()));
    connect(hdSeedAction, SIGNAL(triggered()), this, SLOT(hdSeedManager()));
    connect(unlockWalletAction, SIGNAL(triggered()), this, SLOT(unlockWallet()));
    connect(unlockWalletStakingAction, SIGNAL(triggered()), this, SLOT(unlockWalletStaking()));
    connect(lockWalletAction, SIGNAL(triggered()), this, SLOT(lockWallet()));
    connect(signMessageAction, SIGNAL(triggered()), this, SLOT(gotoSignMessageTab()));
    connect(verifyMessageAction, SIGNAL(triggered()), this, SLOT(gotoVerifyMessageTab()));
}

void TrianglesGUI::createMenuBar()
{
#ifdef Q_OS_MAC
    // Create a decoupled menu bar on Mac which stays even if the window is closed
    appMenuBar = new QMenuBar();
#else
    // Get the main window's menu bar on other platforms
    appMenuBar = menuBar();
#endif

    // Configure the menus
    QMenu *file = appMenuBar->addMenu(tr("&File"));
    file->addAction(backupWalletAction);
    file->addAction(exportAction);
    file->addAction(signMessageAction);
    file->addAction(verifyMessageAction);
    file->addSeparator();
    file->addAction(quitAction);

    QMenu *settings = appMenuBar->addMenu(tr("&Settings"));
    settings->addAction(encryptWalletAction);
    settings->addAction(changePassphraseAction);
    settings->addAction(hdSeedAction);
    settings->addAction(unlockWalletAction);
    settings->addAction(lockWalletAction);
    settings->addSeparator();
    settings->addAction(optionsAction);

    QMenu *help = appMenuBar->addMenu(tr("&Help"));
    help->addAction(openRPCConsoleAction);
    help->addSeparator();
    help->addAction(aboutAction);
    help->addAction(aboutQtAction);
}

void TrianglesGUI::createToolBars()
{
    QToolBar *toolbar = addToolBar(tr("Tabs toolbar"));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->addAction(overviewAction);
    toolbar->addAction(sendCoinsAction);
    toolbar->addAction(receiveCoinsAction);
    toolbar->addAction(historyAction);
    toolbar->addAction(addressBookAction);
    toolbar->addAction(messageAction);

    QToolBar *toolbar2 = addToolBar(tr("Actions toolbar"));
    toolbar2->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar2->addAction(exportAction);
}

void TrianglesGUI::setClientModel(ClientModel *clientModel)
{
    this->clientModel = clientModel;
    if(clientModel)
    {
        // Create system tray menu (or setup the dock menu) that late to prevent users from calling actions,
        // while the client has not yet fully loaded
        createTrayIconMenu();

        // Keep up to date with client
        setNumConnections(clientModel->getNumConnections());
        connect(clientModel, SIGNAL(numConnectionsChanged(int)), this, SLOT(setNumConnections(int)));

        setNumBlocks(clientModel->getNumBlocks(), clientModel->getNumBlocksOfPeers());
        connect(clientModel, SIGNAL(numBlocksChanged(int,int)), this, SLOT(setNumBlocks(int,int)));

        // Receive and report messages from network/worker thread
        connect(clientModel, SIGNAL(message(QString,QString,unsigned int)), this, SLOT(message(QString,QString,unsigned int)));

        if (rpcConsole)
            rpcConsole->setClientModel(clientModel);
        addressBookPage->setOptionsModel(clientModel->getOptionsModel());
        receiveCoinsPage->setOptionsModel(clientModel->getOptionsModel());

        connect(clientModel->getOptionsModel(), SIGNAL(showOnionAddressChanged(bool)), this, SLOT(updateOnionAddress()));
        updateOnionAddress();
    }
}

void TrianglesGUI::setWalletModel(WalletModel *walletModel)
{
    this->walletModel = walletModel;
    if(walletModel)
    {
        // Receive and report messages from wallet thread
        connect(walletModel, SIGNAL(message(QString,QString,unsigned int)), this, SLOT(message(QString,QString,unsigned int)));

        // Put transaction list in tabs
        transactionView->setModel(walletModel);
        overviewPage->setModel(walletModel);
        addressBookPage->setModel(walletModel->getAddressTableModel());
        receiveCoinsPage->setModel(walletModel->getAddressTableModel());
        if (sendCoinsPage)
            sendCoinsPage->setModel(walletModel);
        if (signMessagePage)
            signMessagePage->setModel(walletModel);
        if (verifyMessagePage)
            verifyMessagePage->setModel(walletModel);

        setEncryptionStatus(walletModel->getEncryptionStatus());
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SLOT(setEncryptionStatus(int)));
        connect(walletModel, SIGNAL(transactionSyncStateChanged(bool)), this, SLOT(setWalletTransactionSyncState(bool)));
        connect(walletModel, SIGNAL(transactionSyncProgressChanged(bool,int)), this, SLOT(setWalletTransactionSyncProgress(bool,int)));
        setWalletTransactionSyncState(walletModel->isTransactionSyncing());

        // HD status reflects wallet capability — refresh whenever the wallet model changes
        updateHDStatus();

        // Balloon pop-up for new transaction
        connect(walletModel->getTransactionTableModel(), SIGNAL(rowsInserted(QModelIndex,int,int)),
                this, SLOT(incomingTransaction(QModelIndex,int,int)));

        // Ask for passphrase if needed
        connect(walletModel, SIGNAL(requireUnlock()), this, SLOT(unlockWallet()));

        // Load secure messaging after the main window can render.
        QTimer::singleShot(1000, this, SLOT(ensureMessageModel()));
    }
}

void TrianglesGUI::setMessageModel(MessageModel *messageModel)
{
    this->messageModel = messageModel;
    if(messageModel)
    {
        // Report errors from message thread
        connect(messageModel, SIGNAL(error(QString,QString,bool)), this, SLOT(error(QString,QString,bool)));

        // Put transaction list in tabs
        if (messagePage)
            messagePage->setModel(messageModel);

        // Balloon pop-up for new message
        connect(messageModel, SIGNAL(rowsInserted(QModelIndex,int,int)),
                this, SLOT(incomingMessage(QModelIndex,int,int)));
    }
}

void TrianglesGUI::ensureMessageModel()
{
    if(messageModel || !walletModel)
        return;

    setMessageModel(new MessageModel(pwalletMain.get(), walletModel, this));
}

void TrianglesGUI::ensureSendCoinsPage()
{
    if (sendCoinsPage)
        return;

    sendCoinsPage = new SendCoinsDialog(centralWidget);
    if (walletModel)
        sendCoinsPage->setModel(walletModel);
    centralWidget->addWidget(sendCoinsPage);
}

void TrianglesGUI::ensureMessagePage()
{
    if (messagePage)
        return;

    messagePage = new MessagePage(centralWidget);
    if (messageModel)
        messagePage->setModel(messageModel);
    centralWidget->addWidget(messagePage);
}

void TrianglesGUI::ensureSignMessagePage()
{
    if (signMessagePage)
        return;

    signMessagePage = new SignMessagePage(centralWidget);
    if (walletModel)
        signMessagePage->setModel(walletModel);
    centralWidget->addWidget(signMessagePage);
}

void TrianglesGUI::ensureVerifyMessagePage()
{
    if (verifyMessagePage)
        return;

    verifyMessagePage = new VerifyMessagePage(centralWidget);
    if (walletModel)
        verifyMessagePage->setModel(walletModel);
    centralWidget->addWidget(verifyMessagePage);
}

void TrianglesGUI::ensureRPCConsole()
{
    if (rpcConsole)
        return;

    rpcConsole = new RPCConsole(this);
    if (clientModel)
        rpcConsole->setClientModel(clientModel);
}

void TrianglesGUI::createTrayIcon()
{
#ifndef Q_OS_MAC
    trayIcon = new QSystemTrayIcon(this);

    trayIcon->setToolTip(tr("Cryptographic Triangles Classic client"));
    trayIcon->setIcon(QIcon(":/icons/toolbar"));
    trayIcon->show();
#endif

    notificator = new Notificator(QApplication::applicationName(), trayIcon);
}

void TrianglesGUI::createTrayIconMenu()
{
    QMenu *trayIconMenu;
#ifndef Q_OS_MAC
    // return if trayIcon is unset (only on non-Mac OSes)
    if (!trayIcon)
        return;

    trayIconMenu = new QMenu(this);
    trayIcon->setContextMenu(trayIconMenu);

    connect(trayIcon, SIGNAL(activated(QSystemTrayIcon::ActivationReason)),
            this, SLOT(trayIconActivated(QSystemTrayIcon::ActivationReason)));
#else
    // Note: On Mac, the dock icon is used to provide the tray's functionality.
    MacDockIconHandler *dockIconHandler = MacDockIconHandler::instance();
    dockIconHandler->setMainWindow((QMainWindow *)this);
    trayIconMenu = dockIconHandler->dockMenu();
#endif

    // Configuration of the tray icon (or dock icon) icon menu
    trayIconMenu->addAction(toggleHideAction);
    trayIconMenu->addSeparator();
    trayIconMenu->addAction(sendCoinsAction);
    trayIconMenu->addAction(receiveCoinsAction);
    trayIconMenu->addSeparator();
    trayIconMenu->addAction(signMessageAction);
    trayIconMenu->addAction(verifyMessageAction);
    trayIconMenu->addSeparator();
    trayIconMenu->addAction(optionsAction);
#ifndef Q_OS_MAC // This is built-in on Mac
    trayIconMenu->addSeparator();
    trayIconMenu->addAction(quitAction);
#endif
}

void TrianglesGUI::trayIconActivated(QSystemTrayIcon::ActivationReason reason)
{
    if(reason == QSystemTrayIcon::Trigger)
    {
        // Click on system tray icon triggers show/hide of the main window
        toggleHideAction->trigger();
    }
}

void TrianglesGUI::saveWindowGeometry()
{
    QSettings settings;
    settings.setValue("nWindowPos", pos());
    settings.setValue("nWindowSize", size());
}

void TrianglesGUI::restoreWindowGeometry()
{
    QSettings settings;
    QPoint pos = settings.value("nWindowPos").toPoint();
    QSize size = settings.value("nWindowSize", QSize(850, 550)).toSize();
    if (!pos.x() && !pos.y())
    {
        QScreen *screenObject = QGuiApplication::primaryScreen();
        QRect screen = screenObject ? screenObject->availableGeometry() : QRect(QPoint(0, 0), size);
        pos.setX((screen.width()-size.width())/2);
        pos.setY((screen.height()-size.height())/2);
    }
    resize(size);
    move(pos);
}

void TrianglesGUI::refreshSyncStatusDisplay()
{
    if (clientModel)
    {
        setNumBlocks(clientModel->getNumBlocks(), clientModel->getNumBlocksOfPeers());
        return;
    }

    if (!walletTransactionSyncing)
    {
        progressBarLabel->setVisible(false);
        progressBar->setVisible(false);
        ui->label_blocks->setVisible(false);
        return;
    }

    progressBarLabel->setText(walletTransactionSyncPending > 0
        ? tr("Updating wallet history... %n change(s) queued", "", walletTransactionSyncPending)
        : tr("Updating wallet history..."));
    progressBarLabel->setVisible(true);
    progressBar->setRange(0, 0);
    progressBar->setValue(0);
    progressBar->setVisible(true);
    ui->label_blocks->setVisible(false);
}

void TrianglesGUI::optionsClicked()
{
    if(!clientModel || !clientModel->getOptionsModel())
        return;
    OptionsDialog dlg(this);
    dlg.setModel(clientModel->getOptionsModel());
    dlg.exec();
}

void TrianglesGUI::aboutClicked()
{
    AboutDialog dlg(this);
    dlg.setModel(clientModel);
    dlg.exec();
}

void TrianglesGUI::setNumConnections(int count)
{
    QString icon;
    switch(count)
    {
    case 0: icon = ":/icons/connect_0"; break;
    case 1: case 2: case 3: icon = ":/icons/connect_1"; break;
    case 4: case 5: case 6: icon = ":/icons/connect_2"; break;
    case 7: case 8: case 9: icon = ":/icons/connect_3"; break;
    default: icon = ":/icons/connect_4"; break;
    }
    labelConnectionsIcon->setPixmap(QIcon(icon).pixmap(STATUSBAR_ICONSIZE,STATUSBAR_ICONSIZE));
    labelConnectionsIcon->setToolTip(tr("%n active connection(s) to Triangles network", "", count));
}

void TrianglesGUI::setNumBlocks(int count, int nTotalBlocks)
{
    if (!clientModel)
        return;

    int nConnections = clientModel->getNumConnections();
    const bool blockSyncActive = nConnections > 0 && count < nTotalBlocks;
    QString tooltip;

    if(blockSyncActive)
    {
        // Calculate blocks/sec - only update rate when new blocks arrive
        static int lastCount = 0;
        static qint64 lastRateTime = 0;
        static float blocksPerSec = 0.0f;
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (count > lastCount) {
            // New blocks arrived - recalculate speed
            if (lastRateTime > 0) {
                float elapsed = (now - lastRateTime) / 1000.0f;
                if (elapsed > 0.1f) {
                    float instantRate = (count - lastCount) / elapsed;
                    blocksPerSec = (blocksPerSec < 0.1f) ? instantRate : (blocksPerSec * 0.7f + instantRate * 0.3f);
                }
            }
            lastCount = count;
            lastRateTime = now;
        } else if (lastRateTime > 0 && (now - lastRateTime) > 10000) {
            // No blocks for 10+ seconds - show 0
            blocksPerSec = 0.0f;
        }

        int nRemainingBlocks = nTotalBlocks - count;
        float nPercentageDone = count / (nTotalBlocks * 0.01f);

        // Build informative status text
        QString speedText;
        if (blocksPerSec >= 1.0f) {
            int etaSeconds = (int)(nRemainingBlocks / blocksPerSec);
            QString etaStr;
            if (etaSeconds < 60)
                etaStr = tr("%n sec", "", etaSeconds);
            else if (etaSeconds < 3600)
                etaStr = tr("%n min", "", etaSeconds / 60);
            else
                etaStr = tr("%1h %2m").arg(etaSeconds / 3600).arg((etaSeconds % 3600) / 60);
            speedText = tr("Syncing: %1 blk/s  ~%2 remaining").arg(blocksPerSec, 0, 'f', 1).arg(etaStr);
        } else {
            speedText = tr("Synchronizing with network...");
        }

        progressBarLabel->setText(speedText);
        progressBarLabel->setVisible(true);
        progressBar->setFormat(tr("Block %1 / %2  (%3%)").arg(count).arg(nTotalBlocks).arg(nPercentageDone, 0, 'f', 2));
        progressBar->setMaximum(nTotalBlocks);
        progressBar->setValue(count);
        progressBar->setVisible(true);
        ui->label_blocks->setVisible(false);

        tooltip = tr("Downloaded %1 of %2 blocks of transaction history (%3% done).").arg(count).arg(nTotalBlocks).arg(nPercentageDone, 0, 'f', 2);
    }
    else if (walletTransactionSyncing)
    {
        progressBarLabel->setText(walletTransactionSyncPending > 0
            ? tr("Updating wallet history... %n change(s) queued", "", walletTransactionSyncPending)
            : tr("Updating wallet history..."));
        progressBarLabel->setVisible(true);
        progressBar->setRange(0, 0);
        progressBar->setValue(0);
        progressBar->setVisible(true);
        ui->label_blocks->setVisible(false);

        tooltip = tr("Wallet history is catching up to recent transactions and stakes.");
        tooltip += QString("<br>") + (walletTransactionSyncPending > 0
            ? tr("%n wallet update(s) are queued for the UI.", "", walletTransactionSyncPending)
            : tr("Finalizing the latest wallet updates."));
    }
    else
    {
        progressBarLabel->setVisible(false);
        progressBar->setVisible(false);
        ui->label_blocks->setVisible(false);
        tooltip = tr("Processed %1 blocks of transaction history.").arg(count);
    }
    tooltip = tr("Current difficulty is %1.").arg(clientModel->GetDifficulty()) + QString("<br>") + tooltip;

    QDateTime lastBlockDate = clientModel->getLastBlockDate();
    int secs = lastBlockDate.secsTo(QDateTime::currentDateTime());
    QString text;

    // Represent time from last generated block in human readable text
    if(secs <= 0)
    {
        // Fully up to date. Leave text empty.
    }
    else if(secs < 60)
    {
        text = tr("%n second(s) ago","",secs);
    }
    else if(secs < 60*60)
    {
        text = tr("%n minute(s) ago","",secs/60);
    }
    else if(secs < 24*60*60)
    {
        text = tr("%n hour(s) ago","",secs/(60*60));
    }
    else
    {
        text = tr("%n day(s) ago","",secs/(60*60*24));
    }

    // Set icon state: spinning if catching up, tick otherwise.
    // For PoS chains with few stakers, blocks can be hours or days apart.
    // Sync status is based purely on block count - NOT block timestamp.
    // A stale chain (no recent blocks) is still "synced" if we have all blocks.
    if(count >= nTotalBlocks)
    {
        tooltip = tr("Up to date") + QString(".<br>") + tooltip;
        labelBlocksIcon->setPixmap(QIcon(":/icons/synced").pixmap(STATUSBAR_ICONSIZE, STATUSBAR_ICONSIZE));

        overviewPage->showOutOfSyncWarning(false);
    }
    else
    {
        tooltip = tr("Catching up...") + QString("<br>") + tooltip;
        labelBlocksIcon->setPixmap(QIcon(":/icons/notsynced").pixmap(STATUSBAR_ICONSIZE, STATUSBAR_ICONSIZE));

        overviewPage->showOutOfSyncWarning(true);
    }

    if(!text.isEmpty())
    {
        tooltip += QString("<br>");
        tooltip += tr("Last received block was generated %1.").arg(text);
    }

    // Don't word-wrap this (fixed-width) tooltip
    tooltip = QString("<nobr>") + tooltip + QString("</nobr>");

    labelBlocksIcon->setToolTip(tooltip);
    progressBarLabel->setToolTip(tooltip);
    progressBar->setToolTip(tooltip);
}

void TrianglesGUI::error(const QString &title, const QString &message, bool modal)
{
    // Report errors from network/worker thread
    if(modal)
    {
        QMessageBox::critical(this, title, message, QMessageBox::Ok, QMessageBox::Ok);
    } else {
        notificator->notify(Notificator::Critical, title, message);
    }
}

void TrianglesGUI::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
#ifndef Q_OS_MAC // Ignored on Mac
    if(e->type() == QEvent::WindowStateChange)
    {
        if(clientModel && clientModel->getOptionsModel()->getMinimizeToTray())
        {
            QWindowStateChangeEvent *wsevt = static_cast<QWindowStateChangeEvent*>(e);
            if(!(wsevt->oldState() & Qt::WindowMinimized) && isMinimized())
            {
                QTimer::singleShot(0, this, SLOT(hide()));
                e->ignore();
            }
        }
    }
#endif
}

void TrianglesGUI::closeEvent(QCloseEvent *event)
{
#ifndef Q_OS_MAC // Ignored on Mac
    if(clientModel)
    {
        if(clientModel->getOptionsModel()->getMinimizeOnClose())
        {
            // Minimize to taskbar instead of closing
            QMainWindow::showMinimized();
            event->ignore();
            return;
        }
        if(clientModel->getOptionsModel()->getMinimizeToTray() && trayIcon)
        {
            // Hide to system tray instead of closing
            hide();
            event->ignore();
            return;
        }
    }
#endif
    // Second close attempt while the first shutdown is still in progress:
    // force-exit immediately. This is the user's "get me out" path when the
    // graceful shutdown is taking too long (e.g. embedded Tor/I2P teardown
    // is stuck). See notes/wallet-close-hang-fix-2026-07-07.md.
    static std::atomic<bool> fShuttingDown(false);
    if (fShuttingDown.exchange(true)) {
        fprintf(stderr, "TrianglesGUI::closeEvent: second close while shutting down, force-exit\n");
        fflush(stderr);
#ifdef WIN32
        ExitProcess(2);
#else
        _exit(2);
#endif
    }
    // Actually closing - request a full core shutdown before leaving the UI loop.
    StartShutdown();
    event->accept();
    QMainWindow::closeEvent(event);
}

void TrianglesGUI::requestShutdown()
{
    StartShutdown();
}

void TrianglesGUI::askFee(qint64 nFeeRequired, bool *payFee)
{
    QString strMessage = tr("<font color='#e32105'>This transaction is over the size limit.  You can still send it for a fee of %1, "
          "which goes to the nodes that process your transaction and helps to support the network.  </font>"
          "Do you want to pay the fee?").arg(TrianglesUnits::formatWithUnit(TrianglesUnits::TRI, nFeeRequired));
          
    QMessageBox* msgBox = new QMessageBox(QMessageBox::Question,
                                          tr("Confirm transaction fee"),
                                          strMessage,
                                          QMessageBox::Yes | QMessageBox::Cancel, this,
                                          Qt::FramelessWindowHint);
                                          
    msgBox->setIconPixmap(QPixmap(":/msgbox/question"));
    msgBox->setStyleSheet("\
                          QMessageBox {border: 2px solid #e32105;\
                                       background-color: #000;}\
                          ");
    msgBox->button(QMessageBox::Yes)->setStyleSheet("\
                          QMessageBox QPushButton {background-color: #000;color: #e32105;border: 1px solid #e32105;\
                              min-width: 120px;max-width: 120px;max-height: 20px;min-height: 20px;}\
                          QMessageBox QPushButton:hover {background-color: #3d0e04;}\
                          QMessageBox QPushButton:pressed:flat {color: #000;background-color: #e32105;}\
                          ");
                          
    msgBox->button(QMessageBox::Cancel)->setStyleSheet("\
                          QMessageBox QPushButton {background-color: #000;color: #e32105;border: 1px solid #e32105;\
                              min-width: 120px;max-width: 120px;max-height: 20px;min-height: 20px;}\
                          QMessageBox QPushButton:hover {background-color: #3d0e04;}\
                          QMessageBox QPushButton:pressed:flat {color: #000;background-color: #e32105;}\
                          ");
                                                                                                              
    int retval = msgBox->exec();                                      
                                          
    *payFee = (retval == QMessageBox::Yes);
}


void TrianglesGUI::incomingTransaction(const QModelIndex & parent, int start, int end)
{
    if(!walletModel || !clientModel)
        return;
    if(walletTransactionSyncing)
        return;
    TransactionTableModel *ttm = walletModel->getTransactionTableModel();
    qint64 amount = ttm->index(start, TransactionTableModel::Amount, parent)
                    .data(Qt::EditRole).toULongLong();
    if(!clientModel->inInitialBlockDownload())
    {
        // On new transaction, make an info balloon
        // Unless the initial block download is in progress, to prevent balloon-spam
        QString date = ttm->index(start, TransactionTableModel::Date, parent)
                        .data().toString();
        QString type = ttm->index(start, TransactionTableModel::Type, parent)
                        .data().toString();
        QString address = ttm->index(start, TransactionTableModel::ToAddress, parent)
                        .data().toString();
        QIcon icon = qvariant_cast<QIcon>(ttm->index(start,
                            TransactionTableModel::ToAddress, parent)
                        .data(Qt::DecorationRole));

        notificator->notify(Notificator::Information,
                            (amount)<0 ? tr("Sent transaction") :
                                         tr("Incoming transaction"),
                              tr("Date: %1\n"
                                 "Amount: %2\n"
                                 "Type: %3\n"
                                 "Address: %4\n")
                              .arg(date)
                              .arg(TrianglesUnits::formatWithUnit(walletModel->getOptionsModel()->getDisplayUnit(), amount, true))
                              .arg(type)
                              .arg(address), icon);
    }
}

void TrianglesGUI::setWalletTransactionSyncState(bool syncing)
{
    walletTransactionSyncing = syncing;
    if (!syncing)
        walletTransactionSyncPending = 0;
    refreshSyncStatusDisplay();
}

void TrianglesGUI::setWalletTransactionSyncProgress(bool syncing, int pendingNotifications)
{
    walletTransactionSyncing = syncing;
    walletTransactionSyncPending = pendingNotifications;
    refreshSyncStatusDisplay();
}

void TrianglesGUI::incomingMessage(const QModelIndex & parent, int start, int end)
{
    if(!messageModel)
        return;

    MessageModel *mm = messageModel;

    if (mm->index(start, MessageModel::TypeInt, parent).data().toInt() == MessageTableEntry::Received)
    {
        QString sent_datetime = mm->index(start, MessageModel::ReceivedDateTime, parent).data().toString();
        QString from_address  = mm->index(start, MessageModel::FromAddress,      parent).data().toString();
        QString to_address    = mm->index(start, MessageModel::ToAddress,        parent).data().toString();
        QString message       = mm->index(start, MessageModel::Message,          parent).data().toString();
        QTextDocument html;
        html.setHtml(message);
        QString messageText(html.toPlainText());
        notificator->notify(Notificator::Information,
                            tr("Incoming Message"),
                            tr("Date: %1\n"
                               "From Address: %2\n"
                               "To Address: %3\n"
                               "Message: %4\n")
                              .arg(sent_datetime)
                              .arg(from_address)
                              .arg(to_address)
                              .arg(messageText));
    };
}

void TrianglesGUI::gotoOverviewPage()
{
    overviewAction->setChecked(true);
    centralWidget->setCurrentWidget(overviewPage);

    exportAction->setEnabled(false);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);
}

void TrianglesGUI::gotoHistoryPage()
{
    historyAction->setChecked(true);
    centralWidget->setCurrentWidget(transactionsPage);

    exportAction->setEnabled(true);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);
    connect(exportAction, SIGNAL(triggered()), transactionsPage, SLOT(exportClicked()));
}

void TrianglesGUI::gotoAddressBookPage()
{
    addressBookAction->setChecked(true);
    centralWidget->setCurrentWidget(addressBookPage);

    exportAction->setEnabled(true);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);
    connect(exportAction, SIGNAL(triggered()), addressBookPage, SLOT(exportClicked()));
}

void TrianglesGUI::gotoReceiveCoinsPage()
{
    receiveCoinsAction->setChecked(true);
    centralWidget->setCurrentWidget(receiveCoinsPage);

    exportAction->setEnabled(true);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);
    connect(exportAction, SIGNAL(triggered()), receiveCoinsPage, SLOT(exportClicked()));
}

void TrianglesGUI::gotoSendCoinsPage()
{
    ensureSendCoinsPage();

    sendCoinsAction->setChecked(true);
    centralWidget->setCurrentWidget(sendCoinsPage);

    exportAction->setEnabled(false);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);	
}

void TrianglesGUI::gotoMessagePage()
{
    ensureMessagePage();
    ensureMessageModel();

    messageAction->setChecked(true);
    centralWidget->setCurrentWidget(messagePage);

    exportAction->setEnabled(true);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);
    connect(exportAction, SIGNAL(triggered()), messagePage, SLOT(exportClicked()));
}

void TrianglesGUI::gotoSignMessageTab(QString addr)
{
    ensureSignMessagePage();

    centralWidget->setCurrentWidget(signMessagePage);

    exportAction->setEnabled(false);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);

    // call show() in showTab_SM()
    signMessagePage->showTab_SM(true);

    if(!addr.isEmpty())
        signMessagePage->setAddress_SM(addr);
}

void TrianglesGUI::gotoVerifyMessageTab(QString addr)
{
    ensureVerifyMessagePage();

    centralWidget->setCurrentWidget(verifyMessagePage);

    exportAction->setEnabled(false);
    disconnect(exportAction, SIGNAL(triggered()), 0, 0);

    // call show() in showTab_VM()
    verifyMessagePage->showTab_VM(true);

    if(!addr.isEmpty())
        verifyMessagePage->setAddress_VM(addr);
}

void TrianglesGUI::dragEnterEvent(QDragEnterEvent *event)
{
    // Accept only URIs
    if(event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void TrianglesGUI::dropEvent(QDropEvent *event)
{
    if(event->mimeData()->hasUrls())
    {
        ensureSendCoinsPage();
        int nValidUrisFound = 0;
        QList<QUrl> uris = event->mimeData()->urls();
        foreach(const QUrl &uri, uris)
        {
	    if (sendCoinsPage->handleURI(uri.toString()))
                nValidUrisFound++;
        }

        // if valid URIs were found
        if (nValidUrisFound)
		    gotoSendCoinsPage();
        else
            notificator->notify(Notificator::Warning, tr("URI handling"), tr("URI can not be parsed! This can be caused by an invalid TRI address or malformed URI parameters."));
    }

    event->acceptProposedAction();
}

bool TrianglesGUI::eventFilter(QObject *object, QEvent *event)
{
    // Catch status tip events
    if (event->type() == QEvent::StatusTip)
    {
        // Prevent adding text from setStatusTip(), if we currently use the status bar for displaying other stuff
        if (progressBarLabel->isVisible() || progressBar->isVisible())
            return true;
    }
    if (object == ui->pushButton_Overview && event->type() == QEvent::MouseButtonPress)
        gotoOverviewPage();
    if (object == labelOnionAddress && event->type() == QEvent::MouseButtonPress)
    {
        QString addr = labelOnionAddress->text();
        if (!addr.isEmpty())
        {
            QApplication::clipboard()->setText(addr);
            QToolTip::showText(QCursor::pos(), tr("Copied!"), labelOnionAddress);
        }
        return true;
    }
    if (object == labelTorIcon && event->type() == QEvent::MouseButtonPress)
    {
        showTorStatus();
        return true;
    }
    if (object == labelI2PAddress && event->type() == QEvent::MouseButtonPress)
    {
        QString addr = labelI2PAddress->text();
        if (!addr.isEmpty())
        {
            QApplication::clipboard()->setText(addr);
            QToolTip::showText(QCursor::pos(), tr("Copied!"), labelI2PAddress);
        }
        return true;
    }
    return QMainWindow::eventFilter(object, event);
}

void TrianglesGUI::resizeEvent(QResizeEvent *e)
{
    updateMask();
    QMainWindow::resizeEvent(e);
}

void TrianglesGUI::paintEvent(QPaintEvent *e)
{
    Q_UNUSED(e);

    updateMask();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing); // we need this in order to get correct rounded corners
    painter.setPen(QPen(QBrush(Qt::black), 2.0));
    painter.setBrush(QBrush(QColor(0, 140, 0)));

    QMainWindow::paintEvent(e);
}

void TrianglesGUI::updateMask()
{
    // main form mask
    _mask = QBitmap(size());
    _mask.clear();
    {
        QPainter painter(&_mask);
        painter.fillRect(rect(), Qt::color1);
        painter.drawImage(0, 0, QImage("://res/mask0.png"));
        painter.end();
    }
    setMask(_mask);

    // logo widget corner
    _logoWidgetMask = QBitmap(ui->wHeader->size());
    _logoWidgetMask.clear();

    {
        QPainter painter(&_logoWidgetMask);
        painter.fillRect(ui->wHeader->rect(), Qt::color1);
        painter.drawImage(0, 0, QImage("://res/mask1.png"));
        painter.end();
    }
    ui->wHeader->setMask(_logoWidgetMask);
}

void TrianglesGUI::handleURI(QString strURI)
{
    // URI has to be valid
    ensureSendCoinsPage();
    if (sendCoinsPage->handleURI(strURI))
    {
        showNormalIfMinimized();
        gotoSendCoinsPage();
    }
    else
        notificator->notify(Notificator::Warning, tr("URI handling"), tr("URI can not be parsed! This can be caused by an invalid TRI address or malformed URI parameters."));
}

void TrianglesGUI::menuFileRequested()
{
    QMenu menu(this);
    QAction* home = menu.addAction(QIcon(":/menu_16/overview"), tr("&Overview").remove('&'));
    QAction* commonAndNetwork = menu.addAction(QIcon(":/menu_16/options"), tr("Options"));
    QAction* qaBackupWallet = menu.addAction(QIcon(":/menu_16/backup"), tr("Backup Wallet"));
    QAction* exportData = menu.addAction(QIcon(":/menu_16/export"), tr("&Export...").remove('&').remove("..."));
    QAction* exitApp = menu.addAction(QIcon(":/menu_16/exit"), tr("E&xit").remove('&'));

    QPoint poz = QCursor::pos();
    if (QWidget* w = qobject_cast<QWidget*>(sender()))
        poz = w->mapToGlobal(w->rect().bottomLeft());

    QAction* selected = menu.exec(poz);
    if (!selected)
        return;

    if (selected == home)
    {
        gotoOverviewPage();
    }
    else if (selected == commonAndNetwork)
    {
        optionsClicked();
    }
    else if (selected == qaBackupWallet) {
        this->backupWallet();
    }
    else if (selected == exportData)
    {
        if (centralWidget->currentWidget() == transactionsPage)
        {
            transactionView->exportClicked();
        } else if (centralWidget->currentWidget() == addressBookPage)
        {
            addressBookPage->exportClicked();
        } else if (centralWidget->currentWidget() == receiveCoinsPage)
        {
            receiveCoinsPage->exportClicked();
        }
    }
    else if (selected == exitApp)
    {
        qApp->quit();
    }
}

void TrianglesGUI::openRPCConsole()
{
    ensureRPCConsole();
    rpcConsole->show();
}

void TrianglesGUI::menuOperationsRequested()
{
    QMenu menu(this);
    QAction* send = menu.addAction(QIcon(":/menu_16/send"), tr("Send Triangles"));
    QAction* receive = menu.addAction(QIcon(":/menu_16/receive"), tr("Receive Triangles"));
    QAction* transactions = menu.addAction(QIcon(":/menu_16/transactions"), tr("&Transactions").remove('&'));
    QAction* addressBook = menu.addAction(QIcon(":/menu_16/addressbook"), tr("&Address Book").remove('&'));
    QAction* encryptWallet = menu.addAction(QIcon(":/menu_16/lock"), tr("&Encrypt Wallet...").remove('&').remove("..."));
    QAction* unlockWalletStaking = menu.addAction(QIcon(":/menu_16/unlock"), tr("&Unlock Wallet...").remove('&').remove("..."));
    QAction* lockWallet = menu.addAction(QIcon(":/menu_16/lock"), tr("&Lock Wallet...").remove('&').remove("..."));
    QAction* changePassword = menu.addAction(QIcon(":/menu_16/passphrase"), tr("&Change Passphrase...").remove('&').remove("..."));
    QAction* hdSeed = menu.addAction(QIcon(":/menu_16/passphrase"), tr("Seed Phrase (HD Backup)..."));
    QAction* signMessage = menu.addAction(QIcon(":/menu_16/sign"), tr("Sign &message...").remove('&').remove("..."));
    QAction* verifySignature = menu.addAction(QIcon(":/menu_16/verify"), tr("&Verify message...").remove('&').remove("..."));

    if (!walletModel->getEncryptionStatus() == WalletModel::Unencrypted)
        encryptWallet->setVisible(false);

    if (walletModel->getEncryptionStatus() == WalletModel::Unlocked || walletModel->getEncryptionStatus() == WalletModel::Unencrypted)
        unlockWalletStaking->setVisible(false);

    if (walletModel->getEncryptionStatus() == WalletModel::Locked || walletModel->getEncryptionStatus() == WalletModel::Unencrypted)
        lockWallet->setVisible(false);

    if (walletModel->getEncryptionStatus() == WalletModel::Unencrypted)
        changePassword->setVisible(false);


    QPoint poz = QCursor::pos();
    if (QWidget* w = qobject_cast<QWidget*>(sender()))
        poz = w->mapToGlobal(w->rect().bottomLeft());

    QAction* selected = menu.exec(poz);
    if (!selected)
        return;

    if (selected == send)
    {
        gotoSendCoinsPage();
    }
    else if (selected == receive)
    {
        gotoReceiveCoinsPage();
    }
    else if (selected == transactions)
    {
        gotoHistoryPage();
    }
    else if (selected == addressBook)
    {
        gotoAddressBookPage();
    }
    else if (selected == encryptWallet)
    {
        if (walletModel->getEncryptionStatus() == WalletModel::Unencrypted)
            this->encryptWallet(true);
    }
    else if (selected == unlockWalletStaking)
    {
        if (walletModel->getEncryptionStatus() == WalletModel::Locked)
            this->unlockWalletStaking();
    }
    else if (selected == lockWallet)
    {
        if (walletModel->getEncryptionStatus() == WalletModel::Unlocked)
            this->lockWallet();
    }
    else if (selected == changePassword)
    {
        if (walletModel->getEncryptionStatus() == WalletModel::Unlocked || walletModel->getEncryptionStatus() == WalletModel::Locked)
            changePassphrase();
    }
    else if (selected == hdSeed)
    {
        hdSeedManager();
    }
    else if (selected == signMessage)
    {
        gotoSignMessageTab();
    }
    else if (selected == verifySignature)
    {
        gotoVerifyMessageTab();
    }
}
void TrianglesGUI::menuSettingsRequested()
{
    QMenu menu(this);
    QAction* debugWindow = menu.addAction(QIcon(":/menu_16/debug"),tr("&Debug window").remove('&'));
    QAction* about = menu.addAction(QIcon(":/menu_16/triangles_menu"),tr("&About Cryptographic Triangles Classic").remove('&'));    

    QPoint poz = QCursor::pos();
    if (QWidget* w = qobject_cast<QWidget*>(sender()))
        poz = w->mapToGlobal(w->rect().bottomLeft());

    QAction* selected = menu.exec(poz);
    if (!selected)
        return;


    if (selected == about)
    {
        aboutClicked();
    } else if (selected == debugWindow)
    {
        on_bHelp_clicked();
    }
}
void TrianglesGUI::setEncryptionStatus(int status)
{
    switch(status)
    {
    case WalletModel::Unencrypted:
        labelEncryptionIcon->hide();
        encryptWalletAction->setChecked(false);
        changePassphraseAction->setEnabled(false);
        unlockWalletStakingAction->setVisible(false);
        lockWalletAction->setVisible(false);
        encryptWalletAction->setEnabled(true);
        break;
    case WalletModel::Unlocked:
        labelEncryptionIcon->show();
        labelEncryptionIcon->setPixmap(QIcon(":/icons/lock_open").pixmap(STATUSBAR_ICONSIZE,STATUSBAR_ICONSIZE));
        if (fWalletUnlockStakingOnly) {
            labelEncryptionIcon->setToolTip(tr("Wallet is <b>encrypted</b> and currently <b>unlocked for staking</b>"));
        }
        else {
            labelEncryptionIcon->setToolTip(tr("Wallet is <b>encrypted</b> and currently <b>unlocked</b>"));
        }
        encryptWalletAction->setChecked(true);
        changePassphraseAction->setEnabled(true);
        unlockWalletStakingAction->setVisible(false);
        lockWalletAction->setVisible(true);
        encryptWalletAction->setEnabled(false); // TODO: decrypt currently not supported
        break;
    case WalletModel::Locked:
        labelEncryptionIcon->show();
        labelEncryptionIcon->setPixmap(QIcon(":/icons/lock_closed").pixmap(STATUSBAR_ICONSIZE,STATUSBAR_ICONSIZE));
        labelEncryptionIcon->setToolTip(tr("Wallet is <b>encrypted</b> and currently <b>locked</b>"));
        encryptWalletAction->setChecked(true);
        changePassphraseAction->setEnabled(true);
        unlockWalletStakingAction->setVisible(true);
        lockWalletAction->setVisible(false);
        encryptWalletAction->setEnabled(false); // TODO: decrypt currently not supported
        break;
    }
}



void TrianglesGUI::encryptWallet(bool status)
{
    if(!walletModel)
        return;
    AskPassphraseDialog dlg(status ? AskPassphraseDialog::Encrypt:
                                     AskPassphraseDialog::Decrypt, this);
    dlg.setModel(walletModel);
    dlg.exec();

    setEncryptionStatus(walletModel->getEncryptionStatus());
}

void TrianglesGUI::backupWallet()
{
    QString saveDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QString filename = QFileDialog::getSaveFileName(this, tr("Backup Wallet"), saveDir, tr("Wallet Data (*.dat)"));
    if(!filename.isEmpty()) {
        if(!walletModel->backupWallet(filename)) {
            QMessageBox::warning(this, tr("Backup failed"), tr("There was an error trying to save the wallet data to the new location."));
        }
        else
            QMessageBox::information(this, tr("Backup successful"), tr("The wallet data was successfully saved to the new location."));
    }
}

void TrianglesGUI::changePassphrase()
{
    AskPassphraseDialog dlg(AskPassphraseDialog::ChangePass, this);
    dlg.setModel(walletModel);
    dlg.exec();
}

void TrianglesGUI::hdSeedManager()
{
    if (!walletModel)
        return;
    HDSeedDialog dlg(this);
    dlg.setModel(walletModel);
    dlg.exec();
}


void TrianglesGUI::unlockWalletStaking()
{
    if(!walletModel)
        return;
    // Unlock wallet when requested by wallet model
    if(walletModel->getEncryptionStatus() == WalletModel::Locked)
    {
        AskPassphraseDialog dlg(AskPassphraseDialog::UnlockStaking, this);
        dlg.setModel(walletModel);
        dlg.exec();
    }
}



void TrianglesGUI::unlockWallet()
{
    if(!walletModel)
        return;
    // Unlock wallet when requested by wallet model
    if(walletModel->getEncryptionStatus() == WalletModel::Locked)
    {
        AskPassphraseDialog dlg(AskPassphraseDialog::Unlock, this);
        dlg.setModel(walletModel);
        dlg.exec();
    }
}

void TrianglesGUI::lockWallet()
{
    if(!walletModel)
        return;

    walletModel->setWalletLocked(true);
}

void TrianglesGUI::showNormalIfMinimized(bool fToggleHidden)
{
    // activateWindow() (sometimes) helps with keyboard focus on Windows
    if (isHidden())
    {
        show();
        activateWindow();
    }
    else if (isMinimized())
    {
        showNormal();
        activateWindow();
    }
    else if (GUIUtil::isObscured(this))
    {
        raise();
        activateWindow();
    }
    else if(fToggleHidden)
        hide();
}

void TrianglesGUI::toggleHidden()
{
    showNormalIfMinimized(true);
}


void TrianglesGUI::updateStakingIcon()
{
    // Read cached staking info computed by the staking thread.
    // No locks needed - these are volatile values written by the miner thread
    // and are display-only. This keeps the UI thread completely non-blocking.

    uint64_t nWeight = 0;
    bool fWalletLocked = false;
    bool fHasPeers = false;

    if (pwalletMain)
    {
        TRY_LOCK(pwalletMain->cs_wallet, lockWallet);
        if (lockWallet)
            fWalletLocked = pwalletMain->IsLocked();
        else
            return; // Skip this cycle, try again in 30 seconds

        // Use cached weight from the staking thread instead of computing on UI thread.
        // The staking thread updates this every ~500ms-1s loop iteration.
        nWeight = pwalletMain->nCachedStakeWeight;
    }

    {
        TRY_LOCK(cs_vNodes, lockNodes);
        if (lockNodes)
            fHasPeers = !vNodes.empty();
    }

    if (nLastCoinStakeSearchInterval && nWeight)
    {
        uint64_t nNetworkWeight = GetPoSKernelPS();
        unsigned nEstimateTime = nWeight > 0 ? nTargetSpacing * nNetworkWeight / nWeight : 0;

        QString text;
        if (nEstimateTime < 60)
            text = tr("%n second(s)", "", nEstimateTime);
        else if (nEstimateTime < 60*60)
            text = tr("%n minute(s)", "", nEstimateTime/60);
        else if (nEstimateTime < 24*60*60)
            text = tr("%n hour(s)", "", nEstimateTime/(60*60));
        else
            text = tr("%n day(s)", "", nEstimateTime/(60*60*24));

        labelStakingIcon->setPixmap(QIcon(":/icons/staking_on").pixmap(STATUSBAR_ICONSIZE,STATUSBAR_ICONSIZE));
        labelStakingIcon->setToolTip(tr("Staking.<br>Your weight is %1<br>Network weight is %2<br>Expected time to earn reward is %3").arg(nWeight).arg(nNetworkWeight).arg(text));
    }
    else
    {
        labelStakingIcon->setPixmap(QIcon(":/icons/staking_off").pixmap(STATUSBAR_ICONSIZE,STATUSBAR_ICONSIZE));
        if (fWalletLocked)
            labelStakingIcon->setToolTip(tr("Not staking because wallet is locked"));
        else if (!fHasPeers)
            labelStakingIcon->setToolTip(tr("Not staking because wallet is offline"));
        else if (IsInitialBlockDownload())
            labelStakingIcon->setToolTip(tr("Not staking because wallet is syncing"));
        else if (!nWeight)
            labelStakingIcon->setToolTip(tr("Not staking because you don't have mature coins"));
        else
            labelStakingIcon->setToolTip(tr("Not staking"));
    }
}

void TrianglesGUI::detectShutdown()
{
    if (ShutdownRequested())
        QMetaObject::invokeMethod(QCoreApplication::instance(), "quit", Qt::QueuedConnection);
}

void TrianglesGUI::updateOnionAddress()
{
    const auto status = CTorEmbedded::GetInstance()->GetStatus();
    std::string onionAddress;
    if (status.running && status.hiddenServiceEnabled) {
        onionAddress = CTorV3Manager::GetInstance()->GetWalletOnionAddress();
        if (onionAddress.empty())
            onionAddress = status.onionHostname;
    }
    const bool hasOnion = !onionAddress.empty();

    // V3 indicator — green when active, red when not
    if (hasOnion) {
        labelV3Icon->setStyleSheet("color: #00ff00; font-weight: bold;");
        labelV3Icon->setToolTip(tr("V3 Tor enabled"));
        labelV3Icon->setVisible(true);
    } else {
        labelV3Icon->setStyleSheet("color: #e32105; font-weight: bold;");
        labelV3Icon->setToolTip(tr("V3 Tor not active"));
        labelV3Icon->setVisible(true);
    }

    // Tor icon in the stacked address group — green when onion present, red when off
    if (hasOnion) {
        labelTorIcon->setStyleSheet("color: #00ff00; font-weight: bold;");
        labelTorIcon->setToolTip(tr("Tor V3 onion address available. Click for Tor status."));
        labelTorIcon->setVisible(true);
    } else {
        const auto& torError = status.lastError;
        labelTorIcon->setStyleSheet("color: #e32105; font-weight: bold;");
        labelTorIcon->setToolTip(torError.empty()
            ? tr("Tor V3 hidden service not active. Click for Tor status.")
            : tr("Tor V3 hidden service not active: %1. Click for Tor status.").arg(QString::fromStdString(torError)));
        labelTorIcon->setVisible(true);
    }

    // Onion address text — respects user preference
    if (clientModel && clientModel->getOptionsModel() &&
        !clientModel->getOptionsModel()->getShowOnionAddress()) {
        labelOnionAddress->setVisible(false);
        return;
    }

    if (!hasOnion) {
        labelOnionAddress->setVisible(false);
        return;
    }

    labelOnionAddress->setText(QString::fromStdString(onionAddress));
    labelOnionAddress->setToolTip(tr("This wallet's Tor .onion address. Click to copy."));
    labelOnionAddress->setVisible(true);
}

void TrianglesGUI::showTorStatus()
{
    updateOnionAddress();
    const auto status = CTorEmbedded::GetInstance()->GetStatus();
    QString onion;
    if (status.running && status.hiddenServiceEnabled && labelOnionAddress->isVisible())
        onion = labelOnionAddress->text();
    const bool hasOnion = !onion.isEmpty();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Tor Status"));
    dlg.setMinimumWidth(560);
    QVBoxLayout *layout = new QVBoxLayout(&dlg);
    QFormLayout *form = new QFormLayout;
    form->addRow(tr("Embedded Tor:"), new QLabel(status.running ? tr("Running") : tr("Not running")));
    form->addRow(tr("Hidden service:"), new QLabel(!status.running ? tr("Unavailable: Tor is stopped")
        : !status.hiddenServiceEnabled ? tr("Disabled")
        : hasOnion ? tr("Address available (reachability not checked)") : tr("No address shown")));
    QLineEdit *onionEdit = new QLineEdit(onion);
    onionEdit->setReadOnly(true);
    onionEdit->setPlaceholderText(tr("Not available yet"));
    form->addRow(tr("Onion address:"), onionEdit);
    form->addRow(tr("SOCKS5 proxy:"), new QLabel(status.running ? QString("127.0.0.1:%1").arg(status.socksPort) : tr("Unavailable")));
    form->addRow(tr("Hidden service port:"), new QLabel(status.hiddenServiceEnabled ? QString::number(status.hiddenServicePort) : tr("Disabled")));
    form->addRow(tr("Connections:"), new QLabel(clientModel ? QString::number(clientModel->getNumConnections()) : tr("unknown")));
    if (!status.lastError.empty()) {
        auto *error = new QLabel(QString::fromStdString(status.lastError));
        error->setTextFormat(Qt::PlainText);
        error->setWordWrap(true);
        form->addRow(tr("Last Tor error:"), error);
    }
    layout->addLayout(form);

    QPushButton *copy = new QPushButton(tr("Copy onion address"), &dlg);
    copy->setEnabled(hasOnion);
    connect(copy, &QPushButton::clicked, &dlg, [onionEdit]() {
        QApplication::clipboard()->setText(onionEdit->text());
    });
    layout->addWidget(copy);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    dlg.exec();
}

void TrianglesGUI::updateI2PAddress()
{
    std::string i2pAddress = CI2PEmbedded::GetInstance()->GetI2PAddress();
    bool hasI2P = CI2PEmbedded::GetInstance()->IsRunning() && !i2pAddress.empty();

    // I2P indicator — green when on, red when off
    if (hasI2P) {
        labelI2PIcon->setStyleSheet("color: #00ff00; font-weight: bold;");
        labelI2PIcon->setToolTip(tr("I2P router active"));
        labelI2PIcon->setVisible(true);
    } else if (CI2PEmbedded::GetInstance()->IsRunning()) {
        labelI2PIcon->setStyleSheet("color: #aaaa00; font-weight: bold;");
        labelI2PIcon->setToolTip(tr("I2P router running (building tunnels...)"));
        labelI2PIcon->setVisible(true);
    } else {
        labelI2PIcon->setStyleSheet("color: #e32105; font-weight: bold;");
        labelI2PIcon->setToolTip(tr("I2P not active"));
        labelI2PIcon->setVisible(true);
    }

    // I2P address text
    if (!hasI2P) {
        labelI2PAddress->setVisible(false);
        return;
    }
    labelI2PAddress->setText(QString::fromStdString(i2pAddress));
    labelI2PAddress->setToolTip(tr("This node's I2P .b32.i2p address. Click to copy."));
    labelI2PAddress->setVisible(true);
}

void TrianglesGUI::updateHDStatus()
{
    // Red (#e32105 — TRI brand color) when HD is enabled, grey when not.
    // Placed next to the lock icon as a wallet-capability indicator.
    if (!labelHdIcon) return;

    bool fHD = false;
    if (walletModel) {
        fHD = walletModel->hdEnabled();
    }

    if (fHD) {
        // Both letters outlined in the brand red, 3px stroke (matches the
        // triangles beside it).
        labelHdIcon->setOutlineColor(QColor("#e32105"));
        labelHdIcon->setOutlineWidth(3);
        labelHdIcon->setToolTip(tr("HD wallet: BIP39 seed active. Backup your seed phrase — individual keys alone will not restore this wallet."));
    } else {
        // Greyed-out (dim) badge until the user runs hdnew.
        labelHdIcon->setOutlineColor(QColor("#555555"));
        labelHdIcon->setOutlineWidth(3);
        labelHdIcon->setToolTip(tr("Non-HD wallet: backup each address key separately. Use hdnew to upgrade to an HD seed."));
    }
    labelHdIcon->setText(QStringLiteral("HD"));
    labelHdIcon->setVisible(true);
}

void TrianglesGUI::on_bHelp_clicked()
{    
    ensureRPCConsole();
    rpcConsole->show();
}
