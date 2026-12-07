#pragma once

#include <QHostAddress>
#include <QTcpServer>
#include <QtGlobal>

#include <vector>

#include "SshLocalForwardPolicy.h"

class SshLocalForwardTcpServer final : public QTcpServer
{
public:
    static constexpr int MaxPendingDescriptors = SshLocalForwardPolicy::MaxPendingAcceptedSockets;

    ~SshLocalForwardTcpServer() override;
    bool takePendingDescriptor(qintptr *descriptor);
    int pendingDescriptorCount() const { return static_cast<int>(m_pending.size()); }
    int pendingDescriptorHighWater() const { return m_pendingHighWater; }
    quint64 rejectedDescriptorCount() const { return m_rejected; }

protected:
    void incomingConnection(qintptr socketDescriptor) override;

private:
    std::vector<qintptr> m_pending;
    int m_pendingHighWater = 0;
    quint64 m_rejected = 0;
};

class SshLocalForwardSocket final
{
public:
    enum class IoStatus { Progress, WouldBlock, EndOfStream, Error };
    struct IoResult {
        IoStatus status = IoStatus::WouldBlock;
        int bytes = 0;
        int error = 0;
    };

    SshLocalForwardSocket() = default;
    explicit SshLocalForwardSocket(qintptr descriptor);
    ~SshLocalForwardSocket();
    SshLocalForwardSocket(const SshLocalForwardSocket &) = delete;
    SshLocalForwardSocket &operator=(const SshLocalForwardSocket &) = delete;
    SshLocalForwardSocket(SshLocalForwardSocket &&other) noexcept;
    SshLocalForwardSocket &operator=(SshLocalForwardSocket &&other) noexcept;

    bool isValid() const;
    qintptr descriptor() const { return m_descriptor; }
    quint16 peerPort() const;
    IoResult read(char *destination, int capacity);
    IoResult write(const char *source, int length);
    bool shutdownWrite(int *error = nullptr);
    void close();

    static bool setNonBlocking(qintptr descriptor, int *error = nullptr);
    static bool shutdownWriteDescriptor(qintptr descriptor, int *error = nullptr);
    static void closeDescriptor(qintptr descriptor);

private:
    qintptr m_descriptor = -1;
};
