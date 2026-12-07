#include "SshSession.h"
#include "SshWorker.h"
#include "SshLocalForwardPolicy.h"

#include <QDir>
#include <QMetaObject>
#include <QStandardPaths>

SshSession::SshSession(QObject *parent)
    : ByteSession(parent)
{
    m_worker = new SshWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &SshWorker::initialize);
    connect(m_worker, &SshWorker::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &SshWorker::progressChanged, this,
            [this](quint64 id, const QString &phase) {
        if (id == m_requestId)
            emit progressChanged(phase);
    });
    connect(m_worker, &SshWorker::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port,
                   const QString &keyType, const QString &fingerprint) {
        if (id == m_requestId && isOpening())
            emit hostKeyVerificationRequested(id, host, port, keyType, fingerprint);
    });
    connect(m_worker, &SshWorker::credentialsRequested, this,
            [this](quint64 id, bool privateKey) {
        if (id == m_requestId && isOpening())
            emit credentialsRequested(id, privateKey);
    });
    connect(m_worker, &SshWorker::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(message);
    });
    connect(m_worker, &SshWorker::rxSealed, this,
            [this](quint64 id, bool incomplete) {
        if (id != m_requestId)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    connect(m_worker, &SshWorker::localForwardStarted, this,
            [this](quint64, quint64 forwardId, quint16 port) {
        if (forwardId != m_forwardId)
            return;
        m_forwardPending = false;
        m_forwardActive = true;
        m_forwardLocalPort = port;
        emit localForwardStarted(forwardId, port);
    });
    connect(m_worker, &SshWorker::localForwardStopped, this,
            [this](quint64, quint64 forwardId) {
        if (forwardId != m_forwardId)
            return;
        m_forwardPending = false;
        m_forwardActive = false;
        m_forwardLocalPort = 0;
        emit localForwardStopped(forwardId);
    });
    connect(m_worker, &SshWorker::localForwardChannelOpened, this,
            [this](quint64, quint64 forwardId) {
        if (forwardId == m_forwardId) emit localForwardChannelOpened(forwardId);
    });
    connect(m_worker, &SshWorker::localForwardError, this,
            [this](quint64, quint64 forwardId, const QString &message) {
        if (forwardId == m_forwardId) {
            // A direct-tcpip refusal or connection-cap notice is scoped to one
            // local client; the listener remains active and can be stopped.
            if (!m_forwardActive)
                m_forwardPending = false;
            emit localForwardError(forwardId, message);
        }
    });
    connect(&m_ioThread, &QThread::finished, this, [this] {
        m_worker = nullptr;
        m_shutdownRequested = false;
        emit shutdownFinished();
    });
    m_ioThread.start();
}

SshSession::~SshSession()
{
    if (m_worker && m_ioThread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
        m_ioThread.quit();
        m_ioThread.wait();
        m_worker = nullptr;
    }
}

bool SshSession::connectToHost(const QString &host, quint16 port, const QString &username,
                               bool usePrivateKey, const QString &privateKeyPath,
                               int columns, int rows, int timeoutMs)
{
    if (m_shutdownRequested || !ensureWorker())
        return false;
    if (isOpening() || isConnected() || m_state == QStringLiteral("Closing"))
        return false;
    if (!m_rxSealed || bufferedReceiveBytes() > 0) {
        emit errorOccurred(QStringLiteral("Drain the previous SSH terminal output before reconnecting."));
        return false;
    }

    const QString normalizedHost = host.trimmed();
    const QString normalizedUser = username.trimmed();
    const QString normalizedKeyPath = privateKeyPath.trimmed();
    if (normalizedHost.isEmpty() || port == 0 || normalizedUser.isEmpty()) {
        emit errorOccurred(QStringLiteral("Enter an SSH host, port from 1 to 65535, and username."));
        return false;
    }
    if (usePrivateKey && normalizedKeyPath.isEmpty()) {
        emit errorOccurred(QStringLiteral("Choose a private-key file before connecting."));
        return false;
    }

    const QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDirectory.isEmpty()) {
        emit errorOccurred(QStringLiteral("The application configuration directory is unavailable; SSH host keys cannot be stored safely."));
        return false;
    }
    const QString knownHostsPath = QDir(configDirectory).filePath(QStringLiteral("ssh/known_hosts"));
    const quint64 id = ++m_requestId;
    m_rxSealed = false;
    m_incompleteRx = false;
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);

    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, id, normalizedHost, port, normalizedUser, usePrivateKey,
         normalizedKeyPath, knownHostsPath, columns = m_columns, rows = m_rows,
         timeoutMs] {
            worker->connectToHost(id, normalizedHost, port, normalizedUser, usePrivateKey,
                                  normalizedKeyPath, knownHostsPath, columns, rows, timeoutMs);
        }, Qt::QueuedConnection);
    if (!queued) {
        m_rxSealed = true;
        m_incompleteRx = true;
        emit rxSealedChanged(true);
        setState(QStringLiteral("Error"));
        emit errorOccurred(QStringLiteral("Could not schedule the SSH worker. Check application resources and retry."));
        return false;
    }

    setState(QStringLiteral("Opening"));
    return true;
}

void SshSession::cancelOpening()
{
    if (!isOpening() || m_state == QStringLiteral("Cancelling"))
        return;
    m_worker->markCancelled(m_requestId);
    setState(QStringLiteral("Cancelling"));
}

void SshSession::answerHostKey(quint64 requestId, HostKeyDecision decision)
{
    if (requestId != m_requestId || !isOpening())
        return;
    QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, requestId, decision] {
            worker->answerHostKey(requestId, static_cast<int>(decision));
        }, Qt::QueuedConnection);
}

void SshSession::provideSecret(quint64 requestId, QByteArray secret)
{
    if (requestId != m_requestId || !isOpening()) {
        secret.fill('\0');
        return;
    }
    QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, requestId, secret = std::move(secret)]() mutable {
            worker->provideSecret(requestId, std::move(secret));
        }, Qt::QueuedConnection);
}

bool SshSession::setWindowSize(int columns, int rows)
{
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);
    if (!m_worker || (!isOpening() && !isConnected()))
        return true;
    return QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, id = m_requestId, columns = m_columns, rows = m_rows] {
            worker->resizePty(id, columns, rows);
        }, Qt::QueuedConnection);
}

bool SshSession::startLocalForward(quint16 localPort, const QString &remoteHost,
                                   quint16 remotePort)
{
    if (m_shutdownRequested || !isConnected() || !m_worker) {
        emit localForwardError(m_forwardId,
            QStringLiteral("Connect the SSH shell before starting a local forward."));
        return false;
    }
    if (m_forwardActive) {
        emit localForwardError(m_forwardId,
            QStringLiteral("This SSH tab already has an active local forward."));
        return false;
    }
    if (!SshLocalForwardPolicy::validEndpoint(remoteHost, remotePort)) {
        emit localForwardError(m_forwardId,
            QStringLiteral("Enter a valid SSH-reachable destination host and port."));
        return false;
    }
    const quint64 forwardId = ++m_forwardId;
    const quint64 requestId = m_requestId;
    const QString host = remoteHost.trimmed();
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, requestId, forwardId, localPort, host, remotePort] {
            worker->startLocalForward(requestId, forwardId, localPort, host, remotePort);
        }, Qt::QueuedConnection);
    if (!queued) {
        emit localForwardError(forwardId,
            QStringLiteral("Could not schedule the SSH local forward."));
        return false;
    }
    m_forwardPending = true;
    return true;
}

void SshSession::stopLocalForward()
{
    if ((!m_forwardActive && !m_forwardPending) || !m_worker)
        return;
    const quint64 forwardId = m_forwardId;
    const quint64 requestId = m_requestId;
    QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, requestId, forwardId] {
            worker->stopLocalForward(requestId, forwardId);
        }, Qt::QueuedConnection);
}

int SshSession::localForwardBufferedBytes() const
{
    return m_worker ? m_worker->localForwardBufferedBytes() : 0;
}

int SshSession::localForwardBufferedBytesPeak() const
{
    return m_worker ? m_worker->localForwardBufferedBytesPeak() : 0;
}

quint64 SshSession::localForwardBackpressureEvents() const
{
    return m_worker ? m_worker->localForwardBackpressureEvents() : 0;
}

quint64 SshSession::localForwardRejectedConnections() const
{
    return m_worker ? m_worker->localForwardRejectedConnections() : 0;
}

int SshSession::localForwardPendingConnections() const
{
    return m_worker ? m_worker->localForwardPendingConnections() : 0;
}

int SshSession::localForwardPendingConnectionsHighWater() const
{
    return m_worker ? m_worker->localForwardPendingConnectionsHighWater() : 0;
}

void SshSession::disconnectSession()
{
    if (m_state == QStringLiteral("Disconnected") || m_state == QStringLiteral("Error")
        || m_state == QStringLiteral("Cancelled"))
        return;
    const quint64 oldRequestId = m_requestId;
    const quint64 closeRequestId = ++m_requestId;
    m_rxSealed = false;
    m_worker->markCancelled(oldRequestId);
    setState(QStringLiteral("Closing"));
    QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, closeRequestId] { worker->disconnectSession(closeRequestId); },
        Qt::QueuedConnection);
}

bool SshSession::isOpening() const
{
    return m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Cancelling");
}

qint64 SshSession::sendBytes(const QByteArray &bytes)
{
    if (!isConnected()) {
        emit errorOccurred(QStringLiteral("SSH is not connected. Open a shell before sending terminal input."));
        return -1;
    }
    if (!m_worker->enqueueWrite(bytes, m_requestId)) {
        emit errorOccurred(QStringLiteral("The SSH transmit queue reached its 1 MiB limit or the session is closing. Wait for queued bytes to drain, then retry; this input was rejected."));
        return -1;
    }
    return bytes.size();
}

QByteArray SshSession::takeReceivedBytes(int maxBytes)
{
    return m_worker ? m_worker->takeReceivedBytes(maxBytes) : QByteArray{};
}

int SshSession::bufferedReceiveBytes() const
{
    return m_worker ? m_worker->bufferedReceiveBytes() : 0;
}

qint64 SshSession::receivedBytesDropped() const
{
    return m_worker ? m_worker->receivedBytesDropped() : 0;
}

qint64 SshSession::txBytesDiscarded() const
{
    return m_worker ? m_worker->txBytesDiscarded() : 0;
}

qsizetype SshSession::pendingWriteBytes() const
{
    return m_worker ? m_worker->pendingWriteBytes() : 0;
}

void SshSession::shutdownAsync()
{
    if (m_shutdownRequested)
        return;
    if (!m_worker || !m_ioThread.isRunning()) {
        emit shutdownFinished();
        return;
    }
    m_shutdownRequested = true;
    SshWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [this, worker] {
        worker->shutdown();
        m_ioThread.quit();
    }, Qt::QueuedConnection);
}

void SshSession::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state);
}

bool SshSession::ensureWorker()
{
    if (m_worker)
        return m_ioThread.isRunning();
    if (m_ioThread.isRunning())
        return false;
    m_worker = new SshWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &SshWorker::initialize);
    connect(m_worker, &SshWorker::stateChanged, this, [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &SshWorker::progressChanged, this, [this](quint64 id, const QString &phase) {
        if (id == m_requestId)
            emit progressChanged(phase);
    });
    connect(m_worker, &SshWorker::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port,
                   const QString &keyType, const QString &fingerprint) {
        if (id == m_requestId && isOpening())
            emit hostKeyVerificationRequested(id, host, port, keyType, fingerprint);
    });
    connect(m_worker, &SshWorker::credentialsRequested, this,
            [this](quint64 id, bool privateKey) {
        if (id == m_requestId && isOpening())
            emit credentialsRequested(id, privateKey);
    });
    connect(m_worker, &SshWorker::errorOccurred, this, [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(message);
    });
    connect(m_worker, &SshWorker::localForwardStarted, this,
            [this](quint64, quint64 forwardId, quint16 port) {
        if (forwardId != m_forwardId) return;
        m_forwardPending = false;
        m_forwardActive = true;
        m_forwardLocalPort = port;
        emit localForwardStarted(forwardId, port);
    });
    connect(m_worker, &SshWorker::localForwardStopped, this,
            [this](quint64, quint64 forwardId) {
        if (forwardId != m_forwardId) return;
        m_forwardPending = false;
        m_forwardActive = false;
        m_forwardLocalPort = 0;
        emit localForwardStopped(forwardId);
    });
    connect(m_worker, &SshWorker::localForwardChannelOpened, this,
            [this](quint64, quint64 forwardId) {
        if (forwardId == m_forwardId) emit localForwardChannelOpened(forwardId);
    });
    connect(m_worker, &SshWorker::localForwardError, this,
            [this](quint64, quint64 forwardId, const QString &message) {
        if (forwardId == m_forwardId) {
            if (!m_forwardActive)
                m_forwardPending = false;
            emit localForwardError(forwardId, message);
        }
    });
    connect(m_worker, &SshWorker::rxSealed, this, [this](quint64 id, bool incomplete) {
        if (id != m_requestId)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    m_shutdownRequested = false;
    m_ioThread.start();
    return true;
}
