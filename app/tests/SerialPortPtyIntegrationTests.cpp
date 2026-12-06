#include "../ByteSession.h"
#include "../SerialHexPayload.h"
#include "../SerialTextPayload.h"
#include "../SerialSession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#include <pty.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (condition)
        return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

bool waitUntil(const std::function<bool()> &condition, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (condition())
            return true;
        QThread::msleep(1);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    return condition();
}

struct PtyPair {
    int master = -1;
    QString slaveName;

    ~PtyPair()
    {
        if (master >= 0)
            ::close(master);
    }
};

bool makePty(PtyPair &pair)
{
    int slave = -1;
    char name[256]{};
    if (::openpty(&pair.master, &slave, name, nullptr, nullptr) != 0) {
        std::cerr << "openpty failed: " << std::strerror(errno) << '\n';
        return false;
    }
    if (::close(slave) != 0) {
        std::cerr << "close(openpty slave) failed: " << std::strerror(errno) << '\n';
        return false;
    }
    const int flags = ::fcntl(pair.master, F_GETFL, 0);
    if (flags < 0 || ::fcntl(pair.master, F_SETFL, flags | O_NONBLOCK) != 0) {
        std::cerr << "could not make PTY master nonblocking: " << std::strerror(errno) << '\n';
        return false;
    }
    pair.slaveName = QString::fromLocal8Bit(name);
    return true;
}

bool writeAll(int fd, const QByteArray &bytes, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    qsizetype offset = 0;
    while (offset < bytes.size() && timer.elapsed() < timeoutMs) {
        pollfd descriptor{fd, POLLOUT, 0};
        const int ready = ::poll(&descriptor, 1, 50);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0) {
            std::cerr << "poll(POLLOUT) failed: " << std::strerror(errno) << '\n';
            return false;
        }
        if (ready == 0)
            continue;
        const ssize_t count = ::write(fd, bytes.constData() + offset,
                                      static_cast<size_t>(bytes.size() - offset));
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (count <= 0) {
            std::cerr << "PTY master write failed: " << std::strerror(errno) << '\n';
            return false;
        }
        offset += count;
    }
    return offset == bytes.size();
}

bool readExactly(int fd, qsizetype expectedSize, QByteArray &result, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (result.size() < expectedSize && timer.elapsed() < timeoutMs) {
        pollfd descriptor{fd, POLLIN, 0};
        const int ready = ::poll(&descriptor, 1, 50);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0) {
            std::cerr << "poll(POLLIN) failed: " << std::strerror(errno) << '\n';
            return false;
        }
        if (ready == 0)
            continue;
        char buffer[4096];
        const ssize_t count = ::read(fd, buffer, sizeof(buffer));
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (count <= 0) {
            std::cerr << "PTY master read failed: " << std::strerror(errno) << '\n';
            return false;
        }
        result.append(buffer, static_cast<int>(count));
    }
    return result.size() == expectedSize;
}

QByteArray binaryVector(int salt)
{
    QByteArray bytes;
    bytes.reserve(4096);
    for (int i = 0; i < 4096; ++i)
        bytes.append(static_cast<char>((i * 73 + salt) & 0xff));
    return bytes;
}

bool waitForState(SerialSession &session, const QString &expected, int timeoutMs = 5000)
{
    return waitUntil([&] { return session.sessionState() == expected; }, timeoutMs);
}

bool exchange(SerialSession &session, int master, int salt, const char *label)
{
    const QByteArray outbound = binaryVector(salt);
    if (session.sendBytes(outbound) != outbound.size()) {
        std::cerr << "FAIL: " << label << " TX was not accepted as one complete vector\n";
        ++failures;
        return false;
    }
    QByteArray receivedByPeer;
    if (!readExactly(master, outbound.size(), receivedByPeer, 5000)) {
        std::cerr << "FAIL: " << label << " TX did not reach the PTY peer before timeout\n";
        ++failures;
        return false;
    }
    expect(receivedByPeer == outbound, "outbound binary vector is byte-exact at the PTY peer");

    const QByteArray inbound = binaryVector(salt + 91);
    if (!writeAll(master, inbound, 5000)) {
        std::cerr << "FAIL: " << label << " PTY peer could not write inbound vector\n";
        ++failures;
        return false;
    }
    if (!waitUntil([&] { return session.bufferedReceiveBytes() >= inbound.size(); }, 5000)) {
        std::cerr << "FAIL: " << label << " RX did not arrive before timeout; buffered="
                  << session.bufferedReceiveBytes() << '\n';
        ++failures;
        return false;
    }
    const QByteArray receivedByApp = session.takeReceivedBytes(inbound.size());
    expect(receivedByApp == inbound, "inbound binary vector is byte-exact at SerialSession");
    return true;
}

void testInvalidDeviceThenConnect()
{
    SerialSession session;
    QStringList errors;
    QObject::connect(&session, &ByteSession::errorOccurred, &session,
                     [&errors](const QString &error) { errors.append(error); });

    QTemporaryDir missingPortDirectory;
    expect(missingPortDirectory.isValid(), "temporary directory for missing-device probe exists");
    const QString missingPort = missingPortDirectory.filePath(QStringLiteral("device-does-not-exist"));
    expect(session.connectPort(missingPort, 115200, QSerialPort::Data8,
                               QSerialPort::NoParity, QSerialPort::OneStop,
                               QSerialPort::NoFlowControl),
           "missing-device open request is queued");
    expect(waitUntil([&] {
        return session.sessionState() == QStringLiteral("Error") && !errors.isEmpty();
    }, 5000), "missing device reaches Error and emits a message within the bounded wait");
    expect(session.rxSealed(), "failed open seals the receive generation");
    expect(!errors.isEmpty(), "failed open emits an actionable error");

    PtyPair pair;
    if (!makePty(pair)) {
        ++failures;
        return;
    }
    expect(session.connectPort(pair.slaveName, 921600, QSerialPort::Data8,
                               QSerialPort::NoParity, QSerialPort::OneStop,
                               QSerialPort::NoFlowControl),
           "valid PTY opens at 921600 baud after the missing-device error");
    expect(waitForState(session, QStringLiteral("Connected")),
           "valid PTY reaches Connected after open error");
    expect(session.ioWorkerAffinityValid(), "serial I/O worker owns its QSerialPort thread");
    if (!session.isConnected())
        return;

    QByteArray parsedHex;
    QString hexError;
    qsizetype queuedHexBytes = 0;
    expect(SerialHexPayload::parse(QStringLiteral("00 ff 80 41"), &parsedHex, &hexError)
               && parsedHex == QByteArray::fromHex("00ff8041"),
           "the UI hex payload grammar produces the intended bytes");
    expect(SerialHexPayload::send(&session, QStringLiteral("00 ff 80 41"),
                                  &queuedHexBytes, &hexError)
               && queuedHexBytes == 4,
           "the production hex-send path queues exactly four bytes");
    QByteArray hexPeerBytes;
    expect(readExactly(pair.master, 4, hexPeerBytes, 5000)
               && hexPeerBytes == QByteArray::fromHex("00ff8041"),
           "the PTY peer receives the exact binary hex payload without an added newline");

    qsizetype queuedTextBytes = 0;
    QString textError;
    expect(SerialTextPayload::send(&session, QStringLiteral("AT+VERSION?"),
                                   SerialTextPayload::LineEnding::CRLF,
                                   &queuedTextBytes, &textError)
               && queuedTextBytes == 13,
           "the production ASCII-send path queues UTF-8 text and selected CRLF");
    QByteArray textPeerBytes;
    expect(readExactly(pair.master, 13, textPeerBytes, 5000)
               && textPeerBytes == QByteArray("AT+VERSION?\r\n", 13),
           "the PTY peer receives the exact ASCII command and selected line ending");

    exchange(session, pair.master, 11, "first serial generation configured at 921600 baud");
    session.disconnectPort();
    expect(waitForState(session, QStringLiteral("Disconnected")),
           "first serial generation closes within the bounded wait");
    expect(session.rxSealed(), "disconnect seals the receive generation");
    expect(!session.incompleteRx(), "fully drained PTY generation is not marked incomplete");
    expect(session.bufferedReceiveBytes() == 0, "first generation RX queue is drained before reconnect");
    expect(session.sendBytes(QByteArray::fromHex("00ff")) < 0,
           "closed serial generation rejects TX before reconnect");

    expect(session.connectPort(pair.slaveName, 115200, QSerialPort::Data8,
                               QSerialPort::NoParity, QSerialPort::OneStop,
                               QSerialPort::NoFlowControl),
           "same PTY can be reopened as a new serial generation");
    expect(waitForState(session, QStringLiteral("Connected")),
           "second serial generation reaches Connected");
    if (session.isConnected())
        exchange(session, pair.master, 47, "reconnected serial generation");

    session.disconnectPort();
    expect(waitForState(session, QStringLiteral("Disconnected")),
           "second serial generation closes within the bounded wait");
    expect(session.rxSealed(), "second disconnect seals RX before shutdown");
    bool shutdownComplete = false;
    QObject::connect(&session, &ByteSession::shutdownFinished, &session,
                     [&shutdownComplete] { shutdownComplete = true; });
    session.shutdownAsync();
    expect(waitUntil([&] { return shutdownComplete; }, 5000),
           "serial I/O and payload logger finish asynchronous shutdown");
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testInvalidDeviceThenConnect();
    if (failures == 0)
        std::cout << "PASS: Linux PTY serial binary TX/RX, error handling, close, and reconnect\n";
    return failures == 0 ? 0 : 1;
}
