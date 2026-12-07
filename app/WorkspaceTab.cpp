#include "WorkspaceTab.h"
#include "SessionWorkspacePolicy.h"

#include <QFormLayout>
#include <QVBoxLayout>
#include <QDir>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QUuid>

WorkspaceTab::WorkspaceTab(const SessionProfile &profile, QWidget *parentWidget,
                           std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> frameBudget,
                           QObject *parent)
    : QObject(parent), m_id(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()),
      m_profile(profile), m_page(new QWidget(parentWidget)),
      m_terminal(new TerminalWidget(std::move(frameBudget), m_page))
{
    auto *layout = new QVBoxLayout(m_page);
    layout->setContentsMargins(0, 0, 0, 0);
    m_terminalViews = new QStackedWidget(m_page);
    m_terminalViews->setObjectName(QStringLiteral("workspaceTerminalViews"));
    m_terminalViews->addWidget(m_terminal);
    m_serialRxHexOutput = new QPlainTextEdit(m_terminalViews);
    m_serialRxHexOutput->setObjectName(QStringLiteral("serialRxHexOutput"));
    m_serialRxHexOutput->setReadOnly(true);
    m_serialRxHexOutput->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_serialRxHexOutput->setMaximumBlockCount(4096);
    m_serialRxHexOutput->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_terminalViews->addWidget(m_serialRxHexOutput);
    layout->addWidget(m_terminalViews);

    const auto facadePlan = SessionWorkspacePolicy::facadePlan(m_profile.transport);
    if (facadePlan.serial) m_serial = std::make_unique<SerialSession>();
    if (facadePlan.rawTcp) m_tcp = std::make_unique<RawTcpSession>();
    if (facadePlan.telnet) m_telnet = std::make_unique<TelnetSession>();
    if (facadePlan.ssh) m_ssh = std::make_unique<SshSession>();
    if (facadePlan.localShell) m_localShell = std::make_unique<LocalShellSession>();
    m_activeSession = sessionFor(m_profile.transport);

    connect(m_terminal, &TerminalWidget::middleClickPasteRequested, this,
            [this](const QString &text) {
        if (canAcceptUserInput())
            sendPasteText(text);
    });
    connect(m_terminal, &TerminalWidget::rightClickPasteRequested, this,
            [this](const QString &text) {
        if (canAcceptUserInput())
            sendPasteText(text);
    });

    auto connectSession = [this](ByteSession *session) {
        if (!session)
            return;
        connect(session, &ByteSession::stateChanged, this,
                [this, session](const QString &state) { onSessionState(session, state); });
        connect(session, &ByteSession::errorOccurred, this,
                [this](const QString &message) { emit errorOccurred(this, message); });
        connect(session, &ByteSession::countersChanged, this,
                [this] { emit countersChanged(this); });
        connect(session, &ByteSession::rxSealedChanged, this,
                [this, session](bool incomplete) { onReceiveSealed(session, incomplete); });
        connect(session, &ByteSession::shutdownFinished, this,
                [this, session] { emit shutdownCompleted(this, session); });
    };
    connectSession(m_serial.get());
    connectSession(m_tcp.get());
    connectSession(m_telnet.get());
    connectSession(m_ssh.get());
    connectSession(m_localShell.get());
    if (m_ssh) {
    connect(m_ssh.get(), &SshSession::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port, const QString &type,
                   const QString &fingerprint) {
        emit sshHostKeyRequested(this, id, host, port, type, fingerprint);
    });
    connect(m_ssh.get(), &SshSession::credentialsRequested, this,
            [this](quint64 id, bool privateKey) { emit sshCredentialsRequested(this, id, privateKey); });
    }
    connect(this, &WorkspaceTab::shutdownCompleted, this,
            [this](WorkspaceTab *, QObject *owner) {
        if (!m_shutdownStarted || m_retired)
            return;
        m_pendingShutdowns.remove(owner);
        if (SessionWorkspacePolicy::mayRetire(m_finishedInput, m_pendingShutdowns.size())) {
            m_retired = true;
            emit retired(this);
        }
    });

    connect(m_terminal, &TerminalWidget::sendRequested, this, [this](const QByteArray &bytes) {
        SessionWorkspacePolicy::routeUserInput(m_inputActive, m_closeRequested,
            m_activeSession != nullptr, bytes, [this](const QByteArray &payload) {
                m_activeSession->sendBytes(payload);
            });
    });
    connect(m_terminal, &TerminalWidget::responseRequested, this, [this](const QByteArray &bytes) {
        SessionWorkspacePolicy::routeParserResponse(m_closeRequested, m_activeSession != nullptr,
            bytes, [this](const QByteArray &payload) { m_activeSession->sendBytes(payload); });
    });
}

SftpSession *WorkspaceTab::ensureSftpSession()
{
    if (m_profile.transport != SessionTransport::Ssh || m_closeRequested || m_retired)
        return nullptr;
    if (m_sftp)
        return m_sftp.get();

    m_sftp = std::make_unique<SftpSession>();
    connect(m_sftp.get(), &SftpSession::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port, const QString &type,
                   const QString &fingerprint) {
        emit sftpHostKeyRequested(this, id, host, port, type, fingerprint);
    });
    connect(m_sftp.get(), &SftpSession::credentialsRequested, this,
            [this](quint64 id, bool privateKey) {
        emit sftpCredentialsRequested(this, id, privateKey);
    });
    connect(m_sftp.get(), &SftpSession::stateChanged, this,
            [this](quint64 id, const QString &state) {
        emit sftpStateChanged(this, id, state);
    });
    connect(m_sftp.get(), &SftpSession::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        emit sftpErrorOccurred(this, id, message);
    });
    connect(m_sftp.get(), &SftpSession::progressChanged, this,
            [this](quint64 id, const QString &phase) {
        emit sftpProgressChanged(this, id, phase);
    });
    connect(m_sftp.get(), &SftpSession::shutdownFinished, this,
            [this] { emit shutdownCompleted(this, m_sftp.get()); });
    return m_sftp.get();
}

QString WorkspaceTab::state() const
{
    return m_activeSession ? m_activeSession->sessionState() : QStringLiteral("Disconnected");
}

int WorkspaceTab::bufferedReceiveBytes() const
{
    return m_activeSession ? m_activeSession->bufferedReceiveBytes() : 0;
}

qint64 WorkspaceTab::receivedBytesDropped() const
{
    return m_activeSession ? m_activeSession->receivedBytesDropped() : 0;
}

ByteSession *WorkspaceTab::sessionFor(SessionTransport transport)
{
    switch (transport) {
    case SessionTransport::Serial: return m_serial.get();
    case SessionTransport::RawTcp: return m_tcp.get();
    case SessionTransport::Telnet: return m_telnet.get();
    case SessionTransport::Ssh: return m_ssh.get();
    case SessionTransport::LocalShell: return m_localShell.get();
    }
    return nullptr;
}

bool WorkspaceTab::start()
{
    if (m_closeRequested || m_finishPending || m_activeSession
        && (m_activeSession->isConnected() || m_activeSession->isOpening()))
        return false;
    m_activeSession = sessionFor(m_profile.transport);
    if (!m_activeSession)
        return false;
    ++m_generation;
    m_drainGate.begin(m_generation);
    m_finishPending = false;
    m_finishedInput = false;
    m_incompleteRx = false;
    m_terminal->resetSession();
    m_serialRxHexDump.reset();
    m_serialRxHexOutput->clear();
    m_terminalViews->setCurrentWidget(m_serialRxHexViewEnabled
        ? static_cast<QWidget *>(m_serialRxHexOutput) : static_cast<QWidget *>(m_terminal));
    const int columns = m_terminal->cellColumns();
    const int rows = m_terminal->cellRows();
    bool started = false;
    if (m_profile.transport == SessionTransport::Serial) {
        const auto parity = m_profile.parity == QStringLiteral("even") ? QSerialPort::EvenParity
            : m_profile.parity == QStringLiteral("odd") ? QSerialPort::OddParity
            : m_profile.parity == QStringLiteral("space") ? QSerialPort::SpaceParity
            : m_profile.parity == QStringLiteral("mark") ? QSerialPort::MarkParity : QSerialPort::NoParity;
        const auto stop = m_profile.stopBits == QStringLiteral("1.5") ? QSerialPort::OneAndHalfStop
            : m_profile.stopBits == QStringLiteral("2") ? QSerialPort::TwoStop : QSerialPort::OneStop;
        const auto flow = m_profile.flowControl == QStringLiteral("hardware") ? QSerialPort::HardwareControl
            : m_profile.flowControl == QStringLiteral("software") ? QSerialPort::SoftwareControl
            : QSerialPort::NoFlowControl;
        started = m_serial->connectPort(m_profile.portName, m_profile.baudRate,
            static_cast<QSerialPort::DataBits>(m_profile.dataBits), parity, stop, flow);
    } else if (m_profile.transport == SessionTransport::RawTcp) {
        started = m_tcp->connectToHost(m_profile.host, static_cast<quint16>(m_profile.port));
    } else if (m_profile.transport == SessionTransport::Telnet) {
        m_telnet->setWindowSize(columns, rows);
        started = m_telnet->connectToHost(m_profile.host, static_cast<quint16>(m_profile.port));
    } else if (m_profile.transport == SessionTransport::Ssh) {
        const bool privateKey = m_profile.authMode == QStringLiteral("privateKey");
        started = m_ssh->connectToHost(m_profile.host, static_cast<quint16>(m_profile.port),
            m_profile.username, privateKey, m_profile.privateKeyPath, columns, rows);
    } else if (m_profile.transport == SessionTransport::LocalShell) {
        started = m_localShell->start(m_profile.localShell, m_profile.workingDirectory, columns, rows);
    }
    if (!started) {
        m_finishPending = true;
        if (m_activeSession->rxSealed())
            onReceiveSealed(m_activeSession, m_activeSession->incompleteRx());
    }
    return started;
}

void WorkspaceTab::cancelOpening()
{
    if (!m_activeSession)
        return;
    if (m_activeSession == m_serial.get()) m_serial->cancelOpen();
    else if (m_activeSession == m_ssh.get()) m_ssh->cancelOpening();
    else m_activeSession->disconnectSession();
}

void WorkspaceTab::requestDisconnect()
{
    if (!m_activeSession)
        return;
    if (m_activeSession->isOpening()) {
        cancelOpening();
        return;
    }
    m_activeSession->disconnectSession();
}

void WorkspaceTab::requestClose()
{
    if (m_closeRequested || m_retired)
        return;
    m_closeRequested = true;
    emit closing(this);
    setInputActive(false);
    m_terminal->setEnabled(false);
    if (m_sftp && m_sftp->sessionState() != QStringLiteral("Disconnected")
        && m_sftp->sessionState() != QStringLiteral("Error")
        && m_sftp->sessionState() != QStringLiteral("Cancelled"))
        m_sftp->disconnectSession();
    if (m_activeSession && (!m_activeSession->rxSealed() || m_activeSession->isConnected()
        || m_activeSession->isOpening() || m_activeSession->sessionState() == QStringLiteral("Closing")))
        requestDisconnect();
    else if (m_activeSession)
        m_finishPending = true;
    else
        m_finishedInput = true;
    if (m_finishedInput && (!m_activeSession || m_activeSession->bufferedReceiveBytes() == 0)) {
        beginShutdown();
        return;
    }
    advanceClose();
}

QByteArray WorkspaceTab::takeReceivedBytes(int maximum)
{
    if (!m_activeSession)
        return {};
    const QByteArray bytes = m_activeSession->takeReceivedBytes(maximum);
    displayReceivedBytes(bytes);
    advanceClose();
    return bytes;
}

void WorkspaceTab::displayReceivedBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    if (m_profile.transport == SessionTransport::Serial && m_serialRxHexViewEnabled) {
        const QString formatted = m_serialRxHexDump.append(bytes);
        if (!formatted.isEmpty())
            m_serialRxHexOutput->appendPlainText(formatted);
    } else {
        m_terminal->feedBytes(bytes);
    }
}

void WorkspaceTab::setSerialRxHexViewEnabled(bool enabled)
{
    if (m_profile.transport != SessionTransport::Serial || m_closeRequested
        || m_serialRxHexViewEnabled == enabled)
        return;
    m_serialRxHexViewEnabled = enabled;
    m_serialRxHexDump.reset();
    m_serialRxHexOutput->clear();
    // Do not carry a partial escape or UTF-8 parser state across raw/terminal mode.
    m_terminal->resetSession();
    m_terminalViews->setCurrentWidget(enabled
        ? static_cast<QWidget *>(m_serialRxHexOutput) : static_cast<QWidget *>(m_terminal));
}

void WorkspaceTab::clearSerialRxHexView()
{
    if (m_profile.transport != SessionTransport::Serial || !m_serialRxHexViewEnabled)
        return;
    m_serialRxHexDump.reset();
    m_serialRxHexOutput->clear();
}

void WorkspaceTab::resizeTerminal(int columns, int rows)
{
    if (!SessionWorkspacePolicy::acceptsResize(m_inputActive, m_closeRequested) || !m_activeSession)
        return;
    if (m_telnet) m_telnet->setWindowSize(columns, rows);
    if (m_ssh) m_ssh->setWindowSize(columns, rows);
    if (m_localShell) m_localShell->resize(columns, rows);
}

void WorkspaceTab::setInputActive(bool active)
{
    m_inputActive = active;
    m_terminal->setInputActive(active && !m_closeRequested);
    if (active && !m_closeRequested)
        resizeTerminal(m_terminal->cellColumns(), m_terminal->cellRows());
}

bool WorkspaceTab::canAcceptUserInput() const
{
    return m_inputActive && !m_closeRequested && !m_retired && m_activeSession
        && m_activeSession->isConnected();
}

bool WorkspaceTab::sendPasteText(const QString &text)
{
    if (!canAcceptUserInput())
        return false;
    m_terminal->sendPasteText(text);
    return true;
}

void WorkspaceTab::onSessionState(ByteSession *session, const QString &state)
{
    if (session == m_ssh.get() && (state == QStringLiteral("Disconnected")
        || state == QStringLiteral("Error") || state == QStringLiteral("Cancelled"))) {
        if (m_sftp && m_sftp->sessionState() != QStringLiteral("Disconnected")
            && m_sftp->sessionState() != QStringLiteral("Error")
            && m_sftp->sessionState() != QStringLiteral("Cancelled"))
            m_sftp->disconnectSession();
    }
    if (session == m_activeSession && (state == QStringLiteral("Disconnected")
        || state == QStringLiteral("Error") || state == QStringLiteral("Cancelled")))
        m_finishPending = true;
    emit stateChanged(this, session, state);
    advanceClose();
}

void WorkspaceTab::onReceiveSealed(ByteSession *session, bool incomplete)
{
    if (session != m_activeSession)
        return;
    m_incompleteRx = m_incompleteRx || incomplete;
    m_drainGate.seal(m_generation, incomplete);
    emit receiveSealed(this, m_incompleteRx);
    advanceClose();
}

void WorkspaceTab::advanceClose()
{
    if (!m_activeSession)
        return;
    if (m_closeRequested && m_finishedInput && m_activeSession->rxSealed()
        && m_activeSession->bufferedReceiveBytes() == 0) {
        beginShutdown();
        return;
    }
    if (!m_finishPending || !SessionWorkspacePolicy::mayFinishInput(
            m_activeSession->rxSealed(), m_activeSession->bufferedReceiveBytes(), m_finishedInput))
        return;
    if (!m_drainGate.finish(m_generation, 0))
        return;
    m_terminal->finishInput();
    m_finishedInput = true;
    m_finishPending = false;
    if (m_closeRequested)
        beginShutdown();
}

void WorkspaceTab::beginShutdown()
{
    if (m_shutdownStarted || !m_closeRequested || !m_finishedInput)
        return;
    m_shutdownStarted = true;
    const QList<ByteSession *> sessions{m_serial.get(), m_tcp.get(), m_telnet.get(),
                                        m_ssh.get(), m_localShell.get()};
    for (ByteSession *session : sessions) {
        if (session) {
            m_pendingShutdowns.insert(session);
            session->shutdownAsync();
        }
    }
    if (m_sftp) {
        m_pendingShutdowns.insert(m_sftp.get());
        m_sftp->shutdownAsync();
    }
    if (SessionWorkspacePolicy::mayRetire(m_finishedInput, m_pendingShutdowns.size())) {
        m_retired = true;
        emit retired(this);
    }
}
