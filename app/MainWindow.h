#pragma once

#include "SerialSession.h"
#include "RawTcpSession.h"
#include "TelnetSession.h"
#include "SshSession.h"
#include "SftpSession.h"
#include "LocalShellSession.h"
#include "SessionCatalogStore.h"
#include "TerminalWidget.h"
#include "ReceiveDrainGate.h"

#include <QMap>
#include <QMainWindow>
#include <QSet>
#include <QPointer>
#include <memory>
#include <optional>

class QComboBox;
class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class QLineEdit;
class QSpinBox;
class QGroupBox;
class QDialog;
class QCloseEvent;
class SftpBrowserDialog;
class SessionCatalogDialog;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void refreshPorts();
    void connectOrDisconnect();
    void handleSessionState(ByteSession *session, const QString &state);
    void togglePayloadLog(bool enabled);
    void drainReceivedBytes();
    void updateCounters();
    void updateConnectionSummary();
    void initializeCatalog();
    void rebuildProfileList(const QString &selectId);
    void onProfileSelectionChanged(int index);
    void applySelectedProfile();
    void applyProfileToForm(const SessionProfile &profile);
    SessionProfile profileFromForm() const;
    const SessionProfile *selectedProfile() const;
    const SessionProfile *profileById(const QString &id) const;
    ByteSession *sessionForTransport(SessionTransport transport);
    void markProfileDirty();
    bool saveSelectedProfile();
    void openProfileManager();
    void handleCatalogChanged(const QString &selectedProfileId);
    bool finishDirtySelectionChange();
    bool hasBusySession() const;
    QString describeProfile(const SessionProfile &profile) const;
    void showHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                           const QString &keyType, const QString &fingerprint);
    void showCredentialsPrompt(quint64 requestId, bool privateKey);
    void closeSshPrompt();
    void openSftpBrowser();
    void showSftpHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                               const QString &keyType, const QString &fingerprint);
    void showSftpCredentialsPrompt(quint64 requestId, bool privateKey);
    void closeSftpPrompt();
    void beginAsyncClose();
    void maybeAdvanceAsyncClose();
    void handleAsyncShutdownFinished(QObject *owner);
    void noteRxSealed(ByteSession *session, bool incomplete);

    SerialSession m_session;
    RawTcpSession m_tcpSession;
    TelnetSession m_telnetSession;
    SshSession m_sshSession;
    SftpSession m_sftpSession;
    LocalShellSession m_localShellSession;
    ByteSession *m_activeSession = nullptr;
    QComboBox *m_transport = nullptr;
    QComboBox *m_profiles = nullptr;
    QGroupBox *m_serialConfig = nullptr;
    QGroupBox *m_tcpConfig = nullptr;
    QGroupBox *m_sshConfig = nullptr;
    QGroupBox *m_localShellConfig = nullptr;
    QComboBox *m_localShell = nullptr;
    QLineEdit *m_localWorkingDirectory = nullptr;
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
    QPushButton *m_manageProfiles = nullptr;
    QPushButton *m_saveProfile = nullptr;
    QLabel *m_connectionSummary = nullptr;
    QLabel *m_counters = nullptr;
    QTimer *m_rxDrainTimer = nullptr;
    QTimer *m_portPollTimer = nullptr;
    QPointer<QDialog> m_sshPrompt;
    QPointer<QDialog> m_sftpPrompt;
    QPointer<SftpBrowserDialog> m_sftpDialog;
    QPointer<SessionCatalogDialog> m_catalogDialog;
    QMap<QString, QString> m_knownPorts;
    SessionCatalogStore m_catalog;
    QString m_selectedProfileId;
    QString m_activeProfileId;
    std::optional<SessionProfile> m_activeProfileSnapshot;
    bool m_portCatalogInitialized = false;
    bool m_finishTerminalInputPending = false;
    bool m_catalogReady = false;
    bool m_loadingProfile = false;
    bool m_profileDirty = false;
    bool m_legacyNetworkAvailable = false;
    QString m_legacySerialFallbackNotice;
    QString m_sessionState = QStringLiteral("Disconnected");
    QPointer<QDialog> m_closeProgress;
    QLabel *m_closeProgressText = nullptr;
    QSet<QObject *> m_pendingShutdowns;
    bool m_closeRequested = false;
    bool m_closeCommitted = false;
    bool m_closePrimarySealed = false;
    bool m_closeShutdownStarted = false;
    bool m_closeRxIncomplete = false;
    quint64 m_terminalGeneration = 0;
    ReceiveDrainGate m_receiveDrainGate;
};
