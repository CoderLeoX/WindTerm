#include "RawTcpWorker.h"

#include <QAbstractSocket>
#include <QMutexLocker>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

void RawTcpWorker::initialize()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_socket = new QTcpSocket(this);
    m_socket->setReadBufferSize(64 * 1024);
    connect(m_socket, &QTcpSocket::readyRead, this, &RawTcpWorker::readAvailable);
    connect(m_socket, &QTcpSocket::bytesWritten, this, [this](qint64 count) {
        QMutexLocker lock(&m_mutex);
        m_outstanding = qMax<qint64>(0, m_outstanding - count);
        lock.unlock();
        drainWrites();
    });
    connect(m_socket, &QTcpSocket::connected, this, [this] {
        if (m_connectTimer)
            m_connectTimer->stop();
        {
            QMutexLocker lock(&m_mutex);
            if (m_generation != m_activeRequestId || m_shuttingDown)
                return;
            m_acceptWrites = true;
        }
        emit stateChanged(m_activeRequestId, QStringLiteral("Connected"));
    });
    connect(m_socket, &QTcpSocket::disconnected, this, &RawTcpWorker::handleDisconnected);
    connect(m_socket, &QTcpSocket::errorOccurred, this, &RawTcpWorker::handleSocketError);

    m_connectTimer = new QTimer(this);
    m_connectTimer->setSingleShot(true);
    connect(m_connectTimer, &QTimer::timeout, this, [this] {
        const quint64 id = m_activeRequestId;
        if (m_socket->state() == QAbstractSocket::HostLookupState
            || m_socket->state() == QAbstractSocket::ConnectingState) {
            m_explicitClose = true;
            clearGeneration(id);
            m_socket->abort();
            emit stateChanged(id, QStringLiteral("Error"));
            emit errorOccurred(id, QStringLiteral("TCP connection timed out. Check the host, port, network route, and firewall, then retry."));
        }
    });
    m_writeTimer = new QTimer(this);
    m_writeTimer->setInterval(5);
    connect(m_writeTimer, &QTimer::timeout, this, &RawTcpWorker::drainWrites);
    m_writeTimer->start();
}

bool RawTcpWorker::enqueueWrite(const QByteArray &bytes, quint64 requestId)
{
    QMutexLocker lock(&m_mutex);
    const qint64 pending = m_tx.size() + m_outstanding + m_writeInProgress;
    if (!m_acceptWrites || requestId != m_generation || bytes.size() > MaxTxBytes - pending)
        return false;
    m_tx.append(bytes);
    return true;
}

QByteArray RawTcpWorker::takeReceivedBytes(int maxBytes)
{
    QMutexLocker lock(&m_mutex);
    const int count = qMin(qMax(0, maxBytes), m_rx.size());
    const QByteArray result = m_rx.left(count);
    m_rx.remove(0, count);
    return result;
}

int RawTcpWorker::bufferedReceiveBytes() const { QMutexLocker lock(&m_mutex); return m_rx.size(); }
qint64 RawTcpWorker::receivedBytesDropped() const { QMutexLocker lock(&m_mutex); return m_rxDropped; }
qint64 RawTcpWorker::txBytesDiscarded() const { QMutexLocker lock(&m_mutex); return m_txDiscarded; }
qsizetype RawTcpWorker::pendingWriteBytes() const { QMutexLocker lock(&m_mutex); return m_tx.size() + m_outstanding + m_writeInProgress; }

void RawTcpWorker::connectToHost(const QString &host, quint16 port, int timeoutMs, quint64 requestId)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_shuttingDown || !m_socket || requestId < m_activeRequestId)
        return;
    m_activeRequestId = requestId;
    m_explicitClose = true;
    startGeneration(requestId);
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort();
    // Drop bytes that may still have been buffered by the previous socket generation.
    m_socket->readAll();
    m_explicitClose = false;
    if (host.trimmed().isEmpty() || port == 0) {
        finishConnection(requestId, QStringLiteral("Error"),
                         QStringLiteral("Enter a host name or IP address and a port from 1 to 65535, then retry."));
        return;
    }
    m_connectTimer->start(qBound(1000, timeoutMs, 120000));
    m_socket->connectToHost(host.trimmed(), port);
}

void RawTcpWorker::disconnectSession(quint64 requestId)
{
    if (requestId < m_activeRequestId)
        return;
    m_activeRequestId = requestId;
    m_explicitClose = true;
    if (m_connectTimer)
        m_connectTimer->stop();
    clearGeneration(requestId);
    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort();
    emit stateChanged(requestId, QStringLiteral("Disconnected"));
}

void RawTcpWorker::shutdown()
{
    m_shuttingDown = true;
    if (m_connectTimer)
        m_connectTimer->stop();
    if (m_writeTimer)
        m_writeTimer->stop();
    m_explicitClose = true;
    clearGeneration(m_activeRequestId);
    if (m_socket)
        m_socket->abort();
}

void RawTcpWorker::readAvailable()
{
    const QByteArray bytes = m_socket->readAll();
    if (bytes.isEmpty())
        return;
    QMutexLocker lock(&m_mutex);
    const int keep = qBound(0, MaxRxBytes - m_rx.size(), bytes.size());
    if (keep > 0)
        m_rx.append(bytes.constData(), keep);
    m_rxDropped += bytes.size() - keep;
}

void RawTcpWorker::drainWrites()
{
    if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState)
        return;
    QByteArray batch;
    const quint64 id = m_activeRequestId;
    {
        QMutexLocker lock(&m_mutex);
        if (!m_acceptWrites || m_generation != id)
            return;
        const qint64 capacity = MaxTxBytes - m_outstanding;
        if (capacity <= 0 || m_tx.isEmpty())
            return;
        batch = m_tx.left(qMin<qint64>(m_tx.size(), qMin<qint64>(capacity, 64 * 1024)));
        m_tx.remove(0, batch.size());
        m_writeInProgress = batch.size();
    }
    const qint64 accepted = m_socket->write(batch);
    QMutexLocker lock(&m_mutex);
    const bool generationActive = m_acceptWrites && m_generation == id;
    m_writeInProgress = 0;
    if (!generationActive) {
        // abort/error may invalidate the generation synchronously from write().
        // Never replay any portion into the next connection.
        m_txDiscarded += batch.size();
        return;
    }
    if (accepted < 0) {
        m_tx.prepend(batch);
    } else {
        m_outstanding += accepted;
        if (accepted < batch.size())
            m_tx.prepend(batch.mid(static_cast<int>(accepted)));
    }
}

void RawTcpWorker::handleSocketError()
{
    if (!m_socket || m_socket->error() == QAbstractSocket::UnknownSocketError)
        return;
    const quint64 id = m_activeRequestId;
    if (m_socket->error() == QAbstractSocket::RemoteHostClosedError) {
        // Qt reports RemoteHostClosedError before disconnected(). Consume data
        // still buffered by QTcpSocket, then retire TX without aborting the
        // socket or discarding bytes already in the application RX queue.
        readAvailable();
        if (m_remoteClosePending && m_remoteCloseRequestId == id)
            return;
        m_remoteClosePending = true;
        m_remoteCloseRequestId = id;
        clearGeneration(id);
        emit stateChanged(id, QStringLiteral("Disconnected"));
        return;
    }
    if (m_explicitClose)
        return;
    const QString detail = m_socket->errorString();
    m_explicitClose = true;
    if (m_connectTimer)
        m_connectTimer->stop();
    clearGeneration(id);
    m_socket->abort();
    emit stateChanged(id, QStringLiteral("Error"));
    emit errorOccurred(id, QStringLiteral("TCP connection failed: %1. Check host name/address, port, route, firewall, and server availability, then reconnect. No encryption is used by this transport." ).arg(detail));
}

void RawTcpWorker::handleDisconnected()
{
    if (m_remoteClosePending) {
        const quint64 closedId = m_remoteCloseRequestId;
        m_remoteClosePending = false;
        // A reconnect may have installed a newer generation while Qt was
        // delivering the old disconnected notification. Never close it.
        if (closedId != m_activeRequestId || closedId != m_generation)
            return;
        if (m_connectTimer)
            m_connectTimer->stop();
        readAvailable();
        clearGeneration(closedId);
        emit stateChanged(closedId, QStringLiteral("Disconnected"));
        return;
    }
    if (m_shuttingDown || m_explicitClose)
        return;
    if (m_connectTimer)
        m_connectTimer->stop();
    const quint64 id = m_activeRequestId;
    readAvailable();
    clearGeneration(id);
    emit stateChanged(id, QStringLiteral("Disconnected"));
}

void RawTcpWorker::finishConnection(quint64 requestId, const QString &state, const QString &message)
{
    clearGeneration(requestId);
    emit stateChanged(requestId, state);
    if (!message.isEmpty())
        emit errorOccurred(requestId, message);
}

void RawTcpWorker::startGeneration(quint64 requestId)
{
    QMutexLocker lock(&m_mutex);
    m_generation = requestId;
    m_acceptWrites = false;
    m_txDiscarded += m_tx.size() + m_outstanding;
    m_tx.clear();
    m_outstanding = 0;
    m_rx.clear();
}

void RawTcpWorker::clearGeneration(quint64 requestId)
{
    QMutexLocker lock(&m_mutex);
    m_generation = requestId;
    m_acceptWrites = false;
    m_txDiscarded += m_tx.size() + m_outstanding;
    m_tx.clear();
    m_outstanding = 0;
}
