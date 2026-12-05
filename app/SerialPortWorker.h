#pragma once

#include "PayloadLogWorker.h"

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QSerialPort>
#include <QString>
#include <atomic>
#include <memory>

class QTimer;

class SerialPortWorker final : public QObject
{
    Q_OBJECT

public:
    explicit SerialPortWorker(PayloadLogWorker *logWorker);
    bool enqueueWrite(const QByteArray &bytes, quint64 requestId);
    QByteArray takeReceivedBytes(int maxBytes);
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;
    qint64 txBytesDiscarded() const;
    qint64 logBytesDropped() const;
    qsizetype pendingWriteBytes() const;

public slots:
    void initialize();
    void openPort(const QString &name, qint32 baud, QSerialPort::DataBits dataBits,
                  QSerialPort::Parity parity, QSerialPort::StopBits stopBits,
                  QSerialPort::FlowControl flow, quint64 requestId,
                  std::shared_ptr<std::atomic_bool> cancelToken);
    void cancelOrClose(quint64 requestId);
    void disconnectPort(quint64 requestId);
    void setLogging(bool enabled);
    void shutdown();

signals:
    void stateChanged(quint64 requestId, const QString &state);
    void errorOccurred(quint64 requestId, const QString &message);
    void rxSealed(quint64 requestId, bool incomplete);

private slots:
    void readAvailable();
    void drainWrites();
    void handlePortError(QSerialPort::SerialPortError error);

private:
    void closeWithState(quint64 requestId, const QString &state);
    void sealReceive(quint64 requestId, bool incomplete = false);
    void beginTxGeneration(quint64 requestId);
    bool enableTxGeneration(quint64 requestId);
    void invalidateTxGeneration(quint64 requestId);
    void logPayload(const char *direction, const QByteArray &bytes);
    QString openErrorMessage(QSerialPort::SerialPortError error, const QString &detail) const;

    PayloadLogWorker *m_logWorker;
    QSerialPort *m_port = nullptr;
    QTimer *m_writeTimer = nullptr;
    mutable QMutex m_bufferMutex;
    QMutex m_logMutex;
    QByteArray m_rxBuffer;
    QByteArray m_txBuffer;
    qint64 m_outstandingWriteBytes = 0;
    qint64 m_writeInProgressBytes = 0;
    qint64 m_rxDroppedBytes = 0;
    qint64 m_txBytesDiscarded = 0;
    quint64 m_txGeneration = 0;
    bool m_txAcceptingWrites = false;
    std::atomic<qint64> m_logBytesDropped{0};
    bool m_logging = false;
    bool m_shuttingDown = false;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_opening = false;
    quint64 m_activeRequestId = 0;
    static constexpr int MaxRxBufferBytes = 1024 * 1024;
    static constexpr int MaxTxQueueBytes = 1024 * 1024;
};
