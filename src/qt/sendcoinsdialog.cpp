#include "sendcoinsdialog.h"
#include "ui_sendcoinsdialog.h"

#include "init.h"
#include "walletmodel.h"
#include "addresstablemodel.h"
#include "addressbookpage.h"

#include "trianglesunits.h"
#include "addressbookpage.h"
#include "optionsmodel.h"
#include "sendcoinsentry.h"
#include "guiutil.h"
#include "askpassphrasedialog.h"

#include "coincontrol.h"
#include "coincontroldialog.h"
#include "tor/onion_v3.h"

#include <QMessageBox>
#include <QLocale>
#include <QApplication>
#include <QTextDocument>
#include <QScrollBar>
#include <QClipboard>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "base58.h"
#include "ens_record.h"
#include "util.h"

SendCoinsDialog::SendCoinsDialog(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::SendCoinsDialog),
    model(0),
    ensNameEdit(0),
    ensLookupButton(0),
    ensConfirmButton(0),
    ensUseButton(0),
    ensCancelButton(0),
    ensResultLabel(0),
    ensStatusLabel(0),
    ensProcess(0),
    ensTimer(0),
    ensStage(0)
{
    ui->setupUi(this);
    if (parent)
        setWindowFlags(Qt::Widget);
    else
        setWindowFlags(Qt::CustomizeWindowHint | Qt::FramelessWindowHint | Qt::Window);

#ifdef Q_OS_MAC // Icons on push buttons are very uncommon on Mac
    ui->addButton->setIcon(QIcon());
    ui->clearButton->setIcon(QIcon());
    ui->sendButton->setIcon(QIcon());
#endif

#if QT_VERSION >= 0x040700
    /* Do not move this to the XML file, Qt before 4.7 will choke on it */
    ui->lineEditCoinControlChange->setPlaceholderText(tr("Enter a TRI address (e.g. TXc7mPCNFFpinDonuSH5PNVY9S8nBcvGQm)"));
#endif

    addEntry();
    setupEnsPanel();

    connect(ui->addButton, SIGNAL(clicked()), this, SLOT(addEntry()));
    connect(ui->clearButton, SIGNAL(clicked()), this, SLOT(clear()));

    // Coin Control
    ui->lineEditCoinControlChange->setFont(GUIUtil::trianglesAddressFont());
    connect(ui->pushButtonCoinControl, SIGNAL(clicked()), this, SLOT(coinControlButtonClicked()));
    connect(ui->checkBoxCoinControlChange, SIGNAL(stateChanged(int)), this, SLOT(coinControlChangeChecked(int)));
    connect(ui->lineEditCoinControlChange, SIGNAL(textEdited(const QString &)), this, SLOT(coinControlChangeEdited(const QString &)));

    // Coin Control: clipboard actions
    QAction *clipboardQuantityAction = new QAction(tr("Copy quantity"), this);
    QAction *clipboardAmountAction = new QAction(tr("Copy amount"), this);
    QAction *clipboardFeeAction = new QAction(tr("Copy fee"), this);
    QAction *clipboardAfterFeeAction = new QAction(tr("Copy after fee"), this);
    QAction *clipboardBytesAction = new QAction(tr("Copy bytes"), this);
    QAction *clipboardPriorityAction = new QAction(tr("Copy priority"), this);
    QAction *clipboardLowOutputAction = new QAction(tr("Copy low output"), this);
    QAction *clipboardChangeAction = new QAction(tr("Copy change"), this);
    connect(clipboardQuantityAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardQuantity()));
    connect(clipboardAmountAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardAmount()));
    connect(clipboardFeeAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardFee()));
    connect(clipboardAfterFeeAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardAfterFee()));
    connect(clipboardBytesAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardBytes()));
    connect(clipboardPriorityAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardPriority()));
    connect(clipboardLowOutputAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardLowOutput()));
    connect(clipboardChangeAction, SIGNAL(triggered()), this, SLOT(coinControlClipboardChange()));
    ui->labelCoinControlQuantity->addAction(clipboardQuantityAction);
    ui->labelCoinControlAmount->addAction(clipboardAmountAction);
    ui->labelCoinControlFee->addAction(clipboardFeeAction);
    ui->labelCoinControlAfterFee->addAction(clipboardAfterFeeAction);
    ui->labelCoinControlBytes->addAction(clipboardBytesAction);
    ui->labelCoinControlPriority->addAction(clipboardPriorityAction);
    ui->labelCoinControlLowOutput->addAction(clipboardLowOutputAction);
    ui->labelCoinControlChange->addAction(clipboardChangeAction);

    fNewRecipientAllowed = true;
}

namespace {
QString ensEnv(const char *name)
{
    return QProcessEnvironment::systemEnvironment().value(QString::fromLatin1(name));
}

bool ensValidPin(const QString &pin);

bool ensFileHashMatches(const QString &path, const QString &expected, QString *error)
{
    if (expected.isEmpty()) return true;
    if (!ensValidPin(expected)) { *error = QObject::tr("Configured ENS runtime pin is not a valid SHA-256 hex digest."); return false; }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *error = QObject::tr("Bundled ENS runtime is missing or unreadable."); return false; }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f)) { *error = QObject::tr("Bundled ENS runtime could not be hashed."); return false; }
    const QString actual = QString::fromLatin1(hash.result().toHex());
    if (actual.compare(expected, Qt::CaseInsensitive) != 0) {
        *error = QObject::tr("Bundled ENS runtime hash does not match the configured pin.");
        return false;
    }
    return true;
}

bool ensCanonicalName(const QString &input, QString *out)
{
    const QString value = input.trimmed().toLower();
    if (value.isEmpty() || value.size() > 253 || !value.endsWith(".eth")) return false;
    const QStringList labels = value.split('.');
    if (labels.size() < 2) return false;
    for (const QString &label : labels) {
        if (label.isEmpty() || label.size() > 63 || label.startsWith('-') || label.endsWith('-') ||
            label.startsWith("xn--")) return false;
        for (const QChar c : label) {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
        }
    }
    *out = value;
    return true;
}

bool ensValidPin(const QString &pin)
{
    if (pin.size() != 64) return false;
    for (const QChar c : pin) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

int ensCompareDecimal(const QString &a, const QString &b)
{
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    if (a == b) return 0;
    return a < b ? -1 : 1;
}

bool ensValidDecimal(const QString &value)
{
    if (value.isEmpty() || value.size() > 78) return false;
    if (value.size() > 1 && value.at(0) == '0') return false;
    for (const QChar c : value) if (!c.isDigit()) return false;
    return true;
}

bool ensValidBlockHash(const QString &value)
{
    if (value.size() != 66 || !value.startsWith("0x")) return false;
    for (int i = 2; i < value.size(); ++i) {
        const QChar c = value.at(i);
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
} // namespace

void SendCoinsDialog::setupEnsPanel()
{
    QFrame *frame = new QFrame(ui->scrollAreaWidgetContents);
    frame->setObjectName("ensRecipientPanel");
    QVBoxLayout *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(6, 4, 6, 4);
    QLabel *title = new QLabel(tr("ENS recipient (.eth) — read-only lookup"), frame);
    layout->addWidget(title);
    QLabel *hint = new QLabel(tr("Optional: a separately configured trusted Ethereum provider sees your lookup. No transaction is sent."), frame);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    QHBoxLayout *row = new QHBoxLayout();
    ensNameEdit = new QLineEdit(frame);
    ensNameEdit->setPlaceholderText(tr("example.eth"));
    ensNameEdit->setMaxLength(253);
    ensLookupButton = new QPushButton(tr("Look up"), frame);
    ensCancelButton = new QPushButton(tr("Cancel"), frame);
    ensCancelButton->setVisible(false);
    row->addWidget(ensNameEdit, 1);
    row->addWidget(ensLookupButton);
    row->addWidget(ensCancelButton);
    layout->addLayout(row);
    ensResultLabel = new QLabel(frame);
    ensResultLabel->setWordWrap(true);
    ensResultLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ensResultLabel->setVisible(false);
    layout->addWidget(ensResultLabel);
    QHBoxLayout *actions = new QHBoxLayout();
    ensConfirmButton = new QPushButton(tr("Confirm address and recheck"), frame);
    ensConfirmButton->setVisible(false);
    ensUseButton = new QPushButton(tr("Use checked address"), frame);
    ensUseButton->setVisible(false);
    actions->addWidget(ensConfirmButton);
    actions->addWidget(ensUseButton);
    actions->addStretch(1);
    layout->addLayout(actions);
    ensStatusLabel = new QLabel(frame);
    ensStatusLabel->setWordWrap(true);
    layout->addWidget(ensStatusLabel);
    // Insert after the recipient entries, before the vertical spacer.
    ui->verticalLayout_2->insertWidget(1, frame);
    connect(ensLookupButton, SIGNAL(clicked()), this, SLOT(onEnsLookupClicked()));
    connect(ensConfirmButton, SIGNAL(clicked()), this, SLOT(onEnsConfirmClicked()));
    connect(ensUseButton, SIGNAL(clicked()), this, SLOT(onEnsUseClicked()));
    connect(ensCancelButton, SIGNAL(clicked()), this, SLOT(onEnsCancelClicked()));
    connect(ensNameEdit, SIGNAL(textEdited(const QString &)), this, SLOT(onEnsNameEdited()));
}

void SendCoinsDialog::ensInvalidate()
{
    if (ensProcess) return;
    ensCandidate = QJsonObject();
    ensCheckedAddress.clear();
    ensStage = 0;
    if (ensResultLabel) { ensResultLabel->clear(); ensResultLabel->setVisible(false); }
    if (ensStatusLabel) ensStatusLabel->clear();
    if (ensConfirmButton) ensConfirmButton->setVisible(false);
    if (ensUseButton) ensUseButton->setVisible(false);
}

void SendCoinsDialog::ensSetBusy(bool busy)
{
    if (ensNameEdit) ensNameEdit->setEnabled(!busy);
    if (ensLookupButton) ensLookupButton->setEnabled(!busy);
    if (ensCancelButton) ensCancelButton->setVisible(busy);
    if (ensConfirmButton) ensConfirmButton->setEnabled(!busy);
    if (ensUseButton) ensUseButton->setEnabled(!busy);
}

bool SendCoinsDialog::ensValidateCandidate(const QJsonObject &candidate, QString *addressOut, QString *errorOut)
{
    const QString name = candidate.value("name").toString();
    const QString address = candidate.value("address").toString();
    const QString record = candidate.value("record").toString();
    const QString blockNumber = candidate.value("blockNumber").toString();
    const QString blockHash = candidate.value("blockHash").toString();
    QString canonical;
    if (!ensCanonicalName(name, &canonical) || canonical != name ||
        address.isEmpty() || record.isEmpty() || !ensValidDecimal(blockNumber) || !ensValidBlockHash(blockHash) ||
        candidate.value("coinType").toInt() != 2223 || candidate.value("chainId").toInt() != 1) {
        *errorOut = tr("Invalid ENS candidate.");
        return false;
    }
    if (!record.startsWith("0x76a914") || !record.endsWith("88ac") || record.size() != 52) {
        *errorOut = tr("Only mainnet P2PKH ENS records are accepted by the desktop wallet.");
        return false;
    }
    const std::optional<triens::Base58Payload> payload = triens::ParseRecord(record.toStdString(), fTestNet);
    if (!payload || payload->at(0) != 65) { *errorOut = tr("Unsupported TRI ENS script record."); return false; }
    std::vector<unsigned char> bytes(payload->begin(), payload->end());
    const QString expected = QString::fromStdString(EncodeBase58Check(bytes));
    if (expected != address || (model && !model->validateAddress(address))) {
        *errorOut = tr("ENS record does not match the displayed TRI address.");
        return false;
    }
    *addressOut = address;
    return true;
}

void SendCoinsDialog::ensStartRequest(const QJsonObject &request, int stage)
{
    if (ensProcess) return;
    const QString rpc = ensEnv("TRI_ENS_RPC_URL");
    QString node = ensEnv("TRI_ENS_NODE");
    QString bridge = ensEnv("TRI_ENS_BRIDGE");
    if (node.isEmpty() || bridge.isEmpty()) {
        const QString dir = QCoreApplication::applicationDirPath() + "/ens-runtime/";
#ifdef Q_OS_WIN
        if (node.isEmpty()) node = dir + "node.exe";
#else
        if (node.isEmpty()) node = dir + "node";
#endif
        if (bridge.isEmpty()) bridge = dir + "ens-desktop.mjs";
    }
    const QFileInfo nodeInfo(node), bridgeInfo(bridge);
    const QString nodeName = nodeInfo.fileName();
    if (!nodeInfo.isAbsolute() || !bridgeInfo.isAbsolute() || !nodeInfo.isFile() || !bridgeInfo.isFile() ||
        !(nodeName == "node" || nodeName == "nodejs" || nodeName == "node.exe") ||
        bridgeInfo.suffix() != "mjs" || !rpc.startsWith("https://") || rpc.size() > 2048) {
        ensStatusLabel->setText(tr("Configure an explicit HTTPS ENS RPC endpoint and a trusted runtime."));
        ensSetBusy(false);
        return;
    }
    QString error;
    if (!ensFileHashMatches(node, ensEnv("TRI_ENS_NODE_SHA256"), &error) ||
        !ensFileHashMatches(bridge, ensEnv("TRI_ENS_BRIDGE_SHA256"), &error)) {
        ensStatusLabel->setText(error);
        ensSetBusy(false);
        return;
    }
    QProcessEnvironment env;
    env.insert("TRI_ENS_RPC_URL", rpc);
#ifdef Q_OS_WIN
    const QString systemRoot = ensEnv("SystemRoot");
    if (!systemRoot.isEmpty()) env.insert("SystemRoot", systemRoot);
#endif
    ensProcess = new QProcess(this);
    ensProcess->setProcessEnvironment(env);
    ensProcess->setStandardErrorFile(QProcess::nullDevice());
    ensStdout.clear();
    connect(ensProcess, &QProcess::readyReadStandardOutput, this, [this]() { onEnsStdoutReady(); });
    connect(ensProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) { onEnsProcessFinished(code, int(status)); });
    ensTimer = new QTimer(this);
    ensTimer->setSingleShot(true);
    connect(ensTimer, SIGNAL(timeout()), this, SLOT(onEnsTimeout()));
    ensProcess->start(node, QStringList() << bridge);
    if (!ensProcess->waitForStarted(2000)) {
        ensProcess->deleteLater(); ensProcess = 0;
        ensTimer->deleteLater(); ensTimer = 0;
        ensStatusLabel->setText(tr("Could not start the configured ENS bridge."));
        ensSetBusy(false);
        return;
    }
    ensProcess->write(QJsonDocument(request).toJson(QJsonDocument::Compact));
    ensProcess->closeWriteChannel();
    ensTimer->start(15000);
    ensStage = stage;
    ensSetBusy(true);
    ensStatusLabel->setText(stage == 1 ? tr("Looking up ENS name...") : tr("Rechecking ENS record..."));
}

void SendCoinsDialog::onEnsLookupClicked()
{
    if (ensProcess) return;
    QString name;
    if (!ensCanonicalName(ensNameEdit->text(), &name)) {
        ensStatusLabel->setText(tr("Enter a supported ASCII .eth name."));
        return;
    }
    ensRequestedName = name;
    ensCandidate = QJsonObject();
    ensOriginalCandidate = QJsonObject();
    ensCheckedAddress.clear();
    ensResultLabel->setVisible(false);
    ensConfirmButton->setVisible(false);
    ensUseButton->setVisible(false);
    QJsonObject req;
    req.insert("action", "lookup");
    req.insert("name", name);
    ensStartRequest(req, 1);
}

void SendCoinsDialog::onEnsConfirmClicked()
{
    if (ensProcess || ensCandidate.isEmpty()) return;
    QJsonObject req;
    req.insert("action", "recheck");
    req.insert("candidate", ensCandidate);
    ensUseButton->setVisible(false);
    ensStartRequest(req, 2);
}

void SendCoinsDialog::onEnsUseClicked()
{
    if (ensCheckedAddress.isEmpty() || ensStage != 4) return;
    SendCoinsEntry *entry = 0;
    if (ui->entries->count() > 0)
        entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(0)->widget());
    if (!entry) entry = addEntry();
    if (!entry) { ensStatusLabel->setText(tr("Could not add a recipient entry.")); return; }
    entry->setPayToAddress(ensCheckedAddress);
    ensStatusLabel->setText(tr("Checked ENS address placed in Send to."));
}

void SendCoinsDialog::onEnsCancelClicked()
{
    if (ensProcess) {
        ensProcess->kill();
        ensProcess->waitForFinished(1000);
        ensProcess->deleteLater(); ensProcess = 0;
    }
    if (ensTimer) { ensTimer->stop(); ensTimer->deleteLater(); ensTimer = 0; }
    ensSetBusy(false);
    ensStatusLabel->setText(tr("ENS lookup cancelled."));
}

void SendCoinsDialog::onEnsNameEdited()
{
    if (ensStage != 0 || ensProcess) ensInvalidate();
}

void SendCoinsDialog::onEnsTimeout()
{
    if (ensProcess) {
        ensProcess->kill();
        ensProcess->waitForFinished(1000);
        ensProcess->deleteLater(); ensProcess = 0;
    }
    if (ensTimer) { ensTimer->deleteLater(); ensTimer = 0; }
    ensSetBusy(false);
    ensStatusLabel->setText(tr("ENS lookup cancelled or timed out."));
}

void SendCoinsDialog::onEnsStdoutReady()
{
    if (!ensProcess) return;
    const QByteArray chunk = ensProcess->readAllStandardOutput();
    if (ensStdout.size() + chunk.size() > 4096) {
        ensStdout.clear();
        ensProcess->kill();
        ensProcess->waitForFinished(1000);
        ensProcess->deleteLater(); ensProcess = 0;
        if (ensTimer) { ensTimer->stop(); ensTimer->deleteLater(); ensTimer = 0; }
        ensSetBusy(false);
        ensStatusLabel->setText(tr("ENS bridge output exceeded the 4096-byte limit."));
        return;
    }
    ensStdout += chunk;
}

void SendCoinsDialog::onEnsProcessFinished(int exitCode, int exitStatus)
{
    if (!ensProcess) return;
    QProcess *proc = ensProcess;
    ensProcess = 0;
    if (ensTimer) { ensTimer->stop(); ensTimer->deleteLater(); ensTimer = 0; }
    const QByteArray out = ensStdout;
    ensStdout.clear();
    const bool normal = (exitStatus == QProcess::NormalExit);
    proc->deleteLater();
    ensSetBusy(false);
    if (!normal || exitCode != 0 || out.size() > 4096) {
        ensStatusLabel->setText(tr("ENS lookup failed. Check trusted resolver configuration."));
        return;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(out, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject() || !doc.object().value("ok").toBool()) {
        ensStatusLabel->setText(tr("ENS lookup failed. Check trusted resolver configuration."));
        return;
    }
    const QJsonObject candidate = doc.object().value("candidate").toObject();
    if (candidate.value("name").toString() != ensRequestedName) {
        ensStatusLabel->setText(tr("ENS response name does not match the requested name."));
        return;
    }
    QString address, error;
    if (!ensValidateCandidate(candidate, &address, &error)) {
        ensStatusLabel->setText(error);
        return;
    }
    if (ensStage == 2) {
        if (ensOriginalCandidate.isEmpty() ||
            candidate.value("name") != ensOriginalCandidate.value("name") ||
            candidate.value("address") != ensOriginalCandidate.value("address") ||
            candidate.value("record") != ensOriginalCandidate.value("record") ||
            candidate.value("coinType") != ensOriginalCandidate.value("coinType") ||
            candidate.value("chainId") != ensOriginalCandidate.value("chainId")) {
            ensStatusLabel->setText(tr("ENS recipient changed during recheck. Look up and confirm again."));
            return;
        }
        const QString oldBlock = ensOriginalCandidate.value("blockNumber").toString();
        const QString newBlock = candidate.value("blockNumber").toString();
        const int order = ensCompareDecimal(newBlock, oldBlock);
        if (order < 0 || (order == 0 && candidate.value("blockHash") != ensOriginalCandidate.value("blockHash"))) {
            ensStatusLabel->setText(tr("ENS lookup block changed or went backwards."));
            return;
        }
    }
    if (ensStage == 1) ensOriginalCandidate = candidate;
    ensCandidate = candidate;
    ensResultLabel->setText(tr("ENS name: %1\nFull TRI address: %2\nEthereum safe block: %3")
        .arg(candidate.value("name").toString(), address, candidate.value("blockNumber").toString()));
    ensResultLabel->setVisible(true);
    if (ensStage == 1) {
        ensStage = 3;
        ensConfirmButton->setVisible(true);
        ensUseButton->setVisible(false);
        ensStatusLabel->setText(tr("Confirm the full address to recheck it before use."));
    } else if (ensStage == 2) {
        ensStage = 4;
        ensCheckedAddress = address;
        ensConfirmButton->setVisible(false);
        ensUseButton->setVisible(true);
        ensStatusLabel->setText(tr("Address rechecked. Use it only after reviewing the full address."));
    }
}

void SendCoinsDialog::setModel(WalletModel *model)
{
    this->model = model;

    for(int i = 0; i < ui->entries->count(); ++i)
    {
        SendCoinsEntry *entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(i)->widget());
        if(entry)
        {
            entry->setModel(model);
        }
    }
    if(model && model->getOptionsModel())
    {
        setBalance(model->getBalance(), model->getStake(), model->getUnconfirmedBalance(), model->getImmatureBalance());
        connect(model, SIGNAL(balanceChanged(qint64, qint64, qint64, qint64)), this, SLOT(setBalance(qint64, qint64, qint64, qint64)));
        connect(model->getOptionsModel(), SIGNAL(displayUnitChanged(int)), this, SLOT(updateDisplayUnit()));

        // Coin Control
        connect(model->getOptionsModel(), SIGNAL(displayUnitChanged(int)), this, SLOT(coinControlUpdateLabels()));
        connect(model->getOptionsModel(), SIGNAL(coinControlFeaturesChanged(bool)), this, SLOT(coinControlFeatureChanged(bool)));
        connect(model->getOptionsModel(), SIGNAL(transactionFeeChanged(qint64)), this, SLOT(coinControlUpdateLabels()));
        ui->frameCoinControl->setVisible(model->getOptionsModel()->getCoinControlFeatures());
        coinControlUpdateLabels();
    }
}

SendCoinsDialog::~SendCoinsDialog()
{
    delete ui;
}

void SendCoinsDialog::on_sendButton_clicked()
{
    QList<SendCoinsRecipient> recipients;
    bool valid = true;

    if(!model)
        return;

    for(int i = 0; i < ui->entries->count(); ++i)
    {
        SendCoinsEntry *entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(i)->widget());
        if(entry)
        {
            if(entry->validate())
            {
                recipients.append(entry->getValue());
            }
            else
            {
                valid = false;
            }
        }
    }

    if(!valid || recipients.isEmpty())
    {
        return;
    }

    // Resolve any .onion addresses to TRI addresses
    CTorV3Manager* torMgr = CTorV3Manager::GetInstance();
    for(int i = 0; i < recipients.size(); ++i)
    {
        std::string addr = recipients[i].address.toStdString();
        if (addr.size() == 62 && addr.substr(addr.size() - 6) == ".onion")
        {
            std::string triAddr;
            if (torMgr && torMgr->LookupCachedOnionAddress(addr, triAddr))
            {
                // Found in cache — substitute
                recipients[i].address = QString::fromStdString(triAddr);
                if (recipients[i].label.isEmpty())
                    recipients[i].label = QString::fromStdString(addr);
            }
            else
            {
                // Not cached — initiate async resolution and tell user to wait
                if (torMgr)
                    torMgr->ResolveOnionAddress(addr, triAddr);

                QMessageBox::information(this, tr("Resolving .onion Address"),
                    tr("Connecting to %1 to resolve their TRI address.\n\n"
                       "Please wait a moment and try again.")
                    .arg(recipients[i].address));
                fNewRecipientAllowed = true;
                return;
            }
        }
    }

    // Format confirmation message
    QStringList formatted;
    foreach(const SendCoinsRecipient &rcp, recipients)
    {
        formatted.append(tr("<b>%1</b> to %2 (%3)").arg(TrianglesUnits::formatWithUnit(TrianglesUnits::TRI, rcp.amount), Qt::escape(rcp.label), rcp.address));
    }

    fNewRecipientAllowed = false;
    QMessageBox* msgBox = new QMessageBox(QMessageBox::Question,
                                          tr("Confirm send coins"),
                                          tr("Are you sure you want to send %1?").arg(formatted.join(tr(" and "))),
                                          QMessageBox::Yes | QMessageBox::Cancel, this,
                                          Qt::FramelessWindowHint);
    
    msgBox->setIconPixmap(QPixmap(":/msgbox/question"));
    msgBox->setStyleSheet("\
                          QMessageBox { border: 2px solid #e32105;}\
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


    if(retval != QMessageBox::Yes)
    {
        fNewRecipientAllowed = true;
        return;
    }

    WalletModel::UnlockContext ctx(model->requestUnlock());
    if(!ctx.isValid())
    {
        // Unlock wallet was cancelled
        fNewRecipientAllowed = true;
        return;
    }

    WalletModel::SendCoinsReturn sendstatus;

    if (!model->getOptionsModel() || !model->getOptionsModel()->getCoinControlFeatures())
        sendstatus = model->sendCoins(recipients);
    else
        sendstatus = model->sendCoins(recipients, CoinControlDialog::coinControl);

    switch(sendstatus.status)
    {
    case WalletModel::InvalidAddress:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("The recipient address is not valid, please recheck."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::InvalidAmount:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("The amount to pay must be larger than 0."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::AmountExceedsBalance:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("The amount exceeds your balance."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::AmountWithFeeExceedsBalance:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("The total exceeds your balance when the %1 transaction fee is included.").
            arg(TrianglesUnits::formatWithUnit(TrianglesUnits::TRI, sendstatus.fee)),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::DuplicateAddress:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("Duplicate address found, can only send to each address once per send operation."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::TransactionCreationFailed:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("Error: Transaction creation failed."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::TransactionCommitFailed:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("Error: The transaction was rejected. This might happen if some of the coins in your wallet were already spent, such as if you used a copy of wallet.dat and coins were spent in the copy but not marked as spent here."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;
    case WalletModel::NarrationTooLong:
        QMessageBox::warning(this, tr("Send Coins"),
            tr("Error: Narration is too long."),
            QMessageBox::Ok, QMessageBox::Ok);
        break;	
	case WalletModel::Aborted: // User aborted, nothing to do
        break;
    case WalletModel::OK:
        accept();
        CoinControlDialog::coinControl->UnSelectAll();
        coinControlUpdateLabels();
        break;
    }
    fNewRecipientAllowed = true;
}

void SendCoinsDialog::clear()
{
    // Remove entries until only one left
    while(ui->entries->count())
    {
        delete ui->entries->takeAt(0)->widget();
    }
    addEntry();

    updateRemoveEnabled();

    ui->sendButton->setDefault(true);
}

void SendCoinsDialog::reject()
{
    clear();
}

void SendCoinsDialog::accept()
{
    clear();
}

SendCoinsEntry *SendCoinsDialog::addEntry()
{
    SendCoinsEntry *entry = new SendCoinsEntry(this);
    entry->setModel(model);
    ui->entries->addWidget(entry);
    connect(entry, SIGNAL(removeEntry(SendCoinsEntry*)), this, SLOT(removeEntry(SendCoinsEntry*)));
    connect(entry, SIGNAL(payAmountChanged()), this, SLOT(coinControlUpdateLabels()));

    updateRemoveEnabled();

    // Focus the field, so that entry can start immediately
    entry->clear();
    entry->setFocus();
    ui->scrollAreaWidgetContents->resize(ui->scrollAreaWidgetContents->sizeHint());
    QCoreApplication::instance()->processEvents();
    QScrollBar* bar = ui->scrollArea->verticalScrollBar();
    if(bar)
        bar->setSliderPosition(bar->maximum());
    return entry;
}

void SendCoinsDialog::updateRemoveEnabled()
{
    // Remove buttons are enabled as soon as there is more than one send-entry
    bool enabled = (ui->entries->count() > 1);
    for(int i = 0; i < ui->entries->count(); ++i)
    {
        SendCoinsEntry *entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(i)->widget());
        if(entry)
        {
            entry->setRemoveEnabled(enabled);
        }
    }
    setupTabChain(0);
    coinControlUpdateLabels();
}

void SendCoinsDialog::removeEntry(SendCoinsEntry* entry)
{
    delete entry;
    updateRemoveEnabled();
}

QWidget *SendCoinsDialog::setupTabChain(QWidget *prev)
{
    for(int i = 0; i < ui->entries->count(); ++i)
    {
        SendCoinsEntry *entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(i)->widget());
        if(entry)
        {
            prev = entry->setupTabChain(prev);
        }
    }
    QWidget::setTabOrder(prev, ui->addButton);
    QWidget::setTabOrder(ui->addButton, ui->sendButton);
    return ui->sendButton;
}

void SendCoinsDialog::pasteEntry(const SendCoinsRecipient &rv)
{
    if(!fNewRecipientAllowed)
        return;

    SendCoinsEntry *entry = 0;
    // Replace the first entry if it is still unused
    if(ui->entries->count() == 1)
    {
        SendCoinsEntry *first = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(0)->widget());
        if(first->isClear())
        {
            entry = first;
        }
    }
    if(!entry)
    {
        entry = addEntry();
    }

    entry->setValue(rv);
}

bool SendCoinsDialog::handleURI(const QString &uri)
{
    SendCoinsRecipient rv;
    // URI has to be valid
    if (GUIUtil::parseTrianglesURI(uri, &rv))
    {
        CTrianglesAddress address(rv.address.toStdString());
        if (!address.IsValid())
            return false;
        pasteEntry(rv);
        return true;
    }

    return false;
}

void SendCoinsDialog::setBalance(qint64 balance, qint64 stake, qint64 unconfirmedBalance, qint64 immatureBalance)
{
    Q_UNUSED(stake);
    Q_UNUSED(unconfirmedBalance);
    Q_UNUSED(immatureBalance);
    if(!model || !model->getOptionsModel())
        return;

    int unit = model->getOptionsModel()->getDisplayUnit();
    ui->labelBalance->setText(TrianglesUnits::formatWithUnit(unit, balance));
}

void SendCoinsDialog::updateDisplayUnit()
{
    if(model && model->getOptionsModel())
    {
        // Update labelBalance with the current balance and the current unit
        ui->labelBalance->setText(TrianglesUnits::formatWithUnit(model->getOptionsModel()->getDisplayUnit(), model->getBalance()));
    }
}

// Coin Control: copy label "Quantity" to clipboard
void SendCoinsDialog::coinControlClipboardQuantity()
{
    QApplication::clipboard()->setText(ui->labelCoinControlQuantity->text());
}

// Coin Control: copy label "Amount" to clipboard
void SendCoinsDialog::coinControlClipboardAmount()
{
    QApplication::clipboard()->setText(ui->labelCoinControlAmount->text().left(ui->labelCoinControlAmount->text().indexOf(" ")));
}

// Coin Control: copy label "Fee" to clipboard
void SendCoinsDialog::coinControlClipboardFee()
{
    QApplication::clipboard()->setText(ui->labelCoinControlFee->text().left(ui->labelCoinControlFee->text().indexOf(" ")));
}

// Coin Control: copy label "After fee" to clipboard
void SendCoinsDialog::coinControlClipboardAfterFee()
{
    QApplication::clipboard()->setText(ui->labelCoinControlAfterFee->text().left(ui->labelCoinControlAfterFee->text().indexOf(" ")));
}

// Coin Control: copy label "Bytes" to clipboard
void SendCoinsDialog::coinControlClipboardBytes()
{
    QApplication::clipboard()->setText(ui->labelCoinControlBytes->text());
}

// Coin Control: copy label "Priority" to clipboard
void SendCoinsDialog::coinControlClipboardPriority()
{
    QApplication::clipboard()->setText(ui->labelCoinControlPriority->text());
}

// Coin Control: copy label "Low output" to clipboard
void SendCoinsDialog::coinControlClipboardLowOutput()
{
    QApplication::clipboard()->setText(ui->labelCoinControlLowOutput->text());
}

// Coin Control: copy label "Change" to clipboard
void SendCoinsDialog::coinControlClipboardChange()
{
    QApplication::clipboard()->setText(ui->labelCoinControlChange->text().left(ui->labelCoinControlChange->text().indexOf(" ")));
}

// Coin Control: settings menu - coin control enabled/disabled by user
void SendCoinsDialog::coinControlFeatureChanged(bool checked)
{
    ui->frameCoinControl->setVisible(checked);

    if (!checked && model) // coin control features disabled
        CoinControlDialog::coinControl->SetNull();
}

// Coin Control: button inputs -> show actual coin control dialog
void SendCoinsDialog::coinControlButtonClicked()
{
    CoinControlDialog dlg;
    dlg.setModel(model);
    dlg.exec();
    coinControlUpdateLabels();
}

// Coin Control: checkbox custom change address
void SendCoinsDialog::coinControlChangeChecked(int state)
{
    if (model)
    {
        if (state == Qt::Checked)
            CoinControlDialog::coinControl->destChange = CTrianglesAddress(ui->lineEditCoinControlChange->text().toStdString()).Get();
        else
            CoinControlDialog::coinControl->destChange = CNoDestination();
    }

    ui->lineEditCoinControlChange->setEnabled((state == Qt::Checked));
    ui->labelCoinControlChangeLabel->setEnabled((state == Qt::Checked));
}

// Coin Control: custom change address changed
void SendCoinsDialog::coinControlChangeEdited(const QString & text)
{
    if (model)
    {
        CoinControlDialog::coinControl->destChange = CTrianglesAddress(text.toStdString()).Get();

        // label for the change address
        ui->labelCoinControlChangeLabel->setStyleSheet("QLabel{color:black;}");
        if (text.isEmpty())
            ui->labelCoinControlChangeLabel->setText("");
        else if (!CTrianglesAddress(text.toStdString()).IsValid())
        {
            ui->labelCoinControlChangeLabel->setStyleSheet("QLabel{color:red;}");
            ui->labelCoinControlChangeLabel->setText(tr("WARNING: Invalid TRI address"));
        }
        else
        {
            QString associatedLabel = model->getAddressTableModel()->labelForAddress(text);
            if (!associatedLabel.isEmpty())
                ui->labelCoinControlChangeLabel->setText(associatedLabel);
            else
            {
                CPubKey pubkey;
                CKeyID keyid;
                CTrianglesAddress(text.toStdString()).GetKeyID(keyid);   
                if (model->getPubKey(keyid, pubkey))
                    ui->labelCoinControlChangeLabel->setText(tr("(no label)"));
                else
                {
                    ui->labelCoinControlChangeLabel->setStyleSheet("QLabel{color:red;}");
                    ui->labelCoinControlChangeLabel->setText(tr("WARNING: unknown change address"));
                }
            }
        }
    }
}

// Coin Control: update labels
void SendCoinsDialog::coinControlUpdateLabels()
{
    if (!model || !model->getOptionsModel() || !model->getOptionsModel()->getCoinControlFeatures())
        return;

    // set pay amounts
    CoinControlDialog::payAmounts.clear();
    for(int i = 0; i < ui->entries->count(); ++i)
    {
        SendCoinsEntry *entry = qobject_cast<SendCoinsEntry*>(ui->entries->itemAt(i)->widget());
        if(entry)
            CoinControlDialog::payAmounts.append(entry->getValue().amount);
    }

    if (CoinControlDialog::coinControl->HasSelected())
    {
        // actual coin control calculation
        CoinControlDialog::updateLabels(model, this);

        // show coin control stats
        ui->labelCoinControlAutomaticallySelected->hide();
        ui->widgetCoinControl->show();
    }
    else
    {
        // hide coin control stats
        ui->labelCoinControlAutomaticallySelected->show();
        ui->widgetCoinControl->hide();
        ui->labelCoinControlInsuffFunds->hide();
    }
}
