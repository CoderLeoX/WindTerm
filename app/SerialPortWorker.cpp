#include "SerialPortWorker.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QSerialPortInfo>
#include <QThread>
#include <QTimer>

SerialPortWorker::SerialPortWorker(PayloadLogWorker *logWorker)
    : QObject(nullptr), m_logWorker(logWorker)
{}

void SerialPortWorker::initialize()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_port = new QSerialPort(this);
    m_port->setReadBufferSize(64 * 1024);
    connect(m_port, &QSerialPort::readyRead, this, &SerialPortWorker::readAvailable);
    connect(m_port, &QSerialPort::bytesWritten, this, [this](qint64 count) {
        QMutexLocker lock(&m_bufferMutex);
        m_outstandingWriteBytes = qMax<qint64>(0, m_outstandingWriteBytes - count);
        lock.unlock();
        drainWrites();
    });
    connect(m_port, &QSerialPort::errorOccurred, this, &SerialPortWorker::handlePortError);
    m_writeTimer = new QTimer(this);
    m_writeTimer->setInterval(5);
    connect(m_writeTimer, &QTimer::timeout, this, &SerialPortWorker::drainWrites);
    m_writeTimer->start();
}

bool SerialPortWorker::enqueueWrite(const QByteArray &bytes, quint64 requestId)
{
    QMutexLocker lock(&m_bufferMutex);
    const qsizetype outstanding = m_txBuffer.size() + m_outstandingWriteBytes + m_writeInProgressBytes;
    if (!m_txAcceptingWrites || requestId != m_txGeneration
        || bytes.size() > MaxTxQueueBytes - outstanding)
        return false;
    m_txBuffer.append(bytes);
    return true;
}

QByteArray SerialPortWorker::takeReceivedBytes(int maxBytes)
{
    QMutexLocker lock(&m_bufferMutex);
    const int count = qMin(qMax(0, maxBytes), m_rxBuffer.size());
    const QByteArray chunk = m_rxBuffer.left(count);
    m_rxBuffer.remove(0, count);
    return chunk;
}

int SerialPortWorker::bufferedReceiveBytes() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_rxBuffer.size();
}

qint64 SerialPortWorker::receivedBytesDropped() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_rxDroppedBytes;
}

qint64 SerialPortWorker::txBytesDiscarded() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_txBytesDiscarded;
}

qint64 SerialPortWorker::logBytesDropped() const
{
    return m_logBytesDropped.load();
}

qsizetype SerialPortWorker::pendingWriteBytes() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_txBuffer.size() + m_outstandingWriteBytes + m_writeInProgressBytes;
}

void SerialPortWorker::openPort(const QString &name, qint32 baud, QSerialPort::DataBits dataBits,
                                QSerialPort::Parity parity, QSerialPort::StopBits stopBits,
                                QSerialPort::FlowControl flow,
                                quint64 requestId,
                                std::shared_ptr<std::atomic_bool> cancelToken)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_shuttingDown || !m_port || requestId < m_activeRequestId)
        return;
    m_activeRequestId = requestId;
    beginTxGeneration(requestId);
    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_rxSealed || !m_rxBuffer.isEmpty()) {
            emit stateChanged(requestId, QStringLiteral("Error"));
            emit errorOccurred(requestId, QStringLiteral("Drain the previous serial receive generation before reconnecting."));
            return;
        }
        m_rxSealed = false;
        m_incompleteRx = false;
    }
    m_opening = true;
    if (m_port->isOpen())
        m_port->close();
    if (cancelToken->load()) {
        m_opening = false;
        sealReceive(requestId, false);
        emit stateChanged(requestId, QStringLiteral("Cancelled"));
        return;
    }

    m_port->setPortName(name);
    const bool configured = m_port->setBaudRate(baud) && m_port->setDataBits(dataBits)
        && m_port->setParity(parity) && m_port->setStopBits(stopBits)
        && m_port->setFlowControl(flow);
    if (!configured) {
        const auto error = m_port->error();
        const QString detail = m_port->errorString();
        m_port->close();
        m_opening = false;
        const bool cancelled = cancelToken->load();
        sealReceive(requestId, false);
        emit stateChanged(requestId, cancelled ? QStringLiteral("Cancelled") : QStringLiteral("Error"));
        if (!cancelled)
            emit errorOccurred(requestId, openErrorMessage(error, detail));
        return;
    }
    if (cancelToken->load()) {
        m_port->close();
        m_opening = false;
        sealReceive(requestId, false);
        emit stateChanged(requestId, QStringLiteral("Cancelled"));
        return;
    }

    const bool opened = m_port->open(QIODevice::ReadWrite);
    const auto openError = m_port->error();
    const QString detail = m_port->errorString();
    m_opening = false;
    if (cancelToken->load()) {
        if (m_port->isOpen())
            m_port->close();
        sealReceive(requestId, false);
        emit stateChanged(requestId, QStringLiteral("Cancelled"));
        return;
    }
    if (!opened) {
        m_port->close();
        invalidateTxGeneration(requestId);
        sealReceive(requestId, false);
        emit stateChanged(requestId, QStringLiteral("Error"));
        emit errorOccurred(requestId, openErrorMessage(openError, detail));
        return;
    }
    if (!enableTxGeneration(requestId)) {
        m_port->close();
        invalidateTxGeneration(requestId);
        sealReceive(requestId, false);
        emit stateChanged(requestId, QStringLiteral("Cancelled"));
        return;
    }
    emit stateChanged(requestId, QStringLiteral("Connected"));
}

void SerialPortWorker::cancelOrClose(quint64 requestId)
{
    if (requestId != m_activeRequestId)
        return;
    invalidateTxGeneration(requestId);
    readAvailable();
    if (m_port && m_port->isOpen())
        m_port->close();
    sealReceive(requestId, false);
    emit stateChanged(requestId, QStringLiteral("Cancelled"));
}

void SerialPortWorker::disconnectPort(quint64 requestId)
{
    if (requestId < m_activeRequestId)
        return;
    m_activeRequestId = requestId;
    closeWithState(requestId, QStringLiteral("Disconnected"));
}

void SerialPortWorker::setLogging(bool enabled)
{
    QMutexLocker lock(&m_logMutex);
    m_logging = enabled;
}

void SerialPortWorker::shutdown()
{
    m_shuttingDown = true;
    if (m_writeTimer)
        m_writeTimer->stop();
    closeWithState(m_activeRequestId, QStringLiteral("Disconnected"));
}

void SerialPortWorker::readAvailable()
{
    if (!m_port)
        return;
    const QByteArray bytes = m_port->readAll();
    if (bytes.isEmpty())
        return;
    logPayload("RX", bytes);
    {
        QMutexLocker lock(&m_bufferMutex);
        if (m_rxSealed) {
            m_rxDroppedBytes += bytes.size();
            m_incompleteRx = true;
            return;
        }
        const int room = MaxRxBufferBytes - m_rxBuffer.size();
        const int retained = qBound(0, room, bytes.size());
        if (retained > 0)
            m_rxBuffer.append(bytes.constData(), retained);
        m_rxDroppedBytes += bytes.size() - retained;
        if (retained < bytes.size())
            m_incompleteRx = true;
    }
}

void SerialPortWorker::drainWrites()
{
    if (!m_port || !m_port->isOpen())
        return;
    QByteArray candidate;
    const quint64 requestId = m_activeRequestId;
    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_txAcceptingWrites || m_txGeneration != requestId || m_writeInProgressBytes != 0)
            return;
        const qint64 room = MaxTxQueueBytes - m_outstandingWriteBytes - m_writeInProgressBytes;
        if (room <= 0 || m_txBuffer.isEmpty())
            return;
        candidate = m_txBuffer.left(qMin<qint64>(m_txBuffer.size(), room));
        m_txBuffer.remove(0, candidate.size());
        m_writeInProgressBytes = candidate.size();
    }
    const qint64 accepted = m_port->write(candidate);
    if (accepted < 0) {
        bool stillActive;
        {
            QMutexLocker lock(&m_bufferMutex);
            stillActive = m_txAcceptingWrites && m_txGeneration == requestId;
        }
        if (stillActive)
            handlePortError(m_port->error());
        {
            QMutexLocker lock(&m_bufferMutex);
            m_writeInProgressBytes = 0;
            if (m_txAcceptingWrites && m_txGeneration == requestId)
                m_txBuffer.prepend(candidate);
            else
                m_txBytesDiscarded += candidate.size();
        }
        return;
    }
    if (accepted == 0) {
        QMutexLocker lock(&m_bufferMutex);
        m_writeInProgressBytes = 0;
        if (m_txAcceptingWrites && m_txGeneration == requestId)
            m_txBuffer.prepend(candidate);
        else
            m_txBytesDiscarded += candidate.size();
        return;
    }
    logPayload("TX", candidate.left(static_cast<int>(accepted)));
    {
        QMutexLocker lock(&m_bufferMutex);
        // An error/close may be raised synchronously by write(). If it invalidated
        // this generation, its queue was already cleared. Count Qt-accepted bytes
        // and the unaccepted suffix; neither may be replayed into a later session.
        m_writeInProgressBytes = 0;
        if (!m_txAcceptingWrites || m_txGeneration != requestId) {
            m_txBytesDiscarded += accepted;
            m_txBytesDiscarded += candidate.size() - accepted;
            return;
        }
        m_outstandingWriteBytes += accepted;
        if (accepted < candidate.size())
            m_txBuffer.prepend(candidate.mid(static_cast<int>(accepted)));
    }
}

void SerialPortWorker::handlePortError(QSerialPort::SerialPortError error)
{
    if (m_opening || error == QSerialPort::NoError || error == QSerialPort::TimeoutError)
        return;
    const QString detail = m_port ? m_port->errorString() : QStringLiteral("unknown serial error");
    QString message;
    if (error == QSerialPort::WriteError)
        message = QStringLiteral("Serial write failed: %1. Pending TX was discarded; delivery may be partial. Check the device, reconnect, then resend deliberately.").arg(detail);
    else if (error == QSerialPort::ReadError)
        message = QStringLiteral("Serial read failed: %1. Buffered RX remains available. Check the device and reconnect to continue.").arg(detail);
    else if (error == QSerialPort::ResourceError || error == QSerialPort::DeviceNotFoundError)
        message = QStringLiteral("Serial device was removed or became unavailable: %1. Pending TX was discarded. Reconnect after checking the device.").arg(detail);
    else if (error == QSerialPort::PermissionError)
        message = QStringLiteral("Serial permission was denied: %1. Check device permissions or close another application, then retry.").arg(detail);
    else
        message = QStringLiteral("Serial I/O failed: %1. Pending TX was discarded. Check the device and reconnect.").arg(detail);
    closeWithState(m_activeRequestId, QStringLiteral("Error"));
    emit errorOccurred(m_activeRequestId, message);
}

void SerialPortWorker::closeWithState(quint64 requestId, const QString &state)
{
    invalidateTxGeneration(requestId);
    // Consume every byte Qt has already made available before sealing this
    // generation. No readyRead callback may append after closeWithState returns.
    readAvailable();
    if (m_port && m_port->isOpen())
        m_port->close();
    sealReceive(requestId, false);
    emit stateChanged(requestId, state);
}

void SerialPortWorker::sealReceive(quint64 requestId, bool incomplete)
{
    bool changed = false;
    bool finalIncomplete = false;
    {
        QMutexLocker lock(&m_bufferMutex);
        if (requestId != m_activeRequestId)
            return;
        if (!m_rxSealed) {
            m_rxSealed = true;
            changed = true;
        }
        if (incomplete && !m_incompleteRx) {
            m_incompleteRx = true;
            changed = true;
        }
        finalIncomplete = m_incompleteRx;
    }
    if (changed)
        emit rxSealed(requestId, finalIncomplete);
}

void SerialPortWorker::beginTxGeneration(quint64 requestId)
{
    QMutexLocker lock(&m_bufferMutex);
    m_txGeneration = requestId;
    m_txAcceptingWrites = false;
    m_txBytesDiscarded += m_txBuffer.size() + m_outstandingWriteBytes;
    m_txBuffer.clear();
    m_outstandingWriteBytes = 0;
}

bool SerialPortWorker::enableTxGeneration(quint64 requestId)
{
    QMutexLocker lock(&m_bufferMutex);
    if (m_txGeneration != requestId || m_shuttingDown)
        return false;
    m_txAcceptingWrites = true;
    return true;
}

void SerialPortWorker::invalidateTxGeneration(quint64 requestId)
{
    QMutexLocker lock(&m_bufferMutex);
    m_txGeneration = requestId;
    m_txAcceptingWrites = false;
    m_txBytesDiscarded += m_txBuffer.size() + m_outstandingWriteBytes;
    m_txBuffer.clear();
    m_outstandingWriteBytes = 0;
}

void SerialPortWorker::logPayload(const char *direction, const QByteArray &bytes)
{
    QMutexLocker lock(&m_logMutex);
    if (!m_logging || bytes.isEmpty())
        return;
    const QByteArray row = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toUtf8()
        + ',' + direction + ',' + bytes.toHex(' ') + '\n';
    if (!m_logWorker->appendRecord(row))
        m_logBytesDropped.fetch_add(bytes.size());
}

QString SerialPortWorker::openErrorMessage(QSerialPort::SerialPortError error,
                                           const QString &detail) const
{
    if (error == QSerialPort::NoError)
        return QStringLiteral("The serial adapter rejected one or more selected settings. Check supported baud/data/parity/stop/flow values for this device, then retry.");
    if (error == QSerialPort::PermissionError)
        return QStringLiteral("Permission denied while opening the serial port: %1. Grant access to the device or close applications holding it, then retry.").arg(detail);
    if (error == QSerialPort::ResourceError)
        return QStringLiteral("The serial port is busy or unavailable: %1. Close the other owner or reconnect the device, then retry.").arg(detail);
    if (error == QSerialPort::DeviceNotFoundError)
        return QStringLiteral("The selected serial device is missing: %1. Refresh the port list, reconnect it, and retry.").arg(detail);
    if (error == QSerialPort::UnsupportedOperationError || error == QSerialPort::UnknownError)
        return QStringLiteral("The serial device rejected a setting or open operation: %1. Check baud/data/parity/stop/flow values supported by this adapter, then retry.").arg(detail);
    if (error == QSerialPort::OpenError)
        return QStringLiteral("The serial port could not be opened: %1. Check device permissions and whether another application owns it, then retry.").arg(detail);
    return QStringLiteral("Serial open/configuration failed (%1): %2. Check the device, supported parameters, permissions, and port ownership, then retry.")
        .arg(static_cast<int>(error)).arg(detail);
}
