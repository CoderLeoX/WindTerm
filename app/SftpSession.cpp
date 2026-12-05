#include "SftpSession.h"
#include "SftpWorker.h"

#include <QMetaObject>
#include <limits>

SftpSession::SftpSession(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<SftpEntry>();
    qRegisterMetaType<QVector<SftpEntry>>();
    m_worker = new SftpWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &SftpWorker::initialize);
    connect(m_worker, &SftpWorker::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &SftpWorker::progressChanged, this,
            [this](quint64 id, const QString &phase) {
        if (id == m_requestId)
            emit progressChanged(id, phase);
    });
    connect(m_worker, &SftpWorker::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port,
                   const QString &keyType, const QString &fingerprint) {
        if (id == m_requestId && m_state == QStringLiteral("Opening"))
            emit hostKeyVerificationRequested(id, host, port, keyType, fingerprint);
    });
    connect(m_worker, &SftpWorker::credentialsRequested, this,
            [this](quint64 id, bool privateKey) {
        if (id == m_requestId && m_state == QStringLiteral("Opening"))
            emit credentialsRequested(id, privateKey);
    });
    connect(m_worker, &SftpWorker::directoryPageReceived, this,
            [this](quint64 id, quint64 op, const QByteArray &path,
                   const QVector<SftpEntry> &entries, bool more, bool truncated) {
        if (id == m_requestId && op == m_operationId)
            emit directoryPageReceived(id, op, path, entries, more, truncated);
    });
    connect(m_worker, &SftpWorker::operationFinished, this,
            [this](quint64 id, quint64 op, bool success, const QString &message) {
        if (id == m_requestId && op == m_operationId) {
            emit operationFinished(id, op, success, message);
            m_operationId = 0;
        }
    });
    connect(m_worker, &SftpWorker::overwriteConfirmationRequested, this,
            [this](quint64 id, quint64 op, const QString &path) {
        if (id == m_requestId && op == m_operationId)
            emit overwriteConfirmationRequested(id, op, path);
    });
    connect(m_worker, &SftpWorker::transferProgress, this,
            [this](quint64 id, quint64 op, quint64 completed, quint64 total) {
        if (id == m_requestId && op == m_operationId)
            emit transferProgress(id, op, completed, total);
    });
    connect(m_worker, &SftpWorker::transferFinished, this,
            [this](quint64 id, quint64 op, bool success, const QString &message, bool mayRemain) {
        if (id == m_requestId && op == m_operationId) {
            emit transferFinished(id, op, success, message, mayRemain);
            m_operationId = 0;
        }
    });
    connect(m_worker, &SftpWorker::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(id, message);
    });
    connect(&m_ioThread, &QThread::finished, this, [this] {
        m_worker = nullptr;
        m_shutdownRequested = false;
        emit shutdownFinished();
    });
    m_ioThread.start();
}

SftpSession::~SftpSession()
{
    if (m_worker && m_ioThread.isRunning()) {
        shutdown();
        m_ioThread.quit();
        m_ioThread.wait();
        m_worker = nullptr;
    }
}

bool SftpSession::connectToHost(const QString &host, quint16 port, const QString &username,
                                bool usePrivateKey, const QString &privateKeyPath,
                                const QString &knownHostsPath)
{
    if (m_shutdownRequested || !ensureWorker()
        || isOpening() || isConnected() || m_state == QStringLiteral("Closing"))
        return false;
    const QString normalizedHost = host.trimmed();
    const QString normalizedUser = username.trimmed();
    const QString normalizedKey = privateKeyPath.trimmed();
    if (normalizedHost.isEmpty() || !port || normalizedUser.isEmpty()) {
        emit errorOccurred(m_requestId, QStringLiteral("Enter a host, port, and username for the SFTP connection."));
        return false;
    }
    if (usePrivateKey && normalizedKey.isEmpty()) {
        emit errorOccurred(m_requestId, QStringLiteral("Choose the private key used for this SFTP connection."));
        return false;
    }
    if (knownHostsPath.isEmpty()) {
        emit errorOccurred(m_requestId, QStringLiteral("The app-specific SSH known-hosts path is unavailable."));
        return false;
    }

    const quint64 id = ++m_requestId;
    m_operationId = 0;
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, id, normalizedHost, port, normalizedUser, usePrivateKey,
         normalizedKey, knownHostsPath] {
            worker->connectToHost(id, normalizedHost, port, normalizedUser,
                                  usePrivateKey, normalizedKey, knownHostsPath);
        }, Qt::QueuedConnection);
    if (!queued) {
        setState(QStringLiteral("Error"));
        emit errorOccurred(id, QStringLiteral("Could not schedule the SFTP worker. Check application resources and retry."));
        return false;
    }
    setState(QStringLiteral("Opening"));
    return true;
}

void SftpSession::answerHostKey(quint64 requestId, HostKeyDecision decision)
{
    if (requestId != m_requestId || m_state != QStringLiteral("Opening"))
        return;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId, decision] {
        worker->answerHostKey(requestId, static_cast<int>(decision));
    }, Qt::QueuedConnection);
}

bool SftpSession::provideSecret(quint64 requestId, QByteArray secret)
{
    if (!m_worker || requestId != m_requestId || m_state != QStringLiteral("Opening")) {
        secret.fill('\0');
        return false;
    }
    return QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, requestId, secret = std::move(secret)]() mutable {
            worker->provideSecret(requestId, std::move(secret));
        }, Qt::QueuedConnection);
}

quint64 SftpSession::listDirectory(const QByteArray &path)
{
    if (!isConnected() || !m_worker || m_operationId)
        return 0;
    if (m_nextOperationId == std::numeric_limits<quint64>::max()) {
        emit errorOccurred(m_requestId, QStringLiteral("The SFTP operation ID space is exhausted; reconnect the application."));
        return 0;
    }
    const quint64 operationId = ++m_nextOperationId;
    m_operationId = operationId;
    const quint64 requestId = m_requestId;
    if (!QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId, operationId, path] {
            worker->listDirectory(requestId, operationId, path);
        }, Qt::QueuedConnection)) {
        m_operationId = 0;
        return 0;
    }
    return operationId;
}

bool SftpSession::loadNextPage(quint64 operationId)
{
    if (!isConnected() || !m_worker || operationId != m_operationId)
        return false;
    const quint64 requestId = m_requestId;
    return QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId, operationId] {
        worker->loadNextPage(requestId, operationId);
    }, Qt::QueuedConnection);
}

quint64 SftpSession::uploadFile(const QString &localPath, const QByteArray &remotePath)
{
    if (!isConnected() || !m_worker || m_operationId)
        return 0;
    if (m_nextOperationId == std::numeric_limits<quint64>::max())
        return 0;
    const quint64 operationId = ++m_nextOperationId;
    m_operationId = operationId;
    const quint64 requestId = m_requestId;
    if (!QMetaObject::invokeMethod(m_worker,
            [worker = m_worker, requestId, operationId, localPath, remotePath] {
                worker->uploadFile(requestId, operationId, localPath, remotePath);
            }, Qt::QueuedConnection)) {
        m_operationId = 0;
        return 0;
    }
    return operationId;
}

quint64 SftpSession::downloadFile(const QByteArray &remotePath, const QString &localPath,
                                 bool replaceConfirmed)
{
    if (!isConnected() || !m_worker || m_operationId)
        return 0;
    if (m_nextOperationId == std::numeric_limits<quint64>::max())
        return 0;
    const quint64 operationId = ++m_nextOperationId;
    m_operationId = operationId;
    const quint64 requestId = m_requestId;
    if (!QMetaObject::invokeMethod(m_worker,
            [worker = m_worker, requestId, operationId, remotePath, localPath, replaceConfirmed] {
                worker->downloadFile(requestId, operationId, remotePath, localPath, replaceConfirmed);
            }, Qt::QueuedConnection)) {
        m_operationId = 0;
        return 0;
    }
    return operationId;
}

void SftpSession::answerOverwrite(quint64 operationId, bool replace)
{
    if (!m_worker || !operationId || operationId != m_operationId)
        return;
    const quint64 requestId = m_requestId;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId, operationId, replace] {
        worker->answerOverwrite(requestId, operationId, replace);
    }, Qt::QueuedConnection);
}

void SftpSession::cancelOperation(quint64 operationId)
{
    if (m_worker && operationId == m_operationId)
        m_worker->markCancelled(m_requestId, operationId);
}

void SftpSession::cancelOpening()
{
    if (!isOpening() || !m_worker)
        return;
    m_worker->markCancelled(m_requestId, 0);
    setState(QStringLiteral("Cancelling"));
}

void SftpSession::disconnectSession()
{
    if (!m_worker || m_state == QStringLiteral("Disconnected")
        || m_state == QStringLiteral("Error") || m_state == QStringLiteral("Cancelled")
        || m_state == QStringLiteral("Closing"))
        return;
    const quint64 oldRequest = m_requestId;
    m_worker->markCancelled(oldRequest, 0);
    if (m_operationId)
        m_worker->markCancelled(oldRequest, m_operationId);
    const quint64 id = ++m_requestId;
    m_operationId = 0;
    setState(QStringLiteral("Closing"));
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, id] {
        worker->disconnectSession(id);
    }, Qt::QueuedConnection);
}

void SftpSession::shutdown()
{
    if (!m_worker || !m_ioThread.isRunning())
        return;
    // A prior disconnect already cancelled the old generation and queued its
    // worker slot. Do not overwrite that token with the newer facade request ID.
    if (m_state != QStringLiteral("Closing")
        && m_state != QStringLiteral("Disconnected")
        && m_state != QStringLiteral("Error")
        && m_state != QStringLiteral("Cancelled")) {
        m_worker->markCancelled(m_requestId, m_operationId);
    }
    // SFTP requests have a 10 s absolute bound. A still-open directory may take
    // one additional bounded close request before nonblocking handle teardown.
    QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
}

void SftpSession::shutdownAsync()
{
    if (m_shutdownRequested)
        return;
    if (!m_worker || !m_ioThread.isRunning()) {
        emit shutdownFinished();
        return;
    }
    m_shutdownRequested = true;
    if (m_state != QStringLiteral("Closing")
        && m_state != QStringLiteral("Disconnected")
        && m_state != QStringLiteral("Error")
        && m_state != QStringLiteral("Cancelled")) {
        m_worker->markCancelled(m_requestId, m_operationId);
    }
    SftpWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [this, worker] {
        worker->shutdown();
        m_ioThread.quit();
    }, Qt::QueuedConnection);
}

bool SftpSession::isOpening() const
{
    return m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Cancelling");
}

void SftpSession::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(m_requestId, state);
}

bool SftpSession::ensureWorker()
{
    if (m_worker)
        return m_ioThread.isRunning();
    if (m_ioThread.isRunning())
        return false;
    m_worker = new SftpWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &SftpWorker::initialize);
    connect(m_worker, &SftpWorker::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_requestId)
            setState(state);
    });
    connect(m_worker, &SftpWorker::progressChanged, this,
            [this](quint64 id, const QString &phase) {
        if (id == m_requestId)
            emit progressChanged(id, phase);
    });
    connect(m_worker, &SftpWorker::hostKeyVerificationRequested, this,
            [this](quint64 id, const QString &host, quint16 port,
                   const QString &type, const QString &fingerprint) {
        if (id == m_requestId && m_state == QStringLiteral("Opening"))
            emit hostKeyVerificationRequested(id, host, port, type, fingerprint);
    });
    connect(m_worker, &SftpWorker::credentialsRequested, this,
            [this](quint64 id, bool privateKey) {
        if (id == m_requestId && m_state == QStringLiteral("Opening"))
            emit credentialsRequested(id, privateKey);
    });
    connect(m_worker, &SftpWorker::directoryPageReceived, this,
            [this](quint64 id, quint64 op, const QByteArray &path,
                   const QVector<SftpEntry> &entries, bool more, bool truncated) {
        if (id == m_requestId && op == m_operationId)
            emit directoryPageReceived(id, op, path, entries, more, truncated);
    });
    connect(m_worker, &SftpWorker::operationFinished, this,
            [this](quint64 id, quint64 op, bool success, const QString &message) {
        if (id == m_requestId && op == m_operationId) {
            emit operationFinished(id, op, success, message);
            m_operationId = 0;
        }
    });
    connect(m_worker, &SftpWorker::overwriteConfirmationRequested, this,
            [this](quint64 id, quint64 op, const QString &path) {
        if (id == m_requestId && op == m_operationId)
            emit overwriteConfirmationRequested(id, op, path);
    });
    connect(m_worker, &SftpWorker::transferProgress, this,
            [this](quint64 id, quint64 op, quint64 completed, quint64 total) {
        if (id == m_requestId && op == m_operationId)
            emit transferProgress(id, op, completed, total);
    });
    connect(m_worker, &SftpWorker::transferFinished, this,
            [this](quint64 id, quint64 op, bool success, const QString &message, bool mayRemain) {
        if (id == m_requestId && op == m_operationId) {
            emit transferFinished(id, op, success, message, mayRemain);
            m_operationId = 0;
        }
    });
    connect(m_worker, &SftpWorker::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (id == m_requestId)
            emit errorOccurred(id, message);
    });
    m_shutdownRequested = false;
    m_ioThread.start();
    return true;
}
