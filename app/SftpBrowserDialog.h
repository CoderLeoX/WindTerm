#pragma once

#include <QDialog>
#include <QPointer>
#include <functional>
#include <utility>

class QLabel;
class QCloseEvent;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class SftpSession;
class SftpWorkspaceOperationGate;

class SftpBrowserDialog final : public QDialog
{
    Q_OBJECT
public:
    using CancelOperationHandler = std::function<void(quint64)>;
    enum class OperationStartResult { Started, LimitReached, BackendRejected };
    enum class OperationKind { Other, Listing, Transfer };
    explicit SftpBrowserDialog(SftpSession *session, SftpWorkspaceOperationGate *gate,
                               QString tabId, QWidget *parent = nullptr);
    ~SftpBrowserDialog() override;

    void onSftpConnected();
    void finishAfterShutdown();
    bool beginOperationLease(const QString &description);
    OperationStartResult startOperation(const QString &description,
                                        const std::function<bool()> &start,
                                        OperationKind kind = OperationKind::Other);
    OperationStartResult startOperationWithId(const QString &description,
                                              const std::function<quint64()> &start,
                                              OperationKind kind);
    void setCancelOperationHandlerForTesting(CancelOperationHandler handler)
    { m_cancelOperationHandler = std::move(handler); }
    void finishOperationLease();
    bool hasOperationLease() const { return m_operationLeaseToken != 0; }

private:
    void closeEvent(QCloseEvent *event) override;
    void navigate(const QByteArray &path);
    void enterPath();
    void goUp();
    void updatePathLabel();
    void updateActions();
    static QString displayName(const QByteArray &name);
    void cancelCurrentOperation();

    QPointer<SftpSession> m_session;
    SftpWorkspaceOperationGate *m_gate = nullptr;
    QString m_tabId;
    quint64 m_operationLeaseToken = 0;
    QString m_operationDescription;
    QLineEdit *m_path = nullptr;
    QTreeWidget *m_entries = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_up = nullptr;
    QPushButton *m_enterPath = nullptr;
    QPushButton *m_refresh = nullptr;
    QPushButton *m_next = nullptr;
    QPushButton *m_cancelListing = nullptr;
    QPushButton *m_upload = nullptr;
    QPushButton *m_download = nullptr;
    QByteArray m_currentPath;
    quint64 m_requestId = 0;
    quint64 m_operationId = 0;
    bool m_hasMore = false;
    bool m_truncated = false;
    bool m_isListing = false;
    bool m_transferActive = false;
    bool m_closePending = false;
    CancelOperationHandler m_cancelOperationHandler;
};
