#ifndef SENDCOINSDIALOG_H
#define SENDCOINSDIALOG_H

#include <QDialog>
#include <QJsonObject>
#include <QString>

namespace Ui {
    class SendCoinsDialog;
}
class WalletModel;
class SendCoinsEntry;
class SendCoinsRecipient;
class QLabel;
class QLineEdit;
class QProcess;
class QPushButton;
class QTimer;

QT_BEGIN_NAMESPACE
class QUrl;
QT_END_NAMESPACE

/** Dialog for sending Triangles */
class SendCoinsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SendCoinsDialog(QWidget *parent = 0);
    ~SendCoinsDialog();

    void setModel(WalletModel *model);

    /** Set up the tab chain manually, as Qt messes up the tab chain by default in some cases (issue https://bugreports.qt-project.org/browse/QTBUG-10907).
     */
    QWidget *setupTabChain(QWidget *prev);

    void pasteEntry(const SendCoinsRecipient &rv);
    bool handleURI(const QString &uri);

public slots:
    void clear();
    void reject();
    void accept();
    SendCoinsEntry *addEntry();
    void updateRemoveEnabled();
    void setBalance(qint64 balance, qint64 stake, qint64 unconfirmedBalance, qint64 immatureBalance);

private:
    Ui::SendCoinsDialog *ui;
    WalletModel *model;
    bool fNewRecipientAllowed;
    QLineEdit *ensNameEdit;
    QPushButton *ensLookupButton;
    QPushButton *ensConfirmButton;
    QPushButton *ensUseButton;
    QPushButton *ensCancelButton;
    QLabel *ensResultLabel;
    QLabel *ensStatusLabel;
    QProcess *ensProcess;
    QTimer *ensTimer;
    QJsonObject ensCandidate;
    QJsonObject ensOriginalCandidate;
    QString ensRequestedName;
    QString ensCheckedAddress;
    QByteArray ensStdout;
    int ensStage;

    void setupEnsPanel();
    void ensInvalidate();
    void ensSetBusy(bool busy);
    void ensStartRequest(const QJsonObject &request, int stage);
    bool ensValidateCandidate(const QJsonObject &candidate, QString *addressOut, QString *errorOut);

private slots:
    void onEnsLookupClicked();
    void onEnsConfirmClicked();
    void onEnsUseClicked();
    void onEnsCancelClicked();
    void onEnsNameEdited();
    void onEnsProcessFinished(int exitCode, int exitStatus);
    void onEnsStdoutReady();
    void onEnsTimeout();
    void on_sendButton_clicked();
    void removeEntry(SendCoinsEntry* entry);
    void updateDisplayUnit();
    void coinControlFeatureChanged(bool);
    void coinControlButtonClicked();
    void coinControlChangeChecked(int);
    void coinControlChangeEdited(const QString &);
    void coinControlUpdateLabels();
    void coinControlClipboardQuantity();
    void coinControlClipboardAmount();
    void coinControlClipboardFee();
    void coinControlClipboardAfterFee();
    void coinControlClipboardBytes();
    void coinControlClipboardPriority();
    void coinControlClipboardLowOutput();
    void coinControlClipboardChange();
};

#endif // SENDCOINSDIALOG_H
