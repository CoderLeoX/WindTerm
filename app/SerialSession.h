#pragma once

#include "PayloadLogWorker.h"

#include <QObject>
#include <QByteArray>
#include <QSerialPort>
#include <QString>
#include <QThread>
#include <atomic>
#include <memory>

class SerialPortWorker;

class SerialSession final : public QObject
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
    bool isConnected() const;
    bool isOpening() const;
    qint64 sendBytes(const QByteArray &bytes);
    bool startPayloadLog(const QString &path);
    void stopPayloadLog();
    bool isLogging() const;
    QByteArray takeReceivedBytes(int maxBytes);
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;
    qint64 txBytesDiscarded() const;
    qint64 logBytesDropped() const;
    qsizetype pendingWriteBytes() const;

signals:
    void stateChanged(const QString &state);
    void errorOccurred(const QString &message);
    void countersChanged();

private:
    void setState(const QString &state);
    void logPayload(const char *direction, const QByteArray &bytes);

    QThread m_ioThread;
    SerialPortWorker *m_worker = nullptr;
    PayloadLogWorker m_logWorker;
    std::shared_ptr<std::atomic_bool> m_openCancel;
    quint64 m_requestId = 0;
    QString m_state = QStringLiteral("Disconnected");
    qint64 m_logBytesDropped = 0;
    qint64 m_txBytesDiscarded = 0;
    bool m_loggingRequested = false;
};
