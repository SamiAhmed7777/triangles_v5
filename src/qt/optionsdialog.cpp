#include "optionsdialog.h"
#include "ui_optionsdialog.h"

#include "trianglesunits.h"
#include "monitoreddatamapper.h"
#include "netbase.h"
#include "optionsmodel.h"
#include "dialog_move_handler.h"

#include "init.h"
#include "util.h"
#include "clientversion.h"
#include "updateclient.h"

#include <filesystem>

#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QIntValidator>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QRegExp>
#include <QRegExpValidator>
#include <QSettings>

OptionsDialog::OptionsDialog(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::OptionsDialog),
    model(0),
    mapper(0),
    fRestartWarningDisplayed_Proxy(false),
    fRestartWarningDisplayed_Lang(false),
    fProxyIpValid(true),
    dataDirPath(0),
    dataDirFreeSpaceLabel(0)
{
    ui->setupUi(this);
    setWindowFlags(Qt::CustomizeWindowHint | Qt::FramelessWindowHint | Qt::Window);
    ui->wCaption->installEventFilter(new DialogMoveHandler(this));

    /* Data Directory section in Main tab */
    m_currentDataDir = QString::fromStdString(GetDataDir(false).string());
    m_pendingDataDir.clear();

    QGroupBox *groupDataDir = new QGroupBox(tr("Data Directory"), this);
    groupDataDir->setStyleSheet(
        "QGroupBox { border: 1px solid #3d0e04; margin-top: 8px; padding-top: 16px; color: #e32105; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 3px; }");

    QVBoxLayout *dataDirLayout = new QVBoxLayout(groupDataDir);

    QHBoxLayout *dataDirPathLayout = new QHBoxLayout();
    dataDirPath = new QLineEdit(m_currentDataDir, groupDataDir);
    dataDirPath->setReadOnly(true);
    dataDirPath->setStyleSheet("QLineEdit { background-color: #1c1c1c; border: 1px solid #e32105; color: #e32105; padding: 2px; }");

    QPushButton *dataDirBrowseButton = new QPushButton(tr("Browse..."), groupDataDir);
    dataDirBrowseButton->setStyleSheet(
        "QPushButton { background-color: #000; color: #e32105; border: 1px solid #e32105; padding: 2px 12px; min-height: 20px; }"
        "QPushButton:hover { background-color: #3d0e04; }"
        "QPushButton:pressed:flat { color: #000; background-color: #e32105; }");

    dataDirPathLayout->addWidget(dataDirPath);
    dataDirPathLayout->addWidget(dataDirBrowseButton);
    dataDirLayout->addLayout(dataDirPathLayout);

    dataDirFreeSpaceLabel = new QLabel(groupDataDir);
    dataDirFreeSpaceLabel->setStyleSheet("color: #999; font-size: 11px;");
    dataDirLayout->addWidget(dataDirFreeSpaceLabel);

    // Insert into Main tab layout, before the vertical spacer (last item)
    QVBoxLayout *mainTabLayout = qobject_cast<QVBoxLayout*>(ui->tabWidget->widget(0)->layout());
    if (mainTabLayout) {
        int spacerIndex = mainTabLayout->count() - 1; // vertical spacer is last
        mainTabLayout->insertWidget(spacerIndex, groupDataDir);
    }

    connect(dataDirBrowseButton, SIGNAL(clicked()), this, SLOT(on_dataDirBrowseButton_clicked()));
    updateDataDirFreeSpace();

    /* Authenticated software updates section (TUF metadata via the native
       tri-update-verifier helper). Install is explicit; restart-install is
       disabled pending independent review. */
    const QString installedVersion = QString("%1.%2.%3.%4")
        .arg(CLIENT_VERSION_MAJOR).arg(CLIENT_VERSION_MINOR)
        .arg(CLIENT_VERSION_REVISION).arg(CLIENT_VERSION_BUILD);
    update::UpdateManager::Config updCfg = update::UpdateManager::defaultConfig(
        QString::fromStdString(GetDataDir().string()),
        QCoreApplication::applicationDirPath(),
        installedVersion);
    m_updateMgr = new update::UpdateManager(updCfg, this);
    m_updateMgr->loadState();
    m_updateStagedPath.clear();

    QGroupBox *groupUpdates = new QGroupBox(tr("Software Updates"), this);
    groupUpdates->setStyleSheet(
        "QGroupBox { border: 1px solid #3d0e04; margin-top: 8px; padding-top: 16px; color: #e32105; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 3px; }");
    QVBoxLayout *updLayout = new QVBoxLayout(groupUpdates);
    m_updateStatusLabel = new QLabel(groupUpdates);
    m_updateStatusLabel->setWordWrap(true);
    m_updateStatusLabel->setStyleSheet("color: #999; font-size: 11px;");
    if (!QFileInfo::exists(updCfg.trustRoot)) {
        m_updateStatusLabel->setText(
            tr("Managed updates unavailable: no trusted update root installed in this build."));
    } else {
        m_updateStatusLabel->setText(
            tr("Current version: %1. Checks use authenticated TUF metadata.").arg(installedVersion));
    }
    updLayout->addWidget(m_updateStatusLabel);

    QHBoxLayout *updBtns = new QHBoxLayout();
    QPushButton *checkBtn = new QPushButton(tr("Check for updates"), groupUpdates);
    m_updateDownloadButton = new QPushButton(tr("Download update"), groupUpdates);
    m_updateInstallButton = new QPushButton(tr("Install downloaded update"), groupUpdates);
    QPushButton *restoreBtn = new QPushButton(tr("Restore previous version"), groupUpdates);
    m_updateDownloadButton->setEnabled(false);
    m_updateInstallButton->setEnabled(false);
    updBtns->addWidget(checkBtn);
    updBtns->addWidget(m_updateDownloadButton);
    updBtns->addWidget(m_updateInstallButton);
    updBtns->addWidget(restoreBtn);
    updLayout->addLayout(updBtns);

    m_updateBackgroundCheck = new QCheckBox(
        tr("Download updates in the background (install stays manual)"), groupUpdates);
    m_updateBackgroundCheck->setChecked(m_updateMgr->backgroundDownload());
    updLayout->addWidget(m_updateBackgroundCheck);
    QCheckBox *restartCheck = new QCheckBox(
        tr("Install updates on restart (disabled pending independent review)"), groupUpdates);
    restartCheck->setEnabled(false);
    updLayout->addWidget(restartCheck);

    if (mainTabLayout) {
        int spacerIndex = mainTabLayout->count() - 1;
        mainTabLayout->insertWidget(spacerIndex, groupUpdates);
    }

    connect(m_updateBackgroundCheck, &QCheckBox::toggled, this, [this](bool on) {
        QString err;
        if (!m_updateMgr->setBackgroundDownload(on, &err))
            m_updateStatusLabel->setText(tr("Update preference: %1").arg(err));
    });
    connect(checkBtn, &QPushButton::clicked, this, [this]() {
        update::Release rel;
        bool available = false;
        QString err;
        m_updateStatusLabel->setText(tr("Checking authenticated update metadata..."));
        QCoreApplication::processEvents();
        if (!m_updateMgr->checkForUpdates(&rel, &available, &err)) {
            m_updateStatusLabel->setText(tr("Update check failed: %1").arg(err));
            m_updateDownloadButton->setEnabled(false);
            return;
        }
        if (!available) {
            m_updateStatusLabel->setText(tr("Up to date."));
            m_updateDownloadButton->setEnabled(false);
            return;
        }
        m_updateStatusLabel->setText(
            tr("Update %1 is available (authenticated TUF metadata).").arg(rel.versionString));
        m_updateDownloadButton->setEnabled(true);
        m_updateInstallButton->setEnabled(false);
        if (m_updateMgr->backgroundDownload()) {
            m_updateStatusLabel->setText(
                tr("Downloading %1 in the background...").arg(rel.versionString));
            m_updateMgr->startDownload(rel);
        }
    });
    connect(m_updateDownloadButton, &QPushButton::clicked, this, [this]() {
        m_updateStagedPath.clear();
        m_updateInstallButton->setEnabled(false);
        m_updateStatusLabel->setText(tr("Downloading and verifying update..."));
        m_updateMgr->startDownload(m_updateMgr->lastRelease());
    });
    connect(m_updateMgr, &update::UpdateManager::downloadProgress, this,
            [this](quint64 received, quint64 total) {
        m_updateStatusLabel->setText(
            tr("Downloading update: %1 / %2 bytes").arg(received).arg(total));
    });
    connect(m_updateMgr, &update::UpdateManager::downloadFinished, this,
            [this](bool ok, const QString &pathOrError) {
        if (!ok) {
            m_updateStatusLabel->setText(tr("Update download failed: %1").arg(pathOrError));
            m_updateInstallButton->setEnabled(false);
            return;
        }
        m_updateStagedPath = pathOrError;
        m_updateStatusLabel->setText(
            tr("Update verified and staged. Install to restart the wallet."));
        m_updateInstallButton->setEnabled(true);
    });
    connect(m_updateInstallButton, &QPushButton::clicked, this, [this]() {
        if (m_updateStagedPath.isEmpty())
            return;
        if (QMessageBox::question(this, tr("Install update"),
                tr("Install the verified update now? Wallet and blockchain data are not modified."),
                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes)
            return;
        QString err;
        if (!m_updateMgr->installUpdate(m_updateStagedPath,
                QCoreApplication::applicationFilePath(),
                false, false, false, false, &err)) {
            m_updateStatusLabel->setText(tr("Install failed: %1").arg(err));
            return;
        }
        m_updateStatusLabel->setText(
            tr("Update installed. Restart the wallet to use the new version."));
    });
    connect(restoreBtn, &QPushButton::clicked, this, [this]() {
        if (QMessageBox::question(this, tr("Restore previous version"),
                tr("Restore the previous wallet executable? The update high-water mark is kept."),
                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes)
            return;
        QString err;
        if (!m_updateMgr->rollback(QCoreApplication::applicationFilePath(), &err)) {
            m_updateStatusLabel->setText(tr("Restore failed: %1").arg(err));
            return;
        }
        m_updateStatusLabel->setText(
            tr("Previous version restored. Restart the wallet to use it."));
    });

    /* Network elements init */
#ifndef USE_UPNP
    ui->mapPortUpnp->setEnabled(false);
#endif

    ui->proxyIp->setEnabled(false);
    ui->proxyPort->setEnabled(false);
    ui->proxyPort->setValidator(new QIntValidator(1, 65535, this));
    ui->connectSocks->setText(tr("&Use Tor (SOCKS5):"));

    ui->socksVersion->setEnabled(false);
    ui->socksVersion->addItem("5", 5);
    ui->socksVersion->addItem("4", 4);
    ui->socksVersion->setCurrentIndex(0);

    connect(ui->connectSocks, SIGNAL(toggled(bool)), ui->proxyIp, SLOT(setEnabled(bool)));
    connect(ui->connectSocks, SIGNAL(toggled(bool)), ui->proxyPort, SLOT(setEnabled(bool)));
    connect(ui->connectSocks, SIGNAL(toggled(bool)), ui->socksVersion, SLOT(setEnabled(bool)));
    connect(ui->connectSocks, SIGNAL(clicked(bool)), this, SLOT(showRestartWarning_Proxy()));
    connect(ui->connectSocks, SIGNAL(toggled(bool)), this, SLOT(applyTorDefaults(bool)));

    ui->proxyIp->installEventFilter(this);

    /* Window elements init */
#ifdef Q_OS_MAC
    ui->tabWindow->setVisible(false);
#endif

    /* Display elements init */
    QDir translations(":translations");
    ui->lang->addItem(QString("(") + tr("default") + QString(")"), QVariant(""));
    foreach(const QString &langStr, translations.entryList())
    {
        QLocale locale(langStr);

        /** check if the locale name consists of 2 parts (language_country) */
        if(langStr.contains("_"))
        {
#if QT_VERSION >= 0x040800
            /** display language strings as "native language - native country (locale name)", e.g. "Deutsch - Deutschland (de)" */
            ui->lang->addItem(locale.nativeLanguageName() + QString(" - ") + locale.nativeCountryName() + QString(" (") + langStr + QString(")"), QVariant(langStr));
#else
            /** display language strings as "language - country (locale name)", e.g. "German - Germany (de)" */
            ui->lang->addItem(QLocale::languageToString(locale.language()) + QString(" - ") + QLocale::countryToString(locale.country()) + QString(" (") + langStr + QString(")"), QVariant(langStr));
#endif
        }
        else
        {
#if QT_VERSION >= 0x040800
            /** display language strings as "native language (locale name)", e.g. "Deutsch (de)" */
            ui->lang->addItem(locale.nativeLanguageName() + QString(" (") + langStr + QString(")"), QVariant(langStr));
#else
            /** display language strings as "language (locale name)", e.g. "German (de)" */
            ui->lang->addItem(QLocale::languageToString(locale.language()) + QString(" (") + langStr + QString(")"), QVariant(langStr));
#endif
        }
    }

    ui->unit->setModel(new TrianglesUnits(this));

    /* Widget-to-option mapper */
    mapper = new MonitoredDataMapper(this);
    mapper->setSubmitPolicy(QDataWidgetMapper::ManualSubmit);
    mapper->setOrientation(Qt::Vertical);

    /* enable apply button when data modified */
    connect(mapper, SIGNAL(viewModified()), this, SLOT(enableApplyButton()));
    /* disable apply button when new data loaded */
    connect(mapper, SIGNAL(currentIndexChanged(int)), this, SLOT(disableApplyButton()));
    /* setup/change UI elements when proxy IP is invalid/valid */
    connect(this, SIGNAL(proxyIpValid(QValidatedLineEdit *, bool)), this, SLOT(handleProxyIpValid(QValidatedLineEdit *, bool)));
}

OptionsDialog::~OptionsDialog()
{
    delete ui;
}

void OptionsDialog::setModel(OptionsModel *model)
{
    this->model = model;

    if(model)
    {
        connect(model, SIGNAL(displayUnitChanged(int)), this, SLOT(updateDisplayUnit()));

        mapper->setModel(model);
        setMapper();
        mapper->toFirst();
    }

    /* update the display unit, to not use the default ("TRI") */
    updateDisplayUnit();

    /* warn only when language selection changes by user action (placed here so init via mapper doesn't trigger this) */
    connect(ui->lang, SIGNAL(valueChanged()), this, SLOT(showRestartWarning_Lang()));

    /* disable apply button after settings are loaded as there is nothing to save */
    disableApplyButton();
}

void OptionsDialog::setMapper()
{
    /* Main */
    mapper->addMapping(ui->transactionFee, OptionsModel::Fee);
    mapper->addMapping(ui->reserveBalance, OptionsModel::ReserveBalance);
    mapper->addMapping(ui->trianglesAtStartup, OptionsModel::StartAtStartup);
    mapper->addMapping(ui->detachDatabases, OptionsModel::DetachDatabases);

    /* Network */
    mapper->addMapping(ui->mapPortUpnp, OptionsModel::MapPortUPnP);

    mapper->addMapping(ui->connectSocks, OptionsModel::ProxyUse);
    mapper->addMapping(ui->proxyIp, OptionsModel::ProxyIP);
    mapper->addMapping(ui->proxyPort, OptionsModel::ProxyPort);
    mapper->addMapping(ui->socksVersion, OptionsModel::ProxySocksVersion);

    /* Window */
#ifndef Q_OS_MAC
    mapper->addMapping(ui->minimizeToTray, OptionsModel::MinimizeToTray);
    mapper->addMapping(ui->minimizeOnClose, OptionsModel::MinimizeOnClose);
#endif

    /* Display */
    mapper->addMapping(ui->lang, OptionsModel::Language);
    mapper->addMapping(ui->unit, OptionsModel::DisplayUnit);
    mapper->addMapping(ui->displayAddresses, OptionsModel::DisplayAddresses);
    mapper->addMapping(ui->coinControlFeatures, OptionsModel::CoinControlFeatures);
    mapper->addMapping(ui->showOnionAddress, OptionsModel::ShowOnionAddress);
}

void OptionsDialog::enableApplyButton()
{
    ui->applyButton->setEnabled(true);
}

void OptionsDialog::disableApplyButton()
{
    ui->applyButton->setEnabled(false);
}

void OptionsDialog::enableSaveButtons()
{
    /* prevent enabling of the save buttons when data modified, if there is an invalid proxy address present */
    if(fProxyIpValid)
        setSaveButtonState(true);
}

void OptionsDialog::disableSaveButtons()
{
    setSaveButtonState(false);
}

void OptionsDialog::setSaveButtonState(bool fState)
{
    ui->applyButton->setEnabled(fState);
    ui->okButton->setEnabled(fState);
}

void OptionsDialog::on_okButton_clicked()
{
    mapper->submit();
    if (handleDataDirChange())
        return; // restart flow handles closing
    accept();
}

void OptionsDialog::on_cancelButton_clicked()
{
    reject();
}

void OptionsDialog::on_applyButton_clicked()
{
    mapper->submit();
    handleDataDirChange();
    disableApplyButton();
}

void OptionsDialog::showRestartWarning_Proxy()
{
    if(!fRestartWarningDisplayed_Proxy)
    {
        QMessageBox* msgBox = new QMessageBox(QMessageBox::Warning,
                                          tr("Warning"),
                                          tr("This setting will take effect after restarting Triangles!\n" "You shouldn't tamper with proxy settings unless you know exactly what you are doing!"),
                                          QMessageBox::Ok, this,
                                          Qt::FramelessWindowHint);
    
        msgBox->setIconPixmap(QPixmap(":/msgbox/warning"));
        msgBox->setStyleSheet("QMessageBox { border: 2px solid #e22104;}");
        msgBox->button(QMessageBox::Ok)->setStyleSheet("\
                          QMessageBox QPushButton {background-color: #000;color: #e32105;border: 1px solid #e32105;\
                              min-width: 120px;max-width: 120px;max-height: 20px;min-height: 20px;}\
                          QMessageBox QPushButton:hover {background-color: #3d0e04;}\
                          QMessageBox QPushButton:pressed:flat {color: #000;background-color: #e32105;}\
                          ");
        msgBox->exec();
                                  
        fRestartWarningDisplayed_Proxy = true;
    }
}

void OptionsDialog::showRestartWarning_Lang()
{
    if(!fRestartWarningDisplayed_Lang)
    {
        QMessageBox* msgBox = new QMessageBox(QMessageBox::Warning,
                                          tr("Warning"),
                                          tr("This setting will take effect after restarting Triangles!"),
                                          QMessageBox::Ok, this,
                                          Qt::FramelessWindowHint);
    

        msgBox->setIconPixmap(QPixmap(":/msgbox/warning"));
        msgBox->setStyleSheet("QMessageBox { border: 2px solid #e22104;}");
        msgBox->button(QMessageBox::Ok)->setStyleSheet("\
                          QMessageBox QPushButton {background-color: #000;color: #e32105;border: 1px solid #e32105;\
                              min-width: 120px;max-width: 120px;max-height: 20px;min-height: 20px;}\
                          QMessageBox QPushButton:hover {background-color: #3d0e04;}\
                          QMessageBox QPushButton:pressed:flat {color: #000;background-color: #e32105;}\
                          ");
        msgBox->exec();

        fRestartWarningDisplayed_Lang = true;
    }
}

void OptionsDialog::updateDisplayUnit()
{
    if(model)
    {
        /* Update transactionFee with the current unit */
        ui->transactionFee->setDisplayUnit(model->getDisplayUnit());
    }
}

void OptionsDialog::handleProxyIpValid(QValidatedLineEdit *object, bool fState)
{
    // this is used in a check before re-enabling the save buttons
    fProxyIpValid = fState;

    if(fProxyIpValid)
    {
        enableSaveButtons();
        ui->statusLabel->clear();
    }
    else
    {
        disableSaveButtons();
        object->setValid(fProxyIpValid);
        ui->statusLabel->setStyleSheet("QLabel { color: red; }");
        ui->statusLabel->setText(tr("The supplied proxy address is invalid."));
    }
}

void OptionsDialog::applyTorDefaults(bool enabled)
{
    if (!enabled)
        return;

    // One-click Tor mode: populate standard local Tor SOCKS settings.
    ui->proxyIp->setText("127.0.0.1");
    ui->proxyPort->setText("9050");
    ui->socksVersion->setCurrentIndex(ui->socksVersion->findData(5));
}

bool OptionsDialog::eventFilter(QObject *object, QEvent *event)
{
    if(event->type() == QEvent::FocusOut)
    {
        if(object == ui->proxyIp)
        {
            CService addr;
            /* Check proxyIp for a valid IPv4/IPv6 address and emit the proxyIpValid signal */
            emit proxyIpValid(ui->proxyIp, LookupNumeric(ui->proxyIp->text().toStdString().c_str(), addr));
        }
    }
    return QDialog::eventFilter(object, event);
}

void OptionsDialog::on_dataDirBrowseButton_clicked()
{
    QString dir = QFileDialog::getExistingDirectory(
        this, tr("Choose data directory"), m_currentDataDir);
    if (!dir.isEmpty() && dir != m_currentDataDir)
    {
        m_pendingDataDir = dir;
        dataDirPath->setText(dir);
        updateDataDirFreeSpace();
        enableApplyButton();
    }
}

void OptionsDialog::updateDataDirFreeSpace()
{
    namespace fs = std::filesystem;
    QString path = dataDirPath->text();
    fs::path fsPath(path.toStdString());
    try {
        while (!fsPath.empty() && !fs::exists(fsPath))
            fsPath = fsPath.parent_path();
        if (!fsPath.empty()) {
            fs::space_info si = fs::space(fsPath);
            double freeGB = (double)si.available / (1024.0 * 1024.0 * 1024.0);
            dataDirFreeSpaceLabel->setText(
                tr("Free space: %1 GB").arg(QString::number(freeGB, 'f', 2)));
        } else {
            dataDirFreeSpaceLabel->setText(tr("Cannot determine free space"));
        }
    } catch (const fs::filesystem_error &) {
        dataDirFreeSpaceLabel->setText(tr("Cannot determine free space"));
    }
}

quint64 OptionsDialog::calculateDirSize(const QString& path)
{
    namespace fs = std::filesystem;
    quint64 totalSize = 0;
    try {
        for (fs::recursive_directory_iterator it(path.toStdString()), end; it != end; ++it) {
            if (fs::is_regular_file(*it))
                totalSize += fs::file_size(*it);
        }
    } catch (...) {}
    return totalSize;
}

bool OptionsDialog::handleDataDirChange()
{
    if (m_pendingDataDir.isEmpty() || m_pendingDataDir == m_currentDataDir)
        return false;

    namespace fs = std::filesystem;
    fs::path destPath(m_pendingDataDir.toStdString());

    // Check destination is writable
    try {
        fs::create_directories(destPath);
    } catch (const fs::filesystem_error& e) {
        QMessageBox::critical(this, tr("Error"),
            tr("Cannot create directory: %1").arg(QString::fromStdString(e.what())));
        m_pendingDataDir.clear();
        dataDirPath->setText(m_currentDataDir);
        updateDataDirFreeSpace();
        return false;
    }

    // Check free space vs current data dir size
    quint64 dataDirSize = calculateDirSize(m_currentDataDir);
    try {
        fs::space_info si = fs::space(destPath);
        quint64 required = dataDirSize + (dataDirSize / 10); // 10% headroom
        if (si.available < required) {
            QMessageBox::critical(this, tr("Insufficient Space"),
                tr("The destination has %1 MB free but the data directory requires approximately %2 MB.")
                    .arg(si.available / (1024*1024))
                    .arg(required / (1024*1024)));
            m_pendingDataDir.clear();
            dataDirPath->setText(m_currentDataDir);
            updateDataDirFreeSpace();
            return false;
        }
    } catch (const fs::filesystem_error&) {
        // If we can't check space, proceed anyway
    }

    // Save migration state to QSettings
    QSettings settings;
    settings.setValue("strDataDirPrevious", m_currentDataDir);
    settings.setValue("strDataDir", m_pendingDataDir);
    settings.setValue("fPendingDataDirMigration", true);

    // Ask about restart
    QMessageBox msgBox(this);
    msgBox.setWindowFlags(Qt::FramelessWindowHint);
    msgBox.setWindowTitle(tr("Data Directory Changed"));
    msgBox.setText(tr("The data directory will be moved from:\n%1\n\nTo:\n%2\n\n"
                      "This will happen when the wallet restarts.")
                   .arg(m_currentDataDir).arg(m_pendingDataDir));
    msgBox.setIcon(QMessageBox::Information);
    msgBox.setIconPixmap(QPixmap(":/msgbox/information"));
    msgBox.setStyleSheet("QMessageBox { border: 2px solid #e32105; background-color: #000; color: #e32105; }");

    QPushButton *restartBtn = msgBox.addButton(tr("Restart Now"), QMessageBox::AcceptRole);
    QPushButton *laterBtn = msgBox.addButton(tr("Later"), QMessageBox::RejectRole);

    QString btnStyle =
        "QPushButton { background-color: #000; color: #e32105; border: 1px solid #e32105; "
        "min-width: 120px; max-width: 120px; max-height: 20px; min-height: 20px; }"
        "QPushButton:hover { background-color: #3d0e04; }"
        "QPushButton:pressed:flat { color: #000; background-color: #e32105; }";
    restartBtn->setStyleSheet(btnStyle);
    laterBtn->setStyleSheet(btnStyle);

    msgBox.exec();

    if (msgBox.clickedButton() == restartBtn) {
        performRestart();
        return true;
    }
    return false;
}

void OptionsDialog::performRestart()
{
    // Launch a new instance of ourselves
    QString exePath = QApplication::applicationFilePath();
    QStringList args = QApplication::arguments();
    args.removeFirst(); // remove argv[0]

    // Remove any existing -datadir argument so the new instance
    // reads strDataDir from QSettings and performs migration
    QMutableStringListIterator it(args);
    while (it.hasNext()) {
        QString arg = it.next();
        if (arg.startsWith("-datadir") || arg.startsWith("/datadir"))
            it.remove();
    }

    // Start new process detached so it survives our shutdown
    QProcess::startDetached(exePath, args);

    // Close dialog and trigger wallet shutdown
    accept();
    StartShutdown();
}
