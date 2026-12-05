#pragma once

#include <QObject>
#include <QThread>
#include <QVector>

class SftpWorker;

struct SftpEntry
{
    QByteArray nameBytes;
    quint32 type = 0;
    quint64 size = 0;
    bool sizeKnown = false;
};

Q_DECLARE_METATYPE(SftpEntry)
Q_DECLARE_METATYPE(QVector<SftpEntry>)

class SftpSession final : public QObject
{
    Q_OBJECT

public:
    enum class HostKeyDecision { TrustOnce = 0, TrustAndSave = 1, Reject = 2 };

    explicit SftpSession(QObject *parent = nullptr);
    ~SftpSession() override;

    bool connectToHost(const QString &host, quint16 port, const QString &username,
                       bool usePrivateKey, const QString &privateKeyPath,
                       const QString &knownHostsPath);
    void answerHostKey(quint64 requestId, HostKeyDecision decision);
    bool provideSecret(quint64 requestId, QByteArray secret);
    quint64 listDirectory(const QByteArray &path);
    bool loadNextPage(quint64 operationId);
    quint64 uploadFile(const QString &localPath, const QByteArray &remotePath);
    quint64 downloadFile(const QByteArray &remotePath, const QString &localPath,
                         bool replaceConfirmed);
    void answerOverwrite(quint64 operationId, bool replace);
    void cancelOperation(quint64 operationId);
    void cancelOpening();
    void disconnectSession();
    void shutdown();
    void shutdownAsync();

    quint64 requestId() const { return m_requestId; }
    QString sessionState() const { return m_state; }
    bool workerThreadRunning() const { return m_ioThread.isRunning(); }
    bool isOpening() const;
    bool isConnected() const { return m_state == QStringLiteral("Connected"); }
    quint64 activeOperationId() const { return m_operationId; }

signals:
    void stateChanged(quint64 requestId, const QString &state);
    void progressChanged(quint64 requestId, const QString &phase);
    void hostKeyVerificationRequested(quint64 requestId, const QString &host, quint16 port,
                                      const QString &keyType, const QString &fingerprint);
    void credentialsRequested(quint64 requestId, bool privateKey);
    void directoryPageReceived(quint64 requestId, quint64 operationId,
                               const QByteArray &path, const QVector<SftpEntry> &entries,
                               bool hasMore, bool truncated);
    void operationFinished(quint64 requestId, quint64 operationId, bool success,
                           const QString &message);
    void overwriteConfirmationRequested(quint64 requestId, quint64 operationId,
                                       const QString &remotePath);
    void transferProgress(quint64 requestId, quint64 operationId, quint64 completed,
                          quint64 total);
    void transferFinished(quint64 requestId, quint64 operationId, bool success,
                          const QString &message, bool remoteTemporaryMayRemain);
    void errorOccurred(quint64 requestId, const QString &message);
    void shutdownFinished();

private:
    void setState(const QString &state);
    bool ensureWorker();

    QThread m_ioThread;
    SftpWorker *m_worker = nullptr;
    QString m_state = QStringLiteral("Disconnected");
    quint64 m_requestId = 0;
    quint64 m_operationId = 0;
    // Operation IDs are never reused across reconnects, so a stale atomic
    // cancellation marker cannot match the first listing of a new request.
    quint64 m_nextOperationId = 0;
    bool m_shutdownRequested = false;
};
