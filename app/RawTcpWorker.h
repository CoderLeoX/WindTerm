#pragma once

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QString>

class QTcpSocket;
class QTimer;

class RawTcpWorker final : public QObject
{
    Q_OBJECT

public:
    bool enqueueWrite(const QByteArray &bytes, quint64 requestId);
    QByteArray takeReceivedBytes(int maxBytes);
    int bufferedReceiveBytes() const;
    qint64 receivedBytesDropped() const;
    qint64 txBytesDiscarded() const;
    qsizetype pendingWriteBytes() const;

public slots:
    void initialize();
    void connectToHost(const QString &host, quint16 port, int timeoutMs, quint64 requestId);
    void disconnectSession(quint64 requestId);
    void shutdown();

signals:
    void stateChanged(quint64 requestId, const QString &state);
    void errorOccurred(quint64 requestId, const QString &message);

private slots:
    void readAvailable();
    void drainWrites();
    void handleSocketError();
    void handleDisconnected();

private:
    void finishConnection(quint64 requestId, const QString &state, const QString &message = {});
    void clearGeneration(quint64 requestId);
    void startGeneration(quint64 requestId);

    QTcpSocket *m_socket = nullptr;
    QTimer *m_connectTimer = nullptr;
    QTimer *m_writeTimer = nullptr;
    mutable QMutex m_mutex;
    QByteArray m_rx;
    QByteArray m_tx;
    qint64 m_outstanding = 0;
    qint64 m_writeInProgress = 0;
    qint64 m_txDiscarded = 0;
    qint64 m_rxDropped = 0;
    quint64 m_generation = 0;
    quint64 m_activeRequestId = 0;
    bool m_acceptWrites = false;
    bool m_shuttingDown = false;
    bool m_explicitClose = false;
    bool m_remoteClosePending = false;
    quint64 m_remoteCloseRequestId = 0;
    static constexpr int MaxRxBytes = 1024 * 1024;
    static constexpr int MaxTxBytes = 1024 * 1024;
};
