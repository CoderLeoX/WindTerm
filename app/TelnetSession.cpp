#include "TelnetSession.h"

#include <QMetaObject>
#include <QtGlobal>

TelnetSession::TelnetSession(QObject *parent)
    : ByteSession(parent), m_tcpSession(nullptr)
{
    connect(&m_tcpSession, &ByteSession::stateChanged, this, [this](const QString &state) {
        if (state == QStringLiteral("Connected")) {
            m_streamEnded = false;
            m_streamFinalized = false;
            m_protocolFailed = false;
            m_rxSealed = false;
            m_incompleteRx = false;
            m_lastProtocolError.clear();
            m_codec.resetConnection();
            QString error;
            const bool started = m_codec.begin([this](const QByteArray &frame) {
                return sendControlFrame(frame);
            }, m_columns, m_rows, &error);
            if (!started) {
                failProtocol(error);
                return;
            }
            setState(QStringLiteral("Connected"));
            return;
        }
        if (state == QStringLiteral("Disconnected") || state == QStringLiteral("Error")) {
            m_streamEnded = true;
            if (m_state != QStringLiteral("Error") || state == QStringLiteral("Error"))
                setState(state);
            return;
        }
        if (m_protocolFailed)
            return;
        if (state == QStringLiteral("Opening") || state == QStringLiteral("Closing"))
            setState(state);
    });
    connect(&m_tcpSession, &ByteSession::errorOccurred, this,
            [this](const QString &message) {
        if (m_protocolFailed && !m_lastProtocolError.isEmpty())
            return;
        emit errorOccurred(message);
    });
    connect(&m_tcpSession, &ByteSession::countersChanged, this, &ByteSession::countersChanged);
    connect(&m_tcpSession, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) {
        m_incompleteRx = m_incompleteRx || incomplete;
        if (m_tcpSession.bufferedReceiveBytes() == 0) {
            if (m_protocolFailed) {
                m_rxSealed = true;
                emit rxSealedChanged(true);
            }
        }
    });
    connect(&m_tcpSession, &ByteSession::shutdownFinished, this, [this] {
        m_shutdownRequested = false;
        emit shutdownFinished();
    });
}

bool TelnetSession::connectToHost(const QString &host, quint16 port, int timeoutMs)
{
    if (m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Connected")
        || m_state == QStringLiteral("Closing"))
        return false;
    const QString rawState = m_tcpSession.sessionState();
    if (rawState == QStringLiteral("Opening") || rawState == QStringLiteral("Connected")
        || rawState == QStringLiteral("Closing")) {
        setState(rawState);
        return false;
    }
    m_codec.resetConnection();
    m_streamEnded = false;
    m_streamFinalized = false;
    m_rxSealed = false;
    m_incompleteRx = false;
    m_protocolFailed = false;
    m_lastProtocolError.clear();
    const bool accepted = m_tcpSession.connectToHost(host, port, timeoutMs);
    if (!accepted) {
        const QString rejectedState = m_tcpSession.sessionState();
        m_streamEnded = rejectedState == QStringLiteral("Closing")
            || rejectedState == QStringLiteral("Disconnected")
            || rejectedState == QStringLiteral("Error");
        if (rejectedState != QStringLiteral("Opening") && rejectedState != QStringLiteral("Connected"))
            m_streamFinalized = true;
        setState(rejectedState);
    }
    return accepted;
}

void TelnetSession::disconnectSession()
{
    if (m_state == QStringLiteral("Disconnected") || m_state == QStringLiteral("Error"))
        return;
    setState(QStringLiteral("Closing"));
    m_tcpSession.disconnectSession();
}

bool TelnetSession::rxSealed() const
{
    return m_rxSealed;
}

bool TelnetSession::incompleteRx() const
{
    return m_incompleteRx || m_tcpSession.incompleteRx();
}

void TelnetSession::shutdownAsync()
{
    if (m_shutdownRequested)
        return;
    m_shutdownRequested = true;
    m_tcpSession.shutdownAsync();
}

qint64 TelnetSession::sendBytes(const QByteArray &bytes)
{
    if (!isConnected()) {
        emit errorOccurred(QStringLiteral("Telnet is not connected. Connect to a host before sending."));
        return -1;
    }
    const qsizetype userLimit = MaxTxBytes - ControlReserveBytes;
    const qsizetype available = userLimit - qMin(userLimit, m_tcpSession.pendingWriteBytes());
    if (bytes.size() > available) {
        emit errorOccurred(QStringLiteral("The Telnet transmit queue has reached its 1 MiB cap (4 KiB reserved for protocol control). This input was rejected; wait for queued bytes to drain and retry."));
        return -1;
    }
    QByteArray wireBytes;
    QString error;
    if (!m_codec.encodeUserData(bytes, &wireBytes, &error)) {
        emit errorOccurred(error);
        return -1;
    }
    if (wireBytes.size() > userLimit - qMin(userLimit, m_tcpSession.pendingWriteBytes())) {
        emit errorOccurred(QStringLiteral("The Telnet transmit queue has reached its 1 MiB cap (4 KiB reserved for protocol control). This input was rejected; wait for queued bytes to drain and retry."));
        return -1;
    }
    if (!m_tcpSession.trySendBytes(wireBytes)) {
        emit errorOccurred(QStringLiteral("The Telnet transmit queue is full or the connection is closing. This input was rejected; reconnect if the state changed."));
        return -1;
    }
    return bytes.size();
}

QByteArray TelnetSession::takeReceivedBytes(int maxBytes)
{
    if (m_protocolFailed) {
        constexpr int DrainChunkBytes = 64 * 1024;
        m_tcpSession.takeReceivedBytes(qMin(qMax(0, maxBytes), DrainChunkBytes));
        if (m_tcpSession.rxSealed() && m_tcpSession.bufferedReceiveBytes() == 0 && !m_rxSealed) {
            m_rxSealed = true;
            m_incompleteRx = true;
            emit rxSealedChanged(true);
        }
        return {};
    }
    QByteArray applicationBytes;
    const QByteArray wireBytes = m_tcpSession.takeReceivedBytes(qMax(0, maxBytes));
    QString error;
    if (!wireBytes.isEmpty() && !m_codec.feed(wireBytes, &applicationBytes, &error)) {
        failProtocol(error);
        return applicationBytes;
    }
    finishStreamIfNeeded(&applicationBytes);
    return applicationBytes;
}

int TelnetSession::bufferedReceiveBytes() const
{
    const int queued = m_tcpSession.bufferedReceiveBytes();
    if (m_protocolFailed)
        return queued;
    return queued + ((m_streamEnded && !m_streamFinalized) ? 1 : 0);
}

qint64 TelnetSession::receivedBytesDropped() const { return m_tcpSession.receivedBytesDropped(); }
qint64 TelnetSession::txBytesDiscarded() const { return m_tcpSession.txBytesDiscarded(); }
qsizetype TelnetSession::pendingWriteBytes() const { return m_tcpSession.pendingWriteBytes(); }

bool TelnetSession::setWindowSize(int columns, int rows)
{
    m_columns = qBound(1, columns, 65535);
    m_rows = qBound(1, rows, 65535);
    if (!isConnected())
        return true;
    QString error;
    if (!m_codec.setWindowSize(m_columns, m_rows, &error)) {
        failProtocol(error);
        return false;
    }
    return true;
}

bool TelnetSession::sendControlFrame(const QByteArray &frame)
{
    return m_tcpSession.trySendControlBytes(frame);
}

void TelnetSession::failProtocol(const QString &message)
{
    if (m_protocolFailed)
        return;
    m_protocolFailed = true;
    m_lastProtocolError = message;
    m_streamEnded = true;
    m_streamFinalized = true;
    setState(QStringLiteral("Error"));
    m_tcpSession.disconnectSession();
    QMetaObject::invokeMethod(this, [this, message] { emit errorOccurred(message); },
                              Qt::QueuedConnection);
}

void TelnetSession::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state);
}

void TelnetSession::finishStreamIfNeeded(QByteArray *applicationBytes)
{
    if (m_protocolFailed || !m_streamEnded || m_streamFinalized
        || m_tcpSession.bufferedReceiveBytes() != 0)
        return;
    m_codec.finish(applicationBytes);
    m_streamFinalized = true;
    if (m_tcpSession.rxSealed()) {
        m_rxSealed = true;
        emit rxSealedChanged(incompleteRx());
    }
    emit countersChanged();
}
