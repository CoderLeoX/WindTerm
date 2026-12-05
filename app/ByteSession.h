#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

// Thread-safe byte-stream contract shared by transports. Implementations keep
// parsing and terminal state out of the transport layer.
class ByteSession : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;
    ~ByteSession() override = default;

    virtual void disconnectSession() = 0;
    virtual QString sessionState() const = 0;
    virtual bool isConnected() const = 0;
    virtual bool isOpening() const = 0;
    virtual qint64 sendBytes(const QByteArray &bytes) = 0;
    virtual QByteArray takeReceivedBytes(int maxBytes) = 0;
    virtual int bufferedReceiveBytes() const = 0;
    virtual bool rxSealed() const { return true; }
    virtual bool incompleteRx() const { return false; }
    virtual void shutdownAsync() { emit shutdownFinished(); }
    virtual qint64 receivedBytesDropped() const = 0;
    virtual qint64 txBytesDiscarded() const = 0;
    virtual qint64 logBytesDropped() const = 0;
    virtual qsizetype pendingWriteBytes() const = 0;
    virtual bool isLogging() const { return false; }

signals:
    void stateChanged(const QString &state);
    void errorOccurred(const QString &message);
    void countersChanged();
    void rxSealedChanged(bool incomplete);
    void shutdownFinished();
};
