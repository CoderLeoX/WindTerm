#pragma once

#include "ByteSession.h"

#include <QMutex>
#include <QThread>

class RawTcpWorker;

class RawTcpSession final : public ByteSession
{
    Q_OBJECT

public:
    explicit RawTcpSession(QObject *parent = nullptr);
    ~RawTcpSession() override;

    bool connectToHost(const QString &host, quint16 port, int timeoutMs = 10000);
    void disconnectSession() override;
    QString sessionState() const override { return m_state; }
    bool isConnected() const override;
    bool isOpening() const override;
    bool trySendBytes(const QByteArray &bytes);
    bool trySendControlBytes(const QByteArray &bytes);
    qint64 sendBytes(const QByteArray &bytes) override;
    QByteArray takeReceivedBytes(int maxBytes) override;
    int bufferedReceiveBytes() const override;
    bool rxSealed() const override { return m_rxSealed; }
    bool incompleteRx() const override { return m_incompleteRx; }
    void shutdownAsync() override;
    qint64 receivedBytesDropped() const override;
    qint64 txBytesDiscarded() const override;
    qint64 logBytesDropped() const override { return 0; }
    qsizetype pendingWriteBytes() const override;

private:
    bool ensureWorker();
    void setState(const QString &state);

    QThread m_ioThread;
    RawTcpWorker *m_worker = nullptr;
    QString m_state = QStringLiteral("Disconnected");
    quint64 m_requestId = 0;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_shutdownRequested = false;
};
