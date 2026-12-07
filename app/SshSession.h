#pragma once

#include "ByteSession.h"

#include <QThread>

class SshWorker;

class SshSession final : public ByteSession
{
    Q_OBJECT

public:
    enum class HostKeyDecision { TrustOnce = 0, TrustAndSave = 1, Reject = 2 };

    explicit SshSession(QObject *parent = nullptr);
    ~SshSession() override;

    bool connectToHost(const QString &host, quint16 port, const QString &username,
                       bool usePrivateKey, const QString &privateKeyPath,
                       int columns, int rows, int timeoutMs = 15000);
    void cancelOpening();
    void answerHostKey(quint64 requestId, HostKeyDecision decision);
    void provideSecret(quint64 requestId, QByteArray secret);
    bool setWindowSize(int columns, int rows);
    bool startLocalForward(quint16 localPort, const QString &remoteHost, quint16 remotePort);
    void stopLocalForward();
    quint64 localForwardId() const { return m_forwardId; }
    bool hasLocalForward() const { return m_forwardActive || m_forwardPending; }
    bool localForwardActive() const { return m_forwardActive; }
    quint16 localForwardPort() const { return m_forwardLocalPort; }
    int localForwardBufferedBytes() const;
    int localForwardBufferedBytesPeak() const;
    quint64 localForwardBackpressureEvents() const;
    quint64 localForwardRejectedConnections() const;
    int localForwardPendingConnections() const;
    int localForwardPendingConnectionsHighWater() const;
    quint64 requestId() const { return m_requestId; }

    void disconnectSession() override;
    QString sessionState() const override { return m_state; }
    bool isConnected() const override { return m_state == QStringLiteral("Connected"); }
    bool isOpening() const override;
    qint64 sendBytes(const QByteArray &bytes) override;
    QByteArray takeReceivedBytes(int maxBytes) override;
    int bufferedReceiveBytes() const override;
    qint64 receivedBytesDropped() const override;
    qint64 txBytesDiscarded() const override;
    qint64 logBytesDropped() const override { return 0; }
    qsizetype pendingWriteBytes() const override;
    bool rxSealed() const override { return m_rxSealed; }
    bool incompleteRx() const override { return m_incompleteRx; }
    void shutdownAsync() override;

signals:
    void progressChanged(const QString &phase);
    void hostKeyVerificationRequested(quint64 requestId, const QString &host, quint16 port,
                                      const QString &keyType, const QString &fingerprint);
    void credentialsRequested(quint64 requestId, bool privateKey);
    void localForwardStarted(quint64 forwardId, quint16 localPort);
    void localForwardChannelOpened(quint64 forwardId);
    void localForwardStopped(quint64 forwardId);
    void localForwardError(quint64 forwardId, const QString &message);

private:
    void setState(const QString &state);
    bool ensureWorker();

    QThread m_ioThread;
    SshWorker *m_worker = nullptr;
    QString m_state = QStringLiteral("Disconnected");
    quint64 m_requestId = 0;
    int m_columns = 80;
    int m_rows = 24;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_shutdownRequested = false;
    quint64 m_forwardId = 0;
    bool m_forwardActive = false;
    bool m_forwardPending = false;
    quint16 m_forwardLocalPort = 0;
};
