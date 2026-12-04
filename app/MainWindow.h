#pragma once

#include "SerialSession.h"
#include "RawTcpSession.h"
#include "TelnetSession.h"
#include "SshSession.h"
#include "SftpSession.h"
#include "TerminalWidget.h"

#include <QMap>
#include <QMainWindow>
#include <QPointer>
#include <memory>

class QComboBox;
class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class QLineEdit;
class QSpinBox;
class QGroupBox;
class QDialog;
class SftpBrowserDialog;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private:
    void refreshPorts();
    void connectOrDisconnect();
    void selectTransport(int index);
    void handleSessionState(ByteSession *session, const QString &state);
    void togglePayloadLog(bool enabled);
    void drainReceivedBytes();
    void updateCounters();
    void updateConnectionSummary();
    void restoreSettings();
    void saveSettings();
    void showHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                           const QString &keyType, const QString &fingerprint);
    void showCredentialsPrompt(quint64 requestId, bool privateKey);
    void closeSshPrompt();
    void openSftpBrowser();
    void showSftpHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                               const QString &keyType, const QString &fingerprint);
    void showSftpCredentialsPrompt(quint64 requestId, bool privateKey);
    void closeSftpPrompt();

    SerialSession m_session;
    RawTcpSession m_tcpSession;
    TelnetSession m_telnetSession;
    SshSession m_sshSession;
    SftpSession m_sftpSession;
    ByteSession *m_activeSession = nullptr;
    QComboBox *m_transport = nullptr;
    QGroupBox *m_serialConfig = nullptr;
    QGroupBox *m_tcpConfig = nullptr;
    QGroupBox *m_sshConfig = nullptr;
    QLineEdit *m_host = nullptr;
    QSpinBox *m_tcpPort = nullptr;
    QLineEdit *m_sshUsername = nullptr;
    QComboBox *m_sshAuthMode = nullptr;
    QLineEdit *m_sshKeyPath = nullptr;
    QPushButton *m_sshBrowseKey = nullptr;
    QComboBox *m_port = nullptr;
    QComboBox *m_baud = nullptr;
    QComboBox *m_dataBits = nullptr;
    QComboBox *m_parity = nullptr;
    QComboBox *m_stopBits = nullptr;
    QComboBox *m_flowControl = nullptr;
    QCheckBox *m_payloadLog = nullptr;
    QCheckBox *m_autoScroll = nullptr;
    TerminalWidget *m_terminal = nullptr;
    QPushButton *m_connect = nullptr;
    QPushButton *m_cancel = nullptr;
    QPushButton *m_sftpButton = nullptr;
    QPushButton *m_clear = nullptr;
    QLabel *m_connectionSummary = nullptr;
    QLabel *m_counters = nullptr;
    QTimer *m_rxDrainTimer = nullptr;
    QTimer *m_portPollTimer = nullptr;
    QPointer<QDialog> m_sshPrompt;
    QPointer<QDialog> m_sftpPrompt;
    QPointer<SftpBrowserDialog> m_sftpDialog;
    QMap<QString, QString> m_knownPorts;
    bool m_portCatalogInitialized = false;
    bool m_finishTerminalInputPending = false;
    QString m_sessionState = QStringLiteral("Disconnected");
    QString m_selectedTransport = QStringLiteral("Serial");
};
