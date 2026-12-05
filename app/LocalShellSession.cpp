#include "LocalShellSession.h"
#include "LocalShellWorker.h"

#include <QMetaObject>

LocalShellSession::LocalShellSession(QObject *parent) : ByteSession(parent)
{
    m_worker = new LocalShellWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &LocalShellWorker::initialize);
    connect(m_worker, &LocalShellWorker::stateChanged, this,
            [this](quint64 generation, const QString &state) {
        if (generation != m_activeGeneration)
            return;
        if (m_state == QStringLiteral("Closing")
            && state != QStringLiteral("Closing")
            && state != QStringLiteral("Disconnected")
            && state != QStringLiteral("Error")
            && state != QStringLiteral("Cancelled"))
            return;
        m_state = state;
        emit stateChanged(state);
    });
    connect(m_worker, &LocalShellWorker::errorOccurred, this,
            [this](quint64 generation, const QString &message) {
        if (generation == m_activeGeneration)
            emit errorOccurred(message);
    });
    connect(m_worker, &LocalShellWorker::rxSealed, this,
            [this](quint64 generation, bool incomplete) {
        if (generation != m_activeGeneration)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    connect(m_worker, &LocalShellWorker::shutdownComplete, &m_ioThread, &QThread::quit);
    connect(&m_ioThread, &QThread::finished, this, [this] {
        m_worker = nullptr;
        m_shutdownRequested = false;
        emit shutdownFinished();
    });
    m_ioThread.start();
}

LocalShellSession::~LocalShellSession()
{
    shutdown();
}

bool LocalShellSession::start(const QString &shell, const QString &workingDirectory,
                              int columns, int rows)
{
    if (m_shutdownRequested || !ensureWorker()
        || !m_rxSealed || isOpening() || isConnected()
        || m_state == QStringLiteral("Closing") || bufferedReceiveBytes() > 0)
        return false;
    const quint64 generation = ++m_generation;
    m_activeGeneration = generation;
    m_rxSealed = false;
    m_incompleteRx = false;
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);
    m_state = QStringLiteral("Opening");
    emit stateChanged(m_state);
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, generation, shell, workingDirectory,
         columns = m_columns, rows = m_rows] {
            worker->startSession(generation, shell, workingDirectory, columns, rows);
        }, Qt::QueuedConnection);
    if (!queued) {
        m_rxSealed = true;
        m_incompleteRx = true;
        emit rxSealedChanged(true);
        m_state = QStringLiteral("Error");
        emit stateChanged(m_state);
        emit errorOccurred(QStringLiteral("Could not queue local shell startup."));
        return false;
    }
    return true;
}

bool LocalShellSession::resize(int columns, int rows)
{
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);
    if (!m_worker || (!isOpening() && !isConnected()))
        return true;
    return QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, generation = m_activeGeneration,
         columns = m_columns, rows = m_rows] {
            worker->resize(generation, columns, rows);
        }, Qt::QueuedConnection);
}

void LocalShellSession::disconnectSession()
{
    if (!m_worker || (m_state != QStringLiteral("Opening")
        && m_state != QStringLiteral("Connected") && m_state != QStringLiteral("Closing")))
        return;
    m_worker->markCancelled(m_activeGeneration);
    if (m_state != QStringLiteral("Closing")) {
        m_state = QStringLiteral("Closing");
        emit stateChanged(m_state);
    }
    QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, generation = m_activeGeneration] {
            worker->disconnectSession(generation);
        }, Qt::QueuedConnection);
}

bool LocalShellSession::isConnected() const { return m_state == QStringLiteral("Connected"); }
bool LocalShellSession::isOpening() const { return m_state == QStringLiteral("Opening"); }

qint64 LocalShellSession::sendBytes(const QByteArray &bytes)
{
    if (!m_worker || bytes.isEmpty())
        return bytes.isEmpty() ? 0 : -1;
    if (!m_worker->enqueueWrite(m_activeGeneration, bytes)) {
        emit errorOccurred(QStringLiteral("Local shell input was rejected: the session is closing or the 1 MiB TX queue is full."));
        return -1;
    }
    return bytes.size();
}

QByteArray LocalShellSession::takeReceivedBytes(int maxBytes)
{
    return m_worker ? m_worker->takeReceivedBytes(maxBytes) : QByteArray{};
}

int LocalShellSession::bufferedReceiveBytes() const
{
    return m_worker ? m_worker->bufferedReceiveBytes() : 0;
}

qint64 LocalShellSession::receivedBytesDropped() const
{
    return m_worker ? m_worker->receivedBytesDropped() : 0;
}

qint64 LocalShellSession::txBytesDiscarded() const
{
    return m_worker ? m_worker->txBytesDiscarded() : 0;
}

qint64 LocalShellSession::txBytesWritten() const
{
    return m_worker ? m_worker->txBytesWritten() : 0;
}

qint64 LocalShellSession::txBytesAccepted() const
{
    return m_worker ? m_worker->txBytesAccepted() : 0;
}

QString LocalShellSession::windowsDiagnostics() const
{
    return m_worker ? m_worker->windowsDiagnostics() : QStringLiteral("worker unavailable");
}

qsizetype LocalShellSession::pendingWriteBytes() const
{
    return m_worker ? m_worker->pendingWriteBytes() : 0;
}

void LocalShellSession::shutdown()
{
    if (!m_worker || !m_ioThread.isRunning())
        return;
    m_worker->markCancelled(m_activeGeneration);
    QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
    m_ioThread.quit();
    m_ioThread.wait();
    m_worker = nullptr;
}

void LocalShellSession::shutdownAsync()
{
    if (m_shutdownRequested)
        return;
    if (!m_worker || !m_ioThread.isRunning()) {
        emit shutdownFinished();
        return;
    }
    m_shutdownRequested = true;
    m_worker->markCancelled(m_activeGeneration);
    LocalShellWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker] {
        worker->shutdown();
    }, Qt::QueuedConnection);
}

bool LocalShellSession::ensureWorker()
{
    if (m_worker)
        return m_ioThread.isRunning();
    if (m_ioThread.isRunning())
        return false;
    m_worker = new LocalShellWorker;
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &LocalShellWorker::initialize);
    connect(m_worker, &LocalShellWorker::stateChanged, this,
            [this](quint64 generation, const QString &state) {
        if (generation != m_activeGeneration)
            return;
        if (m_state == QStringLiteral("Closing")
            && state != QStringLiteral("Closing")
            && state != QStringLiteral("Disconnected")
            && state != QStringLiteral("Error")
            && state != QStringLiteral("Cancelled"))
            return;
        m_state = state;
        emit stateChanged(state);
    });
    connect(m_worker, &LocalShellWorker::errorOccurred, this,
            [this](quint64 generation, const QString &message) {
        if (generation == m_activeGeneration)
            emit errorOccurred(message);
    });
    connect(m_worker, &LocalShellWorker::rxSealed, this,
            [this](quint64 generation, bool incomplete) {
        if (generation != m_activeGeneration)
            return;
        m_rxSealed = true;
        m_incompleteRx = m_incompleteRx || incomplete;
        emit rxSealedChanged(m_incompleteRx);
    });
    connect(m_worker, &LocalShellWorker::shutdownComplete, &m_ioThread, &QThread::quit);
    m_shutdownRequested = false;
    m_ioThread.start();
    return true;
}
