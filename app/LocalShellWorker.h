#pragma once

#include <QObject>
#include <QByteArray>
#include <QMutex>
#include <QString>
#include "AtomicSharedState.h"
#include "WriteGenerationGate.h"
#include <atomic>
#include <memory>

class QTimer;
class QSocketNotifier;

class LocalShellWorker final : public QObject
{
    Q_OBJECT
public:
    explicit LocalShellWorker(QObject *parent = nullptr);
    void markCancelled(quint64 generation);
    bool enqueueWrite(quint64 generation, const QByteArray &bytes);
    QByteArray takeReceivedBytes(int maxBytes);
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;
    qint64 txBytesDiscarded() const;
    qint64 txBytesAccepted() const;
    qint64 txBytesWritten() const;
    qsizetype pendingWriteBytes() const;
    QString windowsDiagnostics() const;

public slots:
    void initialize();
    void startSession(quint64 generation, const QString &shell, const QString &workingDirectory,
                      int columns, int rows);
    void resize(quint64 generation, int columns, int rows);
    void disconnectSession(quint64 generation);
    void shutdown();

signals:
    void stateChanged(quint64 generation, const QString &state);
    void errorOccurred(quint64 generation, const QString &message);
    void rxSealed(quint64 generation, bool incomplete);
    void shutdownComplete();

private slots:
    void processIo();
    void checkExecResult();

private:
    void setState(const QString &state);
    void beginClose(const QString &reason = QStringLiteral("unspecified"));
    void signalCloseTargets(int signalNumber);
    void retire(bool failed, const QString &message = {});
    void appendReceived(const char *data, int size);
    void sealReceive(bool incomplete);
#ifdef Q_OS_WIN
    void processWindowsIo();
    struct WindowsBackend;
    static void recordWindowsStage(const std::shared_ptr<WindowsBackend> &backend,
                                   const QString &stage);
    AtomicSharedState<WindowsBackend> m_windows;
#endif

    QTimer *m_timer = nullptr;
    QSocketNotifier *m_execNotifier = nullptr;
    mutable QMutex m_bufferMutex;
    QByteArray m_rx;
    QByteArray m_tx;
    std::atomic<quint64> m_cancelledGeneration{0};
    std::atomic<quint64> m_writeGeneration{0};
    std::atomic<bool> m_writeOpen{false};
    quint64 m_generation = 0;
    QString m_state = QStringLiteral("Disconnected");
    int m_masterFd = -1;
    int m_execErrorFd = -1;
    qint64 m_shellPid = -1;
    qint64 m_shellSessionId = -1;
    qint64 m_initialProcessGroup = -1;
    qint64 m_foregroundProcessGroup = -1;
    std::shared_ptr<std::atomic<qint64>> m_rxDroppedTotal
        = std::make_shared<std::atomic<qint64>>(0);
    qint64 m_txDiscarded = 0;
    qint64 m_closeElapsedMs = 0;
    bool m_execConfirmed = false;
    bool m_shellReaped = false;
    bool m_ptyEof = false;
    bool m_closing = false;
    bool m_shutdown = false;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_failurePending = false;
    QString m_failureMessage;
    static constexpr qsizetype MaxRxBytes = 1024 * 1024;
    static constexpr qsizetype MaxTxBytes = 1024 * 1024;
    static constexpr int MaxReadBytesPerTick = 64 * 1024;
};
