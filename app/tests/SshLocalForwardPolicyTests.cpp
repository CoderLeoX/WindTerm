#include "../SshLocalForwardPolicy.h"

#include <QCoreApplication>
#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char *name)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    using namespace SshLocalForwardPolicy;
    expect(canAcceptConnection(0), "first connection accepted");
    expect(canAcceptConnection(MaxConnections - 1), "last available slot accepted");
    expect(!canAcceptConnection(MaxConnections), "limit rejects next connection");
    expect(canQueueAcceptedDescriptor(0), "pending descriptor queue accepts first socket");
    expect(canQueueAcceptedDescriptor(MaxPendingAcceptedSockets - 1),
           "pending descriptor queue accepts final slot");
    expect(!canQueueAcceptedDescriptor(MaxPendingAcceptedSockets),
           "pending descriptor queue rejects overflow");
    expect(nextRoundRobinStart(0, 8) == 1 && nextRoundRobinStart(7, 8) == 0,
           "round-robin start advances and wraps across worker ticks");
    expect(nextRoundRobinStart(0, 0) == 0, "empty round-robin list resets safely");
    expect(LibsshChannelInboundWindowBytes == 2 * 1024 * 1024,
           "libssh inbound window is included in per-channel accounting");
    expect(PerClientObservedQueueBytes == 576 * 1024,
           "observed application queues include both staging directions and unacknowledged data");
    expect(PerClientAccountedPayloadBytes == 2624 * 1024,
           "per-channel estimate includes application queues and patched libssh window");
    expect(MappingAccountedPayloadBytes == 20 * 1024 * 1024 + 512 * 1024,
           "eight-channel estimate is 20.5 MiB");
    expect(allowance(0, MaxBytesPerTick + 1) == MaxBytesPerTick, "tick budget caps read");
    expect(allowance(MaxBufferedBytesPerDirection - 1, 8192) == 1,
           "buffer boundary permits only remaining byte");
    expect(allowance(MaxBufferedBytesPerDirection, 8192) == 0,
           "full staging buffer applies backpressure");
    expect(allowance(0, 0) == 0, "empty tick budget does no work");
    expect(channelWriteAllowance(0, 0, 10000) == 0,
           "empty channel buffer produces no write budget");
    expect(channelWriteAllowance(1, 0, 10000) == 1,
           "one-byte staging queue never reads beyond its payload");
    expect(channelWriteAllowance(20, 0, 10000) == 20,
           "channel write never exceeds bytes actually staged");
    expect(channelWriteAllowance(4095, 0, 10000) == 4095,
           "channel write allows a queue just below packet cap");
    expect(channelWriteAllowance(4096, 0, 10000) == 4096,
           "channel write permits the exact packet cap");
    expect(channelWriteAllowance(4097, 0, 10000) == MaxChannelWriteBytes,
           "channel write stops at packet cap for larger queues");
    expect(channelWriteAllowance(10000, 0, 10000) == MaxChannelWriteBytes,
           "channel write is packet bounded");
    expect(channelWriteAllowance(20, MaxUnacknowledgedChannelBytes - 1, 10000) == 1,
           "channel credit boundary permits only remaining byte");
    expect(channelWriteAllowance(20, MaxUnacknowledgedChannelBytes, 10000) == 0,
           "unacknowledged SSH window credit applies backpressure");
    expect(validEndpoint(QStringLiteral("db.internal"), 5432), "valid target accepted");
    expect(!validEndpoint(QStringLiteral(" "), 5432), "empty target rejected");
    expect(!validEndpoint(QStringLiteral("db.internal"), 0), "zero remote port rejected");
    expect(!validEndpoint(QStringLiteral("db\n.internal"), 5432), "control character rejected");
    return failures == 0 ? 0 : 1;
}
