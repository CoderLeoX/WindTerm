#pragma once

#include "ByteSession.h"
#include "PayloadLogWorker.h"

#include <QObject>
#include <QByteArray>
#include <QSerialPort>
#include <QString>
#include <QThread>
#include <atomic>
#include <memory>

class SerialPortWorker;

class SerialSession final : public ByteSession
{
    Q_OBJECT

public:
    explicit SerialSession(QObject *parent = nullptr);
    ~SerialSession() override;

    bool connectPort(const QString &portName, qint32 baudRate, QSerialPort::DataBits dataBits,
                     QSerialPort::Parity parity, QSerialPort::StopBits stopBits,
                     QSerialPort::FlowControl flowControl);
    void cancelOpen();
    void disconnectPort();
    void disconnectSession() override { disconnectPort(); }
    QString sessionState() const override { return m_state; }
    bool isConnected() const override;
    bool isOpening() const override;
    qint64 sendBytes(const QByteArray &bytes) override;
    bool startPayloadLog(const QString &path);
    void stopPayloadLog();
    bool isLogging() const override;
    QByteArray takeReceivedBytes(int maxBytes) override;
    int bufferedReceiveBytes() const override;
    qint64 receivedBytesDropped() const override;
    qint64 txBytesDiscarded() const override;
    qint64 logBytesDropped() const override;
    qsizetype pendingWriteBytes() const override;
    bool rxSealed() const override { return m_rxSealed; }
    bool incompleteRx() const override { return m_incompleteRx; }
    bool ioWorkerAffinityValid() const;
    void shutdownAsync() override;

private:
    void setState(const QString &state);
    void logPayload(const char *direction, const QByteArray &bytes);
    bool ensureWorker();

    QThread m_ioThread;
    SerialPortWorker *m_worker = nullptr;
    PayloadLogWorker m_logWorker;
    std::shared_ptr<std::atomic_bool> m_openCancel;
    quint64 m_requestId = 0;
    QString m_state = QStringLiteral("Disconnected");
    qint64 m_logBytesDropped = 0;
    qint64 m_txBytesDiscarded = 0;
    bool m_loggingRequested = false;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_shutdownRequested = false;
    bool m_ioStopped = false;
    bool m_logStopped = false;
};
