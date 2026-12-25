#include "overviewpage.h"
#include "ui_overviewpage.h"

#include "walletmodel.h"
#include "trianglesunits.h"
#include "optionsmodel.h"
#include "transactiontablemodel.h"
#include "transactionrecord.h"
#include "transactionfilterproxy.h"
#include "guiutil.h"
#include "guiconstants.h"
#include "market_snapshot_qt.h"
#include "util.h"

#include <QAbstractItemDelegate>
#include <QPainter>
#include <QTimer>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#define DECORATION_SIZE 64
#define NUM_ITEMS 5

class TxViewDelegate : public QAbstractItemDelegate
{
    Q_OBJECT
public:
    TxViewDelegate(): QAbstractItemDelegate(), unit(TrianglesUnits::TRI)
    {

    }

    inline void paint(QPainter *painter, const QStyleOptionViewItem &option,
                      const QModelIndex &index ) const
    {
        painter->save();

        QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        QRect mainRect = option.rect;
        QRect decorationRect(mainRect.topLeft(), QSize(DECORATION_SIZE, DECORATION_SIZE));
        int xspace = DECORATION_SIZE + 8;
        int ypad = 6;
        int halfheight = (mainRect.height() - 2*ypad)/2;
        QRect amountRect(mainRect.left() + xspace, mainRect.top()+ypad, mainRect.width() - xspace, halfheight);
        QRect addressRect(mainRect.left() + xspace, mainRect.top()+ypad+halfheight, mainRect.width() - xspace, halfheight);
        icon.paint(painter, decorationRect);

        QDateTime date = index.data(TransactionTableModel::DateRole).toDateTime();
        QString address = index.data(Qt::DisplayRole).toString();
        qint64 amount = index.data(TransactionTableModel::AmountRole).toLongLong();
        bool confirmed = index.data(TransactionTableModel::ConfirmedRole).toBool();
        QVariant value = index.data(Qt::ForegroundRole);
        QColor foreground = option.palette.color(QPalette::Text);

        painter->setPen(foreground);
        painter->drawText(addressRect, Qt::AlignLeft|Qt::AlignVCenter, address);

        if(amount < 0)
        {
            foreground = COLOR_NEGATIVE;
        }
        else if(!confirmed)
        {
            foreground = COLOR_UNCONFIRMED;
        }
        else
        {
            // Use depth directly (DepthRole) instead of the status enum, so the
            // rule fires on every confirmation increment, not only on enum state
            // transitions. RecommendedNumConfirmations is 4; depths 1..3 = Confirming.
            int64_t depth = index.data(TransactionTableModel::DepthRole).toLongLong();
            foreground = (depth > 0 && depth < (int64_t)TransactionRecord::RecommendedNumConfirmations)
                         ? COLOR_CONFIRMING : COLOR_POSITIVE;
        }
        painter->setPen(foreground);
        QString amountText = TrianglesUnits::formatWithUnit(unit, amount, true);
        if(!confirmed)
        {
            amountText = QString("[") + amountText + QString("]");
        }
        painter->drawText(amountRect, Qt::AlignRight|Qt::AlignVCenter, amountText);

        painter->setPen(option.palette.color(QPalette::Text));
        painter->drawText(amountRect, Qt::AlignLeft|Qt::AlignVCenter, GUIUtil::dateTimeStr(date));

        painter->restore();
    }

    inline QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
    {
        return QSize(DECORATION_SIZE, DECORATION_SIZE);
    }

    int unit;

};
#include "overviewpage.moc"

OverviewPage::OverviewPage(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::OverviewPage),
    clientModel(0),
    currentBalance(-1),
    currentStake(0),
    currentUnconfirmedBalance(-1),
    currentImmatureBalance(-1),
    walletTransactionSyncing(false),
    txdelegate(new TxViewDelegate()),
    filter(0)
{
    ui->setupUi(this);

    // Read-only, explicit local import. Never contact a market endpoint or
    // derive a price from wallet balances or unverified network messages.
    QWidget *marketPanel = new QWidget(this);
    QVBoxLayout *marketLayout = new QVBoxLayout(marketPanel);
    QLabel *marketHeading = new QLabel(tr("Market price per TRI"), marketPanel);
    marketStatus = new QLabel(marketPanel);
    marketPrices = new QLabel(marketPanel);
    marketStatus->setTextFormat(Qt::PlainText);
    marketStatus->setWordWrap(true);
    marketPrices->setTextFormat(Qt::PlainText);
    marketPrices->setWordWrap(true);
    marketPrices->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    QPushButton *marketImport = new QPushButton(tr("Import market snapshot"), marketPanel);
    marketLayout->addWidget(marketHeading);
    marketLayout->addWidget(marketPrices);
    marketLayout->addWidget(marketStatus);
    marketLayout->addWidget(marketImport);
    ui->verticalLayout_2->insertWidget(1, marketPanel);
    connect(marketImport, &QPushButton::clicked, this, &OverviewPage::importMarketSnapshot);
    QTimer *marketTimer = new QTimer(this);
    connect(marketTimer, &QTimer::timeout, this, &OverviewPage::refreshMarketPrices);
    marketTimer->start(15000);
    refreshMarketPrices();

    // Recent transactions
    ui->listTransactions->setItemDelegate(txdelegate);
    ui->listTransactions->setIconSize(QSize(DECORATION_SIZE, DECORATION_SIZE));
    ui->listTransactions->setMinimumHeight(NUM_ITEMS * (DECORATION_SIZE + 2));
    ui->listTransactions->setAttribute(Qt::WA_MacShowFocusRect, false);

    connect(ui->listTransactions, SIGNAL(clicked(QModelIndex)), this, SLOT(handleTransactionClicked(QModelIndex)));

    // init "out of sync" warning labels
    ui->labelWalletStatus->setText("(" + tr("out of sync") + ")");
    ui->labelTransactionsStatus->setText("(" + tr("out of sync") + ")");

    // start with displaying the "out of sync" warnings
    showOutOfSyncWarning(true);

}

void OverviewPage::handleTransactionClicked(const QModelIndex &index)
{
    if(filter)
        emit transactionClicked(filter->mapToSource(index));
}

OverviewPage::~OverviewPage()
{
    delete ui;
}

void OverviewPage::setClientModel(ClientModel *clientModel)
{
    this->clientModel = clientModel;
}

void OverviewPage::setBalance(qint64 balance, qint64 stake, qint64 unconfirmedBalance, qint64 immatureBalance)
{
    if (!model || !model->getOptionsModel())
        return;
    int unit = model->getOptionsModel()->getDisplayUnit();
    currentBalance = balance;
    currentStake = stake;
    currentUnconfirmedBalance = unconfirmedBalance;
    currentImmatureBalance = immatureBalance;
    ui->labelBalance->setText(TrianglesUnits::formatWithUnit(unit, balance));
    ui->labelStake->setText(TrianglesUnits::formatWithUnit(unit, stake));
    ui->labelUnconfirmed->setText(TrianglesUnits::formatWithUnit(unit, unconfirmedBalance));
    ui->labelImmature->setText(TrianglesUnits::formatWithUnit(unit, immatureBalance));
    qint64 total = balance + stake + unconfirmedBalance + immatureBalance;
    ui->labelTotal->setText(TrianglesUnits::formatWithUnit(unit, total));
    // Total: green when there are coins, red when empty. C++ owns the color
    // (stylesheet can't do conditional logic), so the rule is applied every time
    // the balance updates.
    ui->labelTotal->setStyleSheet(total > 0 ? QStringLiteral("color: #7CDB8A; font: 900 12pt;")
                                            : QStringLiteral("color: #e32105; font: 900 12pt;"));

    // only show immature (newly mined) balance if it's non-zero, so as not to complicate things
    // for the non-mining users
    bool showImmature = immatureBalance != 0;
    ui->labelImmature->setVisible(showImmature);
    ui->labelImmatureText->setVisible(showImmature);
}

void OverviewPage::setModel(WalletModel *model)
{
    this->model = model;
    if(model && model->getOptionsModel())
    {
        // Set up transaction list
        filter = new TransactionFilterProxy();
        filter->setSourceModel(model->getTransactionTableModel());
        filter->setLimit(NUM_ITEMS);
        filter->setDynamicSortFilter(true);
        filter->setSortRole(Qt::EditRole);
        filter->setShowInactive(false);
        filter->sort(TransactionTableModel::Status, Qt::DescendingOrder);

        ui->listTransactions->setModel(filter);
        ui->listTransactions->setModelColumn(TransactionTableModel::ToAddress);

        // Keep up to date with wallet
        setBalance(model->getBalance(), model->getStake(), model->getUnconfirmedBalance(), model->getImmatureBalance());
        connect(model, SIGNAL(balanceChanged(qint64, qint64, qint64, qint64)), this, SLOT(setBalance(qint64, qint64, qint64, qint64)));
        connect(model, SIGNAL(transactionSyncStateChanged(bool)), this, SLOT(setTransactionSyncState(bool)));

        connect(model->getOptionsModel(), SIGNAL(displayUnitChanged(int)), this, SLOT(updateDisplayUnit()));
        setTransactionSyncState(model->isTransactionSyncing());
    }

    // update the display unit, to not use the default ("TRI")
    updateDisplayUnit();
}

void OverviewPage::updateDisplayUnit()
{
    if(model && model->getOptionsModel())
    {
        if(currentBalance != -1)
            setBalance(currentBalance, model->getStake(), currentUnconfirmedBalance, currentImmatureBalance);

        // Update txdelegate->unit with the current unit
        txdelegate->unit = model->getOptionsModel()->getDisplayUnit();

        ui->listTransactions->update();
    }
}

void OverviewPage::setTransactionSyncState(bool syncing)
{
    walletTransactionSyncing = syncing;
    if (!filter)
        return;

    filter->setDynamicSortFilter(!syncing);
    ui->listTransactions->setUpdatesEnabled(!syncing);

    if (!syncing)
    {
        filter->invalidate();
        filter->sort(TransactionTableModel::Status, Qt::DescendingOrder);
        ui->listTransactions->viewport()->update();
    }
}

void OverviewPage::showOutOfSyncWarning(bool fShow)
{
    ui->labelWalletStatus->setVisible(fShow);
    ui->labelTransactionsStatus->setVisible(fShow);
}


void OverviewPage::importMarketSnapshot()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import market snapshot"),
        QString(), tr("Market snapshots (*.json)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    bool accepted = false;
    tri_market::Snapshot candidate;
    if (QFileInfo(file).isFile() && file.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = file.read(tri_market::maxSnapshotBytes + 1);
        accepted = file.error() == QFileDevice::NoError && file.atEnd()
            && tri_market::parseSnapshot(bytes, fTestNet ? "testnet" : "mainnet",
                QDateTime::currentSecsSinceEpoch(), candidate);
    }
    marketSnapshot = accepted ? std::move(candidate) : tri_market::Snapshot{};
    refreshMarketPrices();
    if (!accepted)
        marketStatus->setText(tr("Snapshot rejected: invalid, wrong network, unreadable, or future-dated."));
}

void OverviewPage::refreshMarketPrices()
{
    const auto state = tri_market::status(marketSnapshot, fTestNet ? "testnet" : "mainnet",
        QDateTime::currentSecsSinceEpoch());
    if (state == tri_market::Status::Invalid) {
        marketPrices->setText(tr("BTC — unavailable\nETH — unavailable\nUSDT — unavailable"));
        // Keep a rejection message on the timer refresh; successful imports reset below.
        if (marketStatus->text().isEmpty() || !marketSnapshot.version.empty())
            marketStatus->setText(tr("No valid market snapshot. Import a TRI-MARKET/1 file."));
        return;
    }
    QStringList lines;
    for (const char *currency : {"BTC", "ETH", "USDT"}) {
        const auto it = marketSnapshot.quotes.find(currency);
        const QString pair = QString::fromLatin1(currency);
        if (it == marketSnapshot.quotes.end()) {
            lines << tr("%1 — unavailable").arg(pair);
        } else {
            const auto& quote = it->second;
            const QString provenance = quote.source == "reference"
                ? tr("reference (unverified)")
                : tr("reported settlement (unverified), %1 claimed trades")
                    .arg(static_cast<qlonglong>(quote.tradeCount));
            lines << tr("%1: %2 — %3").arg(pair,
                QString::fromStdString(quote.price), provenance);
        }
    }
    marketPrices->setText(lines.join(QLatin1Char('\n')));
    const QString timestamp = QDateTime::fromSecsSinceEpoch(marketSnapshot.asOf, Qt::UTC).toString(Qt::ISODate);
    marketStatus->setText(state == tri_market::Status::Stale
        ? tr("STALE — as of %1. Not a live quote; imported data only.").arg(timestamp)
        : tr("As of %1. Imported data only; not independently verified.").arg(timestamp));
}
