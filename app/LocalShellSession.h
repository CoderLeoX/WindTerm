#pragma once

#include "ByteSession.h"

#include <QThread>
#include <atomic>

class LocalShellWorker;

class LocalShellSession final : public ByteSession
{
    Q_OBJECT
public:
    explicit LocalShellSession(QObject *parent = nullptr);
    ~LocalShellSession() override;

    bool start(const QString &shell, const QString &workingDirectory, int columns, int rows);
    bool resize(int columns, int rows);
    void disconnectSession() override;
    QString sessionState() const override { return m_state; }
    bool isConnected() const override;
    bool isOpening() const override;
    qint64 sendBytes(const QByteArray &bytes) override;
    QByteArray takeReceivedBytes(int maxBytes) override;
    int bufferedReceiveBytes() const override;
    qint64 receivedBytesDropped() const override;
    qint64 txBytesDiscarded() const override;
    qint64 txBytesAccepted() const;
    qint64 txBytesWritten() const;
    qint64 logBytesDropped() const override { return 0; }
    qsizetype pendingWriteBytes() const override;
    QString windowsDiagnostics() const;
    void shutdown();
    void shutdownAsync() override;
    bool rxSealed() const override { return m_rxSealed; }
    bool incompleteRx() const override { return m_incompleteRx; }

private:
    bool ensureWorker();
    LocalShellWorker *m_worker = nullptr;
    QThread m_ioThread;
    std::atomic<quint64> m_generation{0};
    quint64 m_activeGeneration = 0;
    QString m_state = QStringLiteral("Disconnected");
    int m_columns = 80;
    int m_rows = 24;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    bool m_shutdownRequested = false;
};
