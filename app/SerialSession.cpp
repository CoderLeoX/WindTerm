#include "SerialSession.h"
#include "SerialPortWorker.h"

#include <QDateTime>
#include <QMetaObject>
#include <QMutexLocker>

SerialSession::SerialSession(QObject *parent)
    : ByteSession(parent)
{
    m_worker = new SerialPortWorker(&m_logWorker);
    m_worker->moveToThread(&m_ioThread);
    connect(&m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_ioThread, &QThread::started, m_worker, &SerialPortWorker::initialize);
    connect(m_worker, &SerialPortWorker::stateChanged, this, [this](quint64 requestId, const QString &state) {
        if (requestId != m_requestId)
            return;
        if (state == QStringLiteral("Connected") && m_openCancel && m_openCancel->load()) {
            setState(QStringLiteral("Cancelling"));
            QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId] {
                worker->cancelOrClose(requestId);
            }, Qt::QueuedConnection);
            return;
        }
        if (state == QStringLiteral("Cancelled") || state == QStringLiteral("Connected")
            || state == QStringLiteral("Disconnected") || state == QStringLiteral("Error"))
            m_openCancel.reset();
        setState(state);
    });
    connect(m_worker, &SerialPortWorker::errorOccurred, this,
            [this](quint64 requestId, const QString &message) {
        if (requestId == m_requestId)
            emit errorOccurred(message);
    });
    connect(&m_logWorker, &PayloadLogWorker::logStateChanged, this,
            [this](bool open, const QString &) {
        if (!open)
            m_loggingRequested = false;
        emit countersChanged();
    });
    connect(&m_logWorker, &PayloadLogWorker::writeFailed, this, [this](const QString &message) {
        m_loggingRequested = false;
        m_worker->setLogging(false);
        emit errorOccurred(message + QStringLiteral(" Logging is disabled; choose a writable path and explicitly enable it again."));
        emit countersChanged();
    });
    m_ioThread.start();
}

SerialSession::~SerialSession()
{
    if (m_openCancel)
        m_openCancel->store(true);
    stopPayloadLog();
    if (m_worker && m_ioThread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
        m_ioThread.quit();
        m_ioThread.wait();
        m_worker = nullptr;
    }
}

bool SerialSession::connectPort(const QString &portName, qint32 baudRate,
                                QSerialPort::DataBits dataBits, QSerialPort::Parity parity,
                                QSerialPort::StopBits stopBits,
                                QSerialPort::FlowControl flowControl)
{
    if (m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Cancelling")
        || m_state == QStringLiteral("Connected") || m_state == QStringLiteral("Closing"))
        return false;
    m_openCancel = std::make_shared<std::atomic_bool>(false);
    const auto token = m_openCancel;
    const quint64 requestId = ++m_requestId;
    setState(QStringLiteral("Opening"));
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, portName, baudRate, dataBits, parity, stopBits, flowControl, requestId, token] {
            worker->openPort(portName, baudRate, dataBits, parity, stopBits, flowControl, requestId, token);
        }, Qt::QueuedConnection);
    if (!queued) {
        m_openCancel.reset();
        setState(QStringLiteral("Error"));
        emit errorOccurred(QStringLiteral("Could not schedule serial open. Check application resources and retry."));
        return false;
    }
    return true;
}

void SerialSession::cancelOpen()
{
    if (!m_openCancel || (m_state != QStringLiteral("Opening") && m_state != QStringLiteral("Cancelling")))
        return;
    m_openCancel->store(true);
    setState(QStringLiteral("Cancelling"));
}

void SerialSession::disconnectPort()
{
    if (m_openCancel)
        m_openCancel->store(true);
    if (m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Cancelling")) {
        setState(QStringLiteral("Cancelling"));
        return;
    }
    if (m_state != QStringLiteral("Connected")) {
        setState(QStringLiteral("Disconnected"));
        return;
    }
    setState(QStringLiteral("Closing"));
    const quint64 requestId = ++m_requestId;
    m_openCancel.reset();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestId] {
        worker->disconnectPort(requestId);
    }, Qt::QueuedConnection);
}

bool SerialSession::isConnected() const { return m_state == QStringLiteral("Connected"); }
bool SerialSession::isOpening() const { return m_state == QStringLiteral("Opening") || m_state == QStringLiteral("Cancelling"); }

qint64 SerialSession::sendBytes(const QByteArray &bytes)
{
    if (!isConnected()) {
        emit errorOccurred(QStringLiteral("Not connected. Select an available port and connect before sending."));
        return -1;
    }
    if (!m_worker->enqueueWrite(bytes, m_requestId)) {
        emit errorOccurred(QStringLiteral("The transmit queue is full or the connection is closing (1 MiB cap). Wait for the session state to settle, reconnect if needed, then retry; this payload was rejected."));
        return -1;
    }
    return bytes.size();
}

bool SerialSession::startPayloadLog(const QString &path)
{
    if (m_loggingRequested)
        return false;
    if (!m_logWorker.openLog(path)) {
        emit errorOccurred(QStringLiteral("Could not queue payload log open; wait for pending log controls to drain and retry."));
        return false;
    }
    m_loggingRequested = true;
    m_worker->setLogging(true);
    emit countersChanged();
    return true;
}

void SerialSession::stopPayloadLog()
{
    if (!m_loggingRequested)
        return;
    m_worker->setLogging(false);
    m_logWorker.closeLog();
    emit countersChanged();
}

bool SerialSession::isLogging() const { return m_loggingRequested; }
QByteArray SerialSession::takeReceivedBytes(int maxBytes) { return m_worker->takeReceivedBytes(maxBytes); }
int SerialSession::bufferedReceiveBytes() const { return m_worker->bufferedReceiveBytes(); }
qint64 SerialSession::receivedBytesDropped() const { return m_worker->receivedBytesDropped(); }
qint64 SerialSession::txBytesDiscarded() const { return m_worker->txBytesDiscarded(); }
qint64 SerialSession::logBytesDropped() const { return m_worker->logBytesDropped(); }
qsizetype SerialSession::pendingWriteBytes() const { return m_worker->pendingWriteBytes(); }

void SerialSession::logPayload(const char *, const QByteArray &) {}

void SerialSession::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(m_state);
}
