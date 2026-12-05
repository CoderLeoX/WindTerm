#include "RawTcpSession.h"
#include "RawTcpWorker.h"

#include <QMetaObject>

RawTcpSession::RawTcpSession(QObject *parent)
    : ByteSession(parent)
{
    m_worker = new RawTcpWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &RawTcpWorker::initialize);
    connect(m_worker, &RawTcpWorker::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &RawTcpWorker::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(message);
    });
    connect(m_worker, &RawTcpWorker::receiveSealed, this,
            [this](quint64 id, bool incomplete) {
        if (id != m_requestId)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    connect(&m_ioThread, &QThread::finished, this, [this] {
        m_worker = nullptr;
        m_shutdownRequested = false;
        emit shutdownFinished();
    });
    m_ioThread.start();
}

RawTcpSession::~RawTcpSession()
{
    if (m_worker && m_ioThread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
        m_ioThread.quit();
        m_ioThread.wait();
        m_worker = nullptr;
    }
}

bool RawTcpSession::connectToHost(const QString &host, quint16 port, int timeoutMs)
{
    if (m_shutdownRequested)
        return false;
    if (!m_worker && !ensureWorker())
        return false;
    if (m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Connected")
        || m_state == QStringLiteral("Closing"))
        return false;
    if (!rxSealed() || bufferedReceiveBytes() > 0) {
        emit errorOccurred(QStringLiteral("Drain the previous TCP receive generation before reconnecting."));
        return false;
    }
    const quint64 id = ++m_requestId;
    m_rxSealed = false;
    m_incompleteRx = false;
    setState(QStringLiteral("Opening"));
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, host, port, timeoutMs, id] {
            worker->connectToHost(host, port, timeoutMs, id);
        }, Qt::QueuedConnection);
    if (!queued) {
        m_rxSealed = true;
        m_incompleteRx = true;
        emit rxSealedChanged(true);
        setState(QStringLiteral("Error"));
        emit errorOccurred(QStringLiteral("Could not schedule the TCP connection. Check application resources and retry."));
    }
    return queued;
}

void RawTcpSession::disconnectSession()
{
    if (m_state == QStringLiteral("Disconnected") || m_state == QStringLiteral("Error"))
        return;
    const quint64 id = ++m_requestId;
    setState(QStringLiteral("Closing"));
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, id] { worker->disconnectSession(id); },
                              Qt::QueuedConnection);
}

bool RawTcpSession::isConnected() const { return m_state == QStringLiteral("Connected"); }
bool RawTcpSession::isOpening() const { return m_state == QStringLiteral("Opening"); }

qint64 RawTcpSession::sendBytes(const QByteArray &bytes)
{
    if (!isConnected()) {
        emit errorOccurred(QStringLiteral("TCP is not connected. Connect to a host before sending."));
        return -1;
    }
    if (!trySendBytes(bytes)) {
        emit errorOccurred(QStringLiteral("The TCP transmit queue is full or the connection is closing (1 MiB cap). Wait for the state to settle, reconnect if needed, then retry; this payload was rejected."));
        return -1;
    }
    return bytes.size();
}

bool RawTcpSession::trySendBytes(const QByteArray &bytes)
{
    return isConnected() && m_worker->enqueueWrite(bytes, m_requestId);
}

bool RawTcpSession::trySendControlBytes(const QByteArray &bytes)
{
    constexpr qsizetype MaxTxBytes = 1024 * 1024;
    return isConnected() && bytes.size() <= MaxTxBytes - pendingWriteBytes()
        && m_worker->enqueueWrite(bytes, m_requestId);
}

QByteArray RawTcpSession::takeReceivedBytes(int maxBytes)
{
    return m_worker ? m_worker->takeReceivedBytes(maxBytes) : QByteArray{};
}
int RawTcpSession::bufferedReceiveBytes() const
{
    return m_worker ? m_worker->bufferedReceiveBytes() : 0;
}
qint64 RawTcpSession::receivedBytesDropped() const
{
    return m_worker ? m_worker->receivedBytesDropped() : 0;
}
qint64 RawTcpSession::txBytesDiscarded() const
{
    return m_worker ? m_worker->txBytesDiscarded() : 0;
}
qsizetype RawTcpSession::pendingWriteBytes() const
{
    return m_worker ? m_worker->pendingWriteBytes() : 0;
}

void RawTcpSession::shutdownAsync()
{
    if (m_shutdownRequested)
        return;
    if (!m_worker || !m_ioThread.isRunning()) {
        emit shutdownFinished();
        return;
    }
    m_shutdownRequested = true;
    RawTcpWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [this, worker] {
        worker->shutdown();
        m_ioThread.quit();
    }, Qt::QueuedConnection);
}

bool RawTcpSession::ensureWorker()
{
    if (m_worker)
        return m_ioThread.isRunning();
    m_worker = new RawTcpWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &RawTcpWorker::initialize);
    connect(m_worker, &RawTcpWorker::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &RawTcpWorker::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(message);
    });
    connect(m_worker, &RawTcpWorker::receiveSealed, this,
            [this](quint64 id, bool incomplete) {
        if (id != m_requestId)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    m_ioThread.start();
    return true;
}

void RawTcpSession::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state);
}
