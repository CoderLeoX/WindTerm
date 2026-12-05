#pragma once

#include <QDialog>
#include <QPointer>

class QLabel;
class QCloseEvent;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class SftpSession;

class SftpBrowserDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit SftpBrowserDialog(SftpSession *session, QWidget *parent = nullptr);
    ~SftpBrowserDialog() override;

    void onSftpConnected();

private:
    void closeEvent(QCloseEvent *event) override;
    void navigate(const QByteArray &path);
    void enterPath();
    void goUp();
    void updatePathLabel();
    void updateActions();
    static QString displayName(const QByteArray &name);

    QPointer<SftpSession> m_session;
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
};
