#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <QString>
#include <atomic>
#include <vector>

#include "GenerationSealNotifier.h"
#include "SshLocalForwardSocket.h"

#include <libssh/libssh.h>

class QTimer;

class SshWorker final : public QObject
{
    Q_OBJECT

public:
    bool enqueueWrite(const QByteArray &bytes, quint64 requestId);
    QByteArray takeReceivedBytes(int maxBytes);
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;
    qint64 txBytesDiscarded() const;
    qsizetype pendingWriteBytes() const;
    int localForwardBufferedBytes() const { return m_forwardBufferedBytes.load(std::memory_order_acquire); }
    int localForwardBufferedBytesPeak() const { return m_forwardBufferedBytesPeak.load(std::memory_order_acquire); }
    quint64 localForwardBackpressureEvents() const { return m_forwardBackpressureEvents.load(std::memory_order_acquire); }
    quint64 localForwardRejectedConnections() const { return m_forwardRejectedConnections.load(std::memory_order_acquire); }
    int localForwardPendingConnections() const { return m_forwardPendingConnections.load(std::memory_order_acquire); }
    int localForwardPendingConnectionsHighWater() const { return m_forwardPendingHighWater.load(std::memory_order_acquire); }
    void markCancelled(quint64 requestId);

public slots:
    void initialize();
    void connectToHost(quint64 requestId, const QString &host, quint16 port,
                       const QString &username, bool usePrivateKey,
                       const QString &privateKeyPath, const QString &knownHostsPath,
                       int columns, int rows, int timeoutMs);
    void answerHostKey(quint64 requestId, int decision);
    void provideSecret(quint64 requestId, QByteArray secret);
    void resizePty(quint64 requestId, int columns, int rows);
    void disconnectSession(quint64 requestId);
    void startLocalForward(quint64 requestId, quint64 forwardId, quint16 localPort,
                           const QString &remoteHost, quint16 remotePort);
    void stopLocalForward(quint64 requestId, quint64 forwardId);
    void shutdown();

signals:
    void stateChanged(quint64 requestId, const QString &state);
    void progressChanged(quint64 requestId, const QString &phase);
    void hostKeyVerificationRequested(quint64 requestId, const QString &host, quint16 port,
                                      const QString &keyType, const QString &fingerprint);
    void credentialsRequested(quint64 requestId, bool privateKey);
    void errorOccurred(quint64 requestId, const QString &message);
    void rxSealed(quint64 requestId, bool incomplete);
    void localForwardStarted(quint64 requestId, quint64 forwardId, quint16 localPort);
    void localForwardChannelOpened(quint64 requestId, quint64 forwardId);
    void localForwardStopped(quint64 requestId, quint64 forwardId);
    void localForwardError(quint64 requestId, quint64 forwardId, const QString &message);

private slots:
    void processPending();

private:
    enum class Phase {
        Idle,
        Connecting,
        WaitingForHostKey,
        WaitingForCredentials,
        AuthenticatingPassword,
        AuthenticatingKey,
        OpeningChannel,
        RequestingPty,
        RequestingShell,
        Connected,
        DrainingRemoteClose
    };

    void setState(const QString &state);
    void setProgress(const QString &phase);
    bool prepareKnownHosts(const QString &path, QString *error) const;
    bool setOption(enum ssh_options_e option, const void *value);
    void verifyHostKey();
    void beginAuthentication();
    void processAuthentication();
    void processChannelSetup();
    void processConnected();
    void processLocalForward();
    void closeLocalForward(bool reportStopped);
    void drainReceiveQueue();
    void beginRemoteCloseDrain();
    void noteRemoteDrainError();
    void drainTransmitQueue();
    void finishRemoteClose();
    void fail(const QString &message);
    void cancelCurrent();
    void closeHandles(bool countUnreadRx);
    void sealReceive(bool incomplete);
    void wipeSecret();
    bool requestStillActive(quint64 requestId) const;

    QTimer *m_timer = nullptr;
    ssh_session m_session = nullptr;
    ssh_channel m_channel = nullptr;
    ssh_key m_privateKey = nullptr;
    struct ForwardClient {
        SshLocalForwardSocket socket;
        ssh_channel channel = nullptr;
        QByteArray toRemote;
        QByteArray toLocal;
        int unacknowledgedRemoteBytes = 0;
        uint32_t lastRemoteWindow = 0;
        QElapsedTimer openingStarted;
        bool opening = true;
        bool localReadEof = false;
        bool localWriteShutdown = false;
        bool channelEofSent = false;
        bool channelWritePending = false;
        bool remoteEof = false;
        bool localSocketFailed = false;
    };
    SshLocalForwardTcpServer *m_forwardListener = nullptr;
    std::vector<ForwardClient> m_forwardClients;
    quint64 m_forwardId = 0;
    quint16 m_forwardPort = 0;
    QString m_forwardHost;
    quint16 m_forwardRemotePort = 0;
    bool m_forwardWritePending = false;
    size_t m_forwardRoundRobinStart = 0;
    std::atomic<int> m_forwardBufferedBytes{0};
    std::atomic<int> m_forwardBufferedBytesPeak{0};
    std::atomic<quint64> m_forwardBackpressureEvents{0};
    std::atomic<quint64> m_forwardRejectedConnections{0};
    std::atomic<int> m_forwardPendingConnections{0};
    std::atomic<int> m_forwardPendingHighWater{0};
    quint64 m_forwardLastRejectedDescriptorCount = 0;
    mutable QMutex m_bufferMutex;
    QByteArray m_rx;
    QByteArray m_tx;
    qsizetype m_txAcceptedInLibssh = 0;
    qint64 m_rxDropped = 0;
    qint64 m_txDiscarded = 0;
    quint64 m_generation = 0;
    quint64 m_activeRequestId = 0;
    std::atomic<quint64> m_cancelledRequestId{0};
    bool m_acceptWrites = false;
    bool m_initialized = false;
    bool m_shuttingDown = false;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    GenerationSealNotifier m_sealNotifier;
    bool m_resizePending = false;
    bool m_readStderrNext = false;
    bool m_cleanupUnreadBytesUnknown = false;
    Phase m_phase = Phase::Idle;
    QString m_state = QStringLiteral("Disconnected");
    QString m_host;
    QString m_username;
    QString m_privateKeyPath;
    QString m_knownHostsPath;
    quint16 m_port = 22;
    QByteArray m_secret;
    QElapsedTimer m_connectDeadline;
    QElapsedTimer m_remoteDrainErrorSince;
    int m_timeoutMs = 15000;
    int m_columns = 80;
    int m_rows = 24;
    static constexpr qsizetype MaxRxBytes = 1024 * 1024;
    static constexpr qsizetype MaxTxBytes = 1024 * 1024;
    static constexpr int MaxWorkerRxBytesPerTick = 64 * 1024;
    static constexpr int MaxWritePacketBytes = 4 * 1024;
    static constexpr int RemoteDrainErrorTimeoutMs = 5000;
};
