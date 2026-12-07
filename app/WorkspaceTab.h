#pragma once

#include "LocalShellSession.h"
#include "RawTcpSession.h"
#include "ReceiveDrainGate.h"
#include "SerialSession.h"
#include "SessionProfile.h"
#include "SftpSession.h"
#include "SftpWorkspaceOperationGate.h"
#include "SshSession.h"
#include "TelnetSession.h"
#include "TerminalWidget.h"
#include "SerialRxHexDump.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QWidget>
#include <memory>

class QPlainTextEdit;
class QStackedWidget;

// One independently owned terminal and transport set. The terminal widget's
// parser/model and every facade belong to this tab; no active-tab pointer is
// used for parser responses.
class WorkspaceTab final : public QObject
{
    Q_OBJECT
public:
    explicit WorkspaceTab(const SessionProfile &profile, QWidget *parentWidget,
                          std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> frameBudget,
                          QObject *parent = nullptr);
    ~WorkspaceTab() override = default;

    QString id() const { return m_id; }
    const SessionProfile &profile() const { return m_profile; }
    QWidget *page() const { return m_page; }
    TerminalWidget *terminal() const { return m_terminal; }
    ByteSession *session() const { return m_activeSession; }
    SshSession *sshSession() { return m_ssh.get(); }
    SftpSession *sftpSession() { return m_sftp.get(); }
    SftpSession *ensureSftpSession();
    SerialSession *serialSession() { return m_serial.get(); }
    TelnetSession *telnetSession() { return m_telnet.get(); }
    QString state() const;
    bool isRetired() const { return m_retired; }
    bool isClosing() const { return m_closeRequested; }
    bool canAcceptUserInput() const;
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;

    bool start();
    void cancelOpening();
    void requestDisconnect();
    void requestClose();
    QByteArray takeReceivedBytes(int maximum);
    void resizeTerminal(int columns, int rows);
    void setInputActive(bool active);
    bool sendPasteText(const QString &text);
    void setSerialRxHexViewEnabled(bool enabled);
    bool serialRxHexViewEnabled() const { return m_serialRxHexViewEnabled; }
    void clearSerialRxHexView();
    void beginShutdown();

signals:
    void stateChanged(WorkspaceTab *tab, ByteSession *session, const QString &state);
    void errorOccurred(WorkspaceTab *tab, const QString &message);
    void countersChanged(WorkspaceTab *tab);
    void receiveSealed(WorkspaceTab *tab, bool incomplete);
    void shutdownCompleted(WorkspaceTab *tab, QObject *owner);
    void retired(WorkspaceTab *tab);
    void sshHostKeyRequested(WorkspaceTab *tab, quint64 requestId, const QString &host,
                             quint16 port, const QString &keyType, const QString &fingerprint);
    void sshCredentialsRequested(WorkspaceTab *tab, quint64 requestId, bool privateKey);
    void sftpHostKeyRequested(WorkspaceTab *tab, quint64 requestId, const QString &host,
                              quint16 port, const QString &keyType, const QString &fingerprint);
    void sftpCredentialsRequested(WorkspaceTab *tab, quint64 requestId, bool privateKey);
    void sftpStateChanged(WorkspaceTab *tab, quint64 requestId, const QString &state);
    void sftpErrorOccurred(WorkspaceTab *tab, quint64 requestId, const QString &message);
    void sftpProgressChanged(WorkspaceTab *tab, quint64 requestId, const QString &phase);
    void closing(WorkspaceTab *tab);

private:
    friend class WorkspaceTabTestAccess;

    ByteSession *sessionFor(SessionTransport transport);
    void displayReceivedBytes(const QByteArray &bytes);
    void onSessionState(ByteSession *session, const QString &state);
    void onReceiveSealed(ByteSession *session, bool incomplete);
    void advanceClose();

    QString m_id;
    SessionProfile m_profile;
    QWidget *m_page = nullptr;
    TerminalWidget *m_terminal = nullptr;
    QStackedWidget *m_terminalViews = nullptr;
    QPlainTextEdit *m_serialRxHexOutput = nullptr;
    std::unique_ptr<SerialSession> m_serial;
    std::unique_ptr<RawTcpSession> m_tcp;
    std::unique_ptr<TelnetSession> m_telnet;
    std::unique_ptr<SshSession> m_ssh;
    std::unique_ptr<SftpSession> m_sftp;
    std::unique_ptr<LocalShellSession> m_localShell;
    ByteSession *m_activeSession = nullptr;
    ReceiveDrainGate m_drainGate;
    quint64 m_generation = 0;
    bool m_finishPending = false;
    bool m_finishedInput = false;
    bool m_closeRequested = false;
    bool m_shutdownStarted = false;
    bool m_retired = false;
    bool m_incompleteRx = false;
    bool m_inputActive = false;
    bool m_serialRxHexViewEnabled = false;
    SerialRxHexDump m_serialRxHexDump;
    QSet<QObject *> m_pendingShutdowns;
};
