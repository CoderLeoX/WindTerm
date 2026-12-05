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
};
