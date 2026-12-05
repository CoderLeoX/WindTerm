#pragma once

#include "ByteSession.h"
#include "RawTcpSession.h"
#include "TelnetCodec.h"

class TelnetSession final : public ByteSession
{
    Q_OBJECT

public:
    explicit TelnetSession(QObject *parent = nullptr);
    ~TelnetSession() override = default;

    bool connectToHost(const QString &host, quint16 port, int timeoutMs = 10000);
    void disconnectSession() override;
    QString sessionState() const override { return m_state; }
    bool isConnected() const override { return m_state == QStringLiteral("Connected"); }
    bool isOpening() const override { return m_state == QStringLiteral("Opening"); }
    qint64 sendBytes(const QByteArray &bytes) override;
    QByteArray takeReceivedBytes(int maxBytes) override;
    int bufferedReceiveBytes() const override;
    qint64 receivedBytesDropped() const override;
    qint64 txBytesDiscarded() const override;
    qint64 logBytesDropped() const override { return 0; }
    qsizetype pendingWriteBytes() const override;
    bool rxSealed() const override;
    bool incompleteRx() const override;
    void shutdownAsync() override;

    bool setWindowSize(int columns, int rows);
    const TelnetCodec::Counters &telnetCounters() const { return m_codec.counters(); }

private:
    bool sendControlFrame(const QByteArray &frame);
    void failProtocol(const QString &message);
    void setState(const QString &state);
    void finishStreamIfNeeded(QByteArray *applicationBytes);

    RawTcpSession m_tcpSession;
    TelnetCodec m_codec;
    QString m_state = QStringLiteral("Disconnected");
    QString m_lastProtocolError;
    int m_columns = 80;
    int m_rows = 24;
    bool m_streamEnded = false;
    bool m_streamFinalized = true;
    bool m_protocolFailed = false;
    bool m_shutdownRequested = false;
    bool m_rxSealed = true;
    bool m_incompleteRx = false;
    static constexpr qsizetype MaxTxBytes = 1024 * 1024;
    static constexpr qsizetype ControlReserveBytes = 4 * 1024;
};
