#pragma once

#include <QtGlobal>
#include <QString>
#include <cstddef>

// Hard limits for one explicitly started SSH local-forward mapping.
namespace SshLocalForwardPolicy {
constexpr int MaxConnections = 8;
constexpr int MaxPendingAcceptedSockets = 8;
constexpr int MaxBufferedBytesPerDirection = 256 * 1024;
constexpr int MaxBytesPerTick = 64 * 1024;
constexpr int MaxChannelWriteBytes = 4 * 1024;
constexpr int MaxUnacknowledgedChannelBytes = 64 * 1024;
// Patched libssh 0.12.2 used by the app sets WINDOW_DEFAULT to 64 * 32768.
// The protocol credit and buffered channel payload together are bounded by
// this window for a peer that obeys the advertised SSH channel window.
constexpr int LibsshChannelInboundWindowBytes = 64 * 32768;
constexpr int PerClientStagingBytes = 2 * MaxBufferedBytesPerDirection;
constexpr int PerClientApplicationQueuedBytes = PerClientStagingBytes
    + MaxUnacknowledgedChannelBytes;
constexpr int PerClientAccountedPayloadBytes = PerClientApplicationQueuedBytes
    + LibsshChannelInboundWindowBytes;
constexpr int MappingAccountedPayloadBytes = MaxConnections * PerClientAccountedPayloadBytes;
constexpr int PerClientObservedQueueBytes = PerClientStagingBytes
    + MaxUnacknowledgedChannelBytes;
constexpr int MappingObservedQueueBytes = MaxConnections * PerClientObservedQueueBytes;

inline bool canAcceptConnection(int activeConnections)
{
    return activeConnections >= 0 && activeConnections < MaxConnections;
}

inline bool canQueueAcceptedDescriptor(int pendingDescriptors)
{
    return pendingDescriptors >= 0 && pendingDescriptors < MaxPendingAcceptedSockets;
}

inline size_t nextRoundRobinStart(size_t current, size_t clientCount)
{
    return clientCount == 0 ? 0 : (current + 1) % clientCount;
}

inline int allowance(int bufferedBytes, int tickBytesRemaining)
{
    if (bufferedBytes < 0 || tickBytesRemaining <= 0
        || bufferedBytes >= MaxBufferedBytesPerDirection)
        return 0;
    return qMin(MaxBufferedBytesPerDirection - bufferedBytes,
                qMin(MaxBytesPerTick, tickBytesRemaining));
}

inline int channelWriteAllowance(int bufferedBytes, int unacknowledgedBytes,
                                int tickBytesRemaining)
{
    if (unacknowledgedBytes < 0
        || unacknowledgedBytes >= MaxUnacknowledgedChannelBytes)
        return 0;
    return qMin(bufferedBytes,
                qMin(allowance(bufferedBytes, tickBytesRemaining),
                     qMin(MaxUnacknowledgedChannelBytes - unacknowledgedBytes,
                          MaxChannelWriteBytes)));
}

inline bool validEndpoint(const QString &host, quint16 port)
{
    return !host.trimmed().isEmpty() && port != 0 && host.size() <= 253
        && !host.contains(QChar::Null) && !host.contains(QLatin1Char('\r'))
        && !host.contains(QLatin1Char('\n'));
}
} // namespace SshLocalForwardPolicy
