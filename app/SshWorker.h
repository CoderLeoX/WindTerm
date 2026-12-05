#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <QString>
#include <atomic>

#include "GenerationSealNotifier.h"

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
    void shutdown();

signals:
    void stateChanged(quint64 requestId, const QString &state);
    void progressChanged(quint64 requestId, const QString &phase);
    void hostKeyVerificationRequested(quint64 requestId, const QString &host, quint16 port,
                                      const QString &keyType, const QString &fingerprint);
    void credentialsRequested(quint64 requestId, bool privateKey);
    void errorOccurred(quint64 requestId, const QString &message);
    void rxSealed(quint64 requestId, bool incomplete);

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
