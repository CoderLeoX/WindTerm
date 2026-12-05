#pragma once

#include "SftpSession.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVector>
#include <atomic>

#include <libssh/libssh.h>
#include <libssh/sftp.h>

class QTimer;

class SftpWorker final : public QObject
{
    Q_OBJECT
public:
    void markCancelled(quint64 requestId, quint64 operationId);

public slots:
    void initialize();
    void connectToHost(quint64 requestId, const QString &host, quint16 port,
                       const QString &username, bool usePrivateKey,
                       const QString &privateKeyPath, const QString &knownHostsPath);
    void answerHostKey(quint64 requestId, int decision);
    void provideSecret(quint64 requestId, QByteArray secret);
    void listDirectory(quint64 requestId, quint64 operationId, QByteArray path);
    void loadNextPage(quint64 requestId, quint64 operationId);
    void uploadFile(quint64 requestId, quint64 operationId, QString localPath,
                    QByteArray remotePath);
    void downloadFile(quint64 requestId, quint64 operationId, QByteArray remotePath,
                      QString localPath, bool replaceConfirmed);
    void answerOverwrite(quint64 requestId, quint64 operationId, bool replace);
    void cancelOpening(quint64 requestId);
    void disconnectSession(quint64 requestId);
    void shutdown();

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

private slots:
    void processPending();

private:
    enum class Phase { Idle, Connecting, WaitingForHostKey, WaitingForCredentials,
                       AuthenticatingPassword, AuthenticatingKey, InitializingSftp, Ready };

    bool prepareKnownHosts(const QString &path, QString *error) const;
    void verifyHostKey();
    void beginAuthentication();
    void processConnection();
    void failConnection(const QString &message, bool broken);
    void clearHandles(bool broken);
    void closeHealthyDirectory();
    void beginListing(const QByteArray &path, quint64 operationId);
    void processListingOne();
    void publishPage(bool finalPage, bool truncated);
    void finishListing(bool success, const QString &message);
    void runUpload();
    void runDownload();
    void finishTransfer(bool success, const QString &message, bool remoteTemporaryMayRemain,
                        bool brokenConnection);
    bool transferCancelled() const;
    bool transferDeadlineExpired() const;
    void emitTransferProgress(bool force = false);
    bool validRemoteLeaf(const QByteArray &name, QString *reason) const;
    void setState(const QString &state);
    void setProgress(const QString &phase);
    void wipeSecret();
    bool requestStillActive(quint64 requestId) const;
    bool validRemotePath(const QByteArray &path, QString *reason) const;
    QString skippedNameSummary() const;
    static QByteArray joinRemotePath(const QByteArray &directory, const QByteArray &name);

    QTimer *m_timer = nullptr;
    ssh_session m_session = nullptr;
    sftp_session m_sftp = nullptr;
    sftp_dir m_directory = nullptr;
    sftp_file m_transferFile = nullptr;
    ssh_key m_privateKey = nullptr;
    QByteArray m_secret;
    QString m_host;
    QString m_username;
    QString m_privateKeyPath;
    QString m_knownHostsPath;
    quint64 m_requestId = 0;
    quint64 m_operationId = 0;
    quint16 m_port = 22;
    Phase m_phase = Phase::Idle;
    QElapsedTimer m_connectDeadline;
    QElapsedTimer m_listingDeadline;
    QElapsedTimer m_transferDeadline;
    QElapsedTimer m_progressThrottle;
    std::atomic<quint64> m_cancelledRequestId{0};
    std::atomic<quint64> m_cancelledOperationId{0};
    QVector<SftpEntry> m_page;
    QString m_transferLocalPath;
    QByteArray m_listingPath;
    QByteArray m_transferRemotePath;
    QByteArray m_transferTemporaryPath;
    QByteArray m_transferFinalPath;
    enum class TransferKind { None, Upload, Download };
    TransferKind m_transferKind = TransferKind::None;
    quint64 m_transferTotal = 0;
    quint64 m_transferCompleted = 0;
    bool m_transferReplace = false;
    bool m_transferAwaitingOverwrite = false;
    bool m_transferTempCreated = false;
    bool m_transferTempMayExist = false;
    qint64 m_listingBytes = 0;
    int m_listingEntries = 0;
    int m_scannedEntries = 0;
    int m_skippedEmptyNames = 0;
    int m_skippedLongNames = 0;
    int m_skippedSeparatorNames = 0;
    bool m_listingActive = false;
    bool m_listingWaitingForNextPage = false;
    bool m_initialized = false;
    bool m_shuttingDown = false;

    static constexpr int IdleReadTimeoutSeconds = 10;
    static constexpr int ConnectTimeoutMs = 15000;
    static constexpr int MaxListingDurationMs = 120000;
    static constexpr quint64 MaxTransferBytes = 8ull * 1024ull * 1024ull * 1024ull;
    static constexpr int TransferChunkBytes = 64 * 1024;
    static constexpr qint64 MaxTransferDurationMs = 24ll * 60ll * 60ll * 1000ll;
    static constexpr int PageEntries = 200;
    static constexpr int MaxListingEntries = 10000;
    static constexpr int MaxScannedEntries = 20000;
    static constexpr qint64 MaxListingBytes = 4 * 1024 * 1024;
    static constexpr qsizetype MaxNameBytes = 4096;
};
