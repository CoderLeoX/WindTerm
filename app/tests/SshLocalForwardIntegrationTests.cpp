#include "../SshSession.h"
#include "../SshLocalForwardPolicy.h"
#include "../SshLocalForwardSocket.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <algorithm>
#include <memory>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {
int failures = 0;
void expect(bool ok, const char *name)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs)
{
    QEventLoop loop;
    QTimer poll;
    QTimer timeout;
    poll.setInterval(5);
    timeout.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (predicate()) loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    if (predicate()) return true;
    poll.start();
    timeout.start(timeoutMs);
    loop.exec();
    poll.stop();
    return predicate();
}

quint16 unusedLoopbackPort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return 0;
    const quint16 port = server.serverPort();
    server.close();
    return port;
}

qintptr connectNativeLoopback(quint16 port)
{
    const int descriptor = ::socket(AF_INET, SOCK_STREAM, 0);
    if (descriptor < 0)
        return -1;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (::connect(descriptor, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0
        || !SshLocalForwardSocket::setNonBlocking(descriptor)) {
        ::close(descriptor);
        return -1;
    }
    return descriptor;
}

bool runProgram(const QString &program, const QStringList &args, QString *error)
{
    QProcess process;
    process.start(program, args);
    if (!process.waitForStarted(3000) || !process.waitForFinished(10000)
        || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error) *error = QString::fromLocal8Bit(process.readAllStandardError());
        return false;
    }
    return true;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: ssh-local-forward-integration <sshd> <ssh-keygen>\n");
        return 2;
    }
    const QString sshdPath = QString::fromLocal8Bit(argv[1]);
    const QString sshKeygenPath = QString::fromLocal8Bit(argv[2]);
    QTemporaryDir temporary;
    expect(temporary.isValid(), "temporary ssh peer directory created");
    if (!temporary.isValid()) return 1;

    const QString hostKey = temporary.filePath(QStringLiteral("host_key"));
    const QString clientKey = temporary.filePath(QStringLiteral("client_key"));
    QString toolError;
    expect(runProgram(sshKeygenPath,
        {QStringLiteral("-q"), QStringLiteral("-t"), QStringLiteral("ed25519"),
         QStringLiteral("-N"), QString(), QStringLiteral("-f"), hostKey}, &toolError),
        "temporary ssh host key generated");
    expect(runProgram(sshKeygenPath,
        {QStringLiteral("-q"), QStringLiteral("-t"), QStringLiteral("ed25519"),
         QStringLiteral("-N"), QString(), QStringLiteral("-f"), clientKey}, &toolError),
        "temporary client key generated");
    if (failures) {
        std::fprintf(stderr, "ssh-keygen: %s\n", qPrintable(toolError));
        return 1;
    }
    QFile publicKey(clientKey + QStringLiteral(".pub"));
    expect(publicKey.open(QIODevice::ReadOnly), "client public key readable");
    const QByteArray authorized = publicKey.readAll();
    publicKey.close();
    QFile authorizedKeys(temporary.filePath(QStringLiteral("authorized_keys")));
    expect(authorizedKeys.open(QIODevice::WriteOnly), "authorized_keys created");
    authorizedKeys.write(authorized);
    authorizedKeys.close();

    const quint16 sshPort = unusedLoopbackPort();
    if (sshPort == 0) {
        std::fprintf(stderr, "BLOCKED: sandbox denied loopback bind for sshd port selection.\n");
        return 2;
    }
    const QString configPath = temporary.filePath(QStringLiteral("sshd_config"));
    QFile config(configPath);
    expect(config.open(QIODevice::WriteOnly | QIODevice::Text), "sshd config created");
    const QByteArray configText = QStringLiteral(
        "Port %1\nListenAddress 127.0.0.1\nHostKey %2\nPidFile %3\n"
        "AuthorizedKeysFile %4\nStrictModes no\nPubkeyAuthentication yes\n"
        "PasswordAuthentication no\nKbdInteractiveAuthentication no\nUsePAM no\n"
        "AllowUsers %5\nAllowTcpForwarding yes\nPermitOpen any\n"
        "LogLevel ERROR\n")
        .arg(sshPort).arg(hostKey, temporary.filePath(QStringLiteral("sshd.pid")),
                          authorizedKeys.fileName(), QString::fromLocal8Bit(qgetenv("USER")))
        .toUtf8();
    config.write(configText);
    config.close();

    QProcess configCheck;
    configCheck.start(sshdPath, {QStringLiteral("-t"), QStringLiteral("-f"), configPath});
    if (!configCheck.waitForFinished(3000) || configCheck.exitCode() != 0) {
        std::fprintf(stderr, "sshd config validation failed: %s\n",
                     qPrintable(QString::fromLocal8Bit(configCheck.readAllStandardError())));
        return 1;
    }

    QProcess sshd;
    sshd.start(sshdPath,
               {QStringLiteral("-D"), QStringLiteral("-e"), QStringLiteral("-f"), configPath});
    if (!sshd.waitForStarted(3000)) {
        std::fprintf(stderr, "sshd unavailable: %s\n",
                     qPrintable(QString::fromLocal8Bit(sshd.readAllStandardError())));
        return 1;
    }
    bool sshdReady = false;
    const bool sshdReadyWithinDeadline = waitUntil([&] {
        QTcpSocket probe;
        probe.connectToHost(QHostAddress::LocalHost, sshPort);
        sshdReady = probe.waitForConnected(25);
        probe.abort();
        return sshdReady || sshd.state() != QProcess::Running;
    }, 3000);
    if (!sshdReadyWithinDeadline || !sshdReady) {
        std::fprintf(stderr, "sshd did not listen (process state=%d): %s\n",
            static_cast<int>(sshd.state()),
            qPrintable(QString::fromLocal8Bit(sshd.readAllStandardError())));
        sshd.kill(); sshd.waitForFinished(3000);
        return 1;
    }
    QTcpServer echo;
    if (!echo.listen(QHostAddress::LocalHost, 0)) {
        std::fprintf(stderr, "BLOCKED: sandbox denied loopback echo listener: %s\n",
                     qPrintable(echo.errorString()));
        return 2;
    }
    QObject::connect(&echo, &QTcpServer::newConnection, &echo, [&] {
        while (echo.hasPendingConnections()) {
            QTcpSocket *socket = echo.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                             [socket] { socket->write(socket->readAll()); });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });
    SshLocalForwardTcpServer halfClosePeer;
    if (!halfClosePeer.listen(QHostAddress::LocalHost, 0)) {
        std::fprintf(stderr, "BLOCKED: sandbox denied half-close peer listener: %s\n",
                     qPrintable(halfClosePeer.errorString()));
        return 2;
    }
    const QByteArray halfCloseRequest("request-before-fin\0\xff", 20);
    const QByteArray halfCloseResponse("response-after-peer-eof\0\xfe", 25);
    QTcpServer slowPeer;
    if (!slowPeer.listen(QHostAddress::LocalHost, 0)) {
        std::fprintf(stderr, "BLOCKED: sandbox denied slow-peer listener: %s\n",
                     qPrintable(slowPeer.errorString()));
        return 2;
    }
    QObject::connect(&slowPeer, &QTcpServer::newConnection, &slowPeer, [&] {
        while (slowPeer.hasPendingConnections())
            slowPeer.nextPendingConnection(); // Intentionally do not read: exercise TCP backpressure.
    });

    SshSession session;
    bool connected = false;
    bool keyPrompted = false;
    QString sshError;
    QString sshProgress;
    QObject::connect(&session, &SshSession::stateChanged, &session,
                     [&](const QString &state) { connected = state == QStringLiteral("Connected"); });
    QObject::connect(&session, &SshSession::hostKeyVerificationRequested, &session,
        [&](quint64 id, const QString &, quint16, const QString &, const QString &) {
            keyPrompted = true;
            session.answerHostKey(id, SshSession::HostKeyDecision::TrustOnce);
        });
    QObject::connect(&session, &SshSession::credentialsRequested, &session,
        [&](quint64 id, bool privateKey) {
            if (privateKey) session.provideSecret(id, QByteArray{});
        });
    QObject::connect(&session, &SshSession::progressChanged, &session,
                     [&](const QString &phase) { sshProgress = phase; });
    QObject::connect(&session, &ByteSession::errorOccurred, &session,
                     [&](const QString &message) { sshError = message; });
    const QString username = QString::fromLocal8Bit(qgetenv("USER"));
    expect(session.connectToHost(QStringLiteral("127.0.0.1"), sshPort, username, true,
                                 clientKey, 80, 24, 10000), "ssh session queued");
    expect(waitUntil([&] { return connected || session.sessionState() == QStringLiteral("Error"); },
                     12000), "ssh peer reaches terminal state");
    expect(connected && keyPrompted, "ssh peer connected after explicit host-key decision");
    if (!connected) {
        std::fprintf(stderr, "SSH state=%s prompt=%d progress=%s error=%s sshd=%s\n",
            qPrintable(session.sessionState()), keyPrompted ? 1 : 0,
            qPrintable(sshProgress), qPrintable(sshError),
            qPrintable(QString::fromLocal8Bit(sshd.readAllStandardError())));
        sshd.kill();
        sshd.waitForFinished(3000);
        return 1;
    }

    quint16 localPort = 0;
    bool forwardStarted = false;
    QObject::connect(&session, &SshSession::localForwardStarted, &session,
                     [&](quint64, quint16 port) { localPort = port; forwardStarted = true; });
    expect(session.startLocalForward(0, QStringLiteral("127.0.0.1"), echo.serverPort()),
           "loopback forward request accepted");
    expect(waitUntil([&] { return forwardStarted; }, 5000), "ephemeral local port reported");
    expect(localPort != 0, "ephemeral local port is nonzero");

    QTcpSocket local;
    local.connectToHost(QHostAddress::LocalHost, localPort);
    expect(local.waitForConnected(3000), "local client connects through loopback listener");
    const QByteArray binary("forward\0bytes\xff\x01", 15);
    expect(local.write(binary) == binary.size(), "binary bytes written to forward");
    expect(local.waitForBytesWritten(3000), "binary bytes leave local socket");
    expect(waitUntil([&] { return local.bytesAvailable() >= binary.size(); }, 5000),
           "binary echo returned through SSH channel");
    expect(local.read(binary.size()) == binary, "NUL and non-UTF8 bytes preserved exactly");
    expect(!session.takeReceivedBytes(64 * 1024).contains(binary),
           "forwarded bytes never enter the SSH shell receive queue");
    local.abort();
    expect(local.state() == QAbstractSocket::UnconnectedState,
           "binary test client is aborted before concurrency test");
    QEventLoop cleanupTick;
    QTimer cleanupDelay;
    cleanupDelay.setSingleShot(true);
    QObject::connect(&cleanupDelay, &QTimer::timeout, &cleanupTick, &QEventLoop::quit);
    cleanupDelay.start(50);
    cleanupTick.exec(); // Let the worker observe the closed socket and release its SSH channel.

    bool initialForwardStopped = false;
    QObject::connect(&session, &SshSession::localForwardStopped, &session,
                     [&](quint64) { initialForwardStopped = true; });
    session.stopLocalForward();
    expect(waitUntil([&] { return initialForwardStopped; }, 3000),
           "echo mapping stops before half-close peer mapping");

    bool halfCloseForwardStarted = false;
    quint16 halfCloseLocalPort = 0;
    QObject::connect(&session, &SshSession::localForwardStarted, &session,
        [&](quint64, quint16 port) {
            halfCloseLocalPort = port;
            halfCloseForwardStarted = true;
        });
    expect(session.startLocalForward(0, QStringLiteral("127.0.0.1"), halfClosePeer.serverPort()),
           "half-close mapping starts");
    expect(waitUntil([&] { return halfCloseForwardStarted; }, 3000),
           "half-close mapping port reported");
    SshLocalForwardSocket halfCloseClient(connectNativeLoopback(halfCloseLocalPort));
    expect(halfCloseClient.isValid(), "native half-close client connects to loopback mapping");
    QByteArray peerReceived;
    QByteArray clientReceived;
    std::unique_ptr<SshLocalForwardSocket> halfCloseTarget;
    qsizetype halfCloseRequestSent = 0;
    bool localWriteShutdown = false;
    bool peerSawEof = false;
    bool peerResponseStarted = false;
    bool peerWriteShutdown = false;
    bool clientSawEof = false;
    int socketError = 0;
    qintptr pendingDescriptor = -1;
    const bool requestReachedTarget = waitUntil([&] {
        if (halfCloseRequestSent < halfCloseRequest.size() && !localWriteShutdown) {
            const auto sent = halfCloseClient.write(
                halfCloseRequest.constData() + halfCloseRequestSent,
                halfCloseRequest.size() - static_cast<int>(halfCloseRequestSent));
            if (sent.status == SshLocalForwardSocket::IoStatus::Progress) {
                halfCloseRequestSent += sent.bytes;
            } else if (sent.status == SshLocalForwardSocket::IoStatus::Error) {
                socketError = sent.error;
                return false;
            }
        }
        if (!halfCloseTarget && halfClosePeer.takePendingDescriptor(&pendingDescriptor))
            halfCloseTarget = std::make_unique<SshLocalForwardSocket>(pendingDescriptor);
        if (halfCloseTarget) {
            char buffer[256];
            const auto received = halfCloseTarget->read(buffer, sizeof(buffer));
            if (received.status == SshLocalForwardSocket::IoStatus::Progress)
                peerReceived.append(buffer, received.bytes);
            else if (received.status == SshLocalForwardSocket::IoStatus::EndOfStream)
                peerSawEof = true;
            else if (received.status == SshLocalForwardSocket::IoStatus::Error)
                socketError = received.error;
        }
        return peerReceived == halfCloseRequest;
    }, 4000);
    expect(requestReachedTarget, "half-close target receives the complete binary request");
    expect(halfCloseTarget && !peerSawEof && !peerResponseStarted,
           "remote test peer waits for local FIN before responding");
    int shutdownError = 0;
    expect(SshLocalForwardSocket::shutdownWriteDescriptor(
               halfCloseClient.descriptor(), &shutdownError),
           "local client sends a native write-half FIN");
    localWriteShutdown = true;
    QByteArray halfCloseResponseToSend;
    expect(waitUntil([&] {
        if (halfCloseTarget && !peerSawEof) {
            char buffer[256];
            const auto received = halfCloseTarget->read(buffer, sizeof(buffer));
            if (received.status == SshLocalForwardSocket::IoStatus::Progress)
                peerReceived.append(buffer, received.bytes);
            else if (received.status == SshLocalForwardSocket::IoStatus::EndOfStream)
                peerSawEof = true;
            else if (received.status == SshLocalForwardSocket::IoStatus::Error)
                socketError = received.error;
        }
        if (peerSawEof && !peerResponseStarted) {
            peerResponseStarted = peerReceived == halfCloseRequest;
            if (peerResponseStarted)
                halfCloseResponseToSend = halfCloseResponse;
        }
        if (peerResponseStarted && !halfCloseResponseToSend.isEmpty()) {
            const auto sent = halfCloseTarget->write(halfCloseResponseToSend.constData(),
                                                     halfCloseResponseToSend.size());
            if (sent.status == SshLocalForwardSocket::IoStatus::Progress) {
                halfCloseResponseToSend.remove(0, sent.bytes);
                if (halfCloseResponseToSend.isEmpty()) {
                    peerWriteShutdown = halfCloseTarget->shutdownWrite(&socketError);
                    halfCloseTarget->close();
                }
            } else if (sent.status == SshLocalForwardSocket::IoStatus::Error) {
                socketError = sent.error;
            }
        }
        char buffer[256];
        const auto received = halfCloseClient.read(buffer, sizeof(buffer));
        if (received.status == SshLocalForwardSocket::IoStatus::Progress)
            clientReceived.append(buffer, received.bytes);
        else if (received.status == SshLocalForwardSocket::IoStatus::EndOfStream)
            clientSawEof = true;
        else if (received.status == SshLocalForwardSocket::IoStatus::Error)
            socketError = received.error;
        return clientSawEof;
    }, 7000), "response after remote EOF returns and then reaches local EOF");
    expect(peerSawEof && peerResponseStarted && peerWriteShutdown,
           "forward propagates local FIN to the target before its response");
    expect(peerReceived == halfCloseRequest,
           "the complete request drains before channel EOF is sent");
    expect(clientReceived == halfCloseResponse,
           "complete binary response survives the local write-half close");
    if (!peerSawEof || clientReceived != halfCloseResponse || !clientSawEof)
        std::fprintf(stderr, "half-close diagnostics: peerBytes=%s response=%s eof=%d/%d error=%d ssh=%s\n",
            peerReceived.toHex().constData(), clientReceived.toHex().constData(),
            peerSawEof ? 1 : 0, clientSawEof ? 1 : 0, socketError,
            qPrintable(session.sessionState()));
    halfCloseClient.close();
    bool halfCloseForwardStopped = false;
    QObject::connect(&session, &SshSession::localForwardStopped, &session,
                     [&](quint64) { halfCloseForwardStopped = true; });
    session.stopLocalForward();
    expect(waitUntil([&] { return halfCloseForwardStopped; }, 3000),
           "half-close test mapping stops cleanly");

    forwardStarted = false;
    localPort = 0;
    expect(session.startLocalForward(0, QStringLiteral("127.0.0.1"), echo.serverPort()),
           "echo mapping restarts for concurrency vectors");
    expect(waitUntil([&] { return forwardStarted; }, 3000),
           "restarted echo mapping port reported");

    std::vector<std::unique_ptr<QTcpSocket>> concurrentClients;
    QStringList forwardErrors;
    int openedForwardChannels = 0;
    QObject::connect(&session, &SshSession::localForwardError, &session,
        [&](quint64, const QString &message) { forwardErrors.append(message); });
    QObject::connect(&session, &SshSession::localForwardChannelOpened, &session,
                     [&](quint64) { ++openedForwardChannels; });
    for (int i = 0; i < SshLocalForwardPolicy::MaxConnections; ++i) {
        auto socket = std::make_unique<QTcpSocket>();
        socket->connectToHost(QHostAddress::LocalHost, localPort);
        concurrentClients.push_back(std::move(socket));
    }
    const bool allLocalConnected = waitUntil([&] {
        for (const auto &socket : concurrentClients)
            if (socket->state() != QAbstractSocket::ConnectedState) return false;
        return true;
    }, 4000);
    expect(allLocalConnected, "eight loopback clients reach the listener");
    std::vector<QByteArray> connectionCanaries;
    std::vector<QByteArray> connectionReplies(concurrentClients.size());
    for (size_t i = 0; i < concurrentClients.size(); ++i) {
        const QByteArray canary = QByteArray("CONNECTION_")
            + QByteArray::number(static_cast<qulonglong>(i)) + QByteArray("\n");
        connectionCanaries.push_back(canary);
        concurrentClients[i]->write(canary);
    }
    const bool eightEchoed = waitUntil([&] {
        for (size_t i = 0; i < concurrentClients.size(); ++i)
            connectionReplies[i] += concurrentClients[i]->readAll();
        int echoCount = 0;
        for (size_t i = 0; i < concurrentClients.size(); ++i)
            echoCount += connectionReplies[i].contains(connectionCanaries[i]) ? 1 : 0;
        return echoCount == SshLocalForwardPolicy::MaxConnections;
    }, 4000);
    int echoedClients = 0;
    for (size_t i = 0; i < concurrentClients.size(); ++i)
        echoedClients += connectionReplies[i].contains(connectionCanaries[i]) ? 1 : 0;
    if (!eightEchoed || echoedClients != SshLocalForwardPolicy::MaxConnections) {
        std::fprintf(stderr, "concurrent echoes=%d channelOpens=%d states/replies:",
                     echoedClients, openedForwardChannels);
        for (size_t i = 0; i < connectionReplies.size(); ++i)
            std::fprintf(stderr, " [%d/%d]", static_cast<int>(concurrentClients[i]->state()),
                         connectionReplies[i].size());
        std::fprintf(stderr, " errors:");
        for (const QString &message : forwardErrors)
            std::fprintf(stderr, " [%s]", qPrintable(message));
        std::fprintf(stderr, "\n");
    }
    expect(eightEchoed && echoedClients == SshLocalForwardPolicy::MaxConnections,
           "all eight permitted concurrent channels forward binary-safe canaries");

    QTcpSocket ninthClient;
    ninthClient.connectToHost(QHostAddress::LocalHost, localPort);
    waitUntil([&] {
        return ninthClient.state() == QAbstractSocket::ConnectedState
            || ninthClient.state() == QAbstractSocket::UnconnectedState;
    }, 2000);
    if (ninthClient.state() == QAbstractSocket::ConnectedState)
        ninthClient.write("NINTH_MUST_NOT_FORWARD\n");
    expect(waitUntil([&] {
        return std::any_of(forwardErrors.cbegin(), forwardErrors.cend(), [](const QString &message) {
            return message.contains(QStringLiteral("limit"));
        });
    }, 3000), "connection cap reports an over-limit client");
    waitUntil([&] { return ninthClient.state() == QAbstractSocket::UnconnectedState; }, 2000);
    expect(openedForwardChannels == SshLocalForwardPolicy::MaxConnections,
           "ninth client does not allocate a direct-tcpip channel");
    expect(session.localForwardRejectedConnections() > 0,
           "over-limit clients are included in the rejection counter");
    expect(ninthClient.bytesAvailable() == 0,
           "ninth client receives no forwarded echo");
    concurrentClients.front()->abort();
    QEventLoop freeSlotTick;
    QTimer freeSlotDelay;
    freeSlotDelay.setSingleShot(true);
    QObject::connect(&freeSlotDelay, &QTimer::timeout, &freeSlotTick, &QEventLoop::quit);
    freeSlotDelay.start(50);
    freeSlotTick.exec();
    QTcpSocket replacementClient;
    replacementClient.connectToHost(QHostAddress::LocalHost, localPort);
    expect(replacementClient.waitForConnected(2000), "replacement client reaches the listener");
    const QByteArray replacementCanary("REPLACEMENT_SLOT\n");
    replacementClient.write(replacementCanary);
    expect(waitUntil([&] { return replacementClient.bytesAvailable() >= replacementCanary.size(); }, 3000),
           "a closed client releases its concurrency slot");
    expect(replacementClient.readAll().contains(replacementCanary),
           "replacement slot carries bytes to the echo target");
    replacementClient.abort();
    for (auto &socket : concurrentClients) socket->abort();

    bool stopped = false;
    QObject::connect(&session, &SshSession::localForwardStopped, &session,
                     [&](quint64) { stopped = true; });
    session.stopLocalForward();
    const bool stopCompleted = waitUntil([&] { return stopped; }, 3000);
    if (!stopCompleted)
        std::fprintf(stderr, "stop timeout: state=%s hasForward=%d id=%llu\n",
            qPrintable(session.sessionState()), session.hasLocalForward() ? 1 : 0,
            static_cast<unsigned long long>(session.localForwardId()));
    expect(stopCompleted, "stop closes listener and channel");
    QTcpSocket afterStop;
    afterStop.connectToHost(QHostAddress::LocalHost, localPort);
    expect(!afterStop.waitForConnected(250), "stopped listener no longer accepts loopback");

    const quint16 refusedPort = unusedLoopbackPort();
    bool refusedReported = false;
    QString forwardError;
    QObject::connect(&session, &SshSession::localForwardError, &session,
        [&](quint64, const QString &message) {
            refusedReported = true;
            forwardError = message;
        });
    quint16 refusalLocalPort = 0;
    bool refusalForwardStarted = false;
    QObject::connect(&session, &SshSession::localForwardStarted, &session,
        [&](quint64, quint16 port) {
            refusalLocalPort = port;
            refusalForwardStarted = true;
        });
    expect(session.startLocalForward(0, QStringLiteral("127.0.0.1"), refusedPort),
           "refused-target forward starts local listener");
    expect(waitUntil([&] { return refusalForwardStarted; }, 3000),
           "refused-target local port reported");
    QTcpSocket refusedClient;
    refusedClient.connectToHost(QHostAddress::LocalHost, refusalLocalPort);
    expect(refusedClient.waitForConnected(2000), "client reaches forwarding listener before remote refusal");
    expect(waitUntil([&] { return refusedReported; }, 4000),
           "remote destination refusal is visible");
    expect(session.isConnected(), "remote destination refusal leaves SSH shell connected");
    expect(!forwardError.isEmpty(), "remote refusal carries a visible message");
    const QByteArray shellCommand("printf '\\nFORWARD_SHELL_OK\\n'\n");
    expect(session.sendBytes(shellCommand) == shellCommand.size(),
           "shell remains writable after forwarding refusal");
    QByteArray shellOutput;
    expect(waitUntil([&] {
        shellOutput += session.takeReceivedBytes(64 * 1024);
        return shellOutput.contains("FORWARD_SHELL_OK");
    }, 4000), "shell response remains routed through terminal channel");
    session.stopLocalForward();
    waitUntil([&] { return !session.hasLocalForward(); }, 2000);

    bool slowForwardStarted = false;
    quint16 slowLocalPort = 0;
    QObject::connect(&session, &SshSession::localForwardStarted, &session,
        [&](quint64, quint16 port) { slowLocalPort = port; slowForwardStarted = true; });
    expect(session.startLocalForward(0, QStringLiteral("127.0.0.1"), slowPeer.serverPort()),
           "slow-target forward starts");
    expect(waitUntil([&] { return slowForwardStarted; }, 3000), "slow-target port reported");
    QTcpSocket slowClient;
    slowClient.connectToHost(QHostAddress::LocalHost, slowLocalPort);
    expect(slowClient.waitForConnected(2000), "slow-target local client connected");
    const quint64 initialBackpressure = session.localForwardBackpressureEvents();
    const QByteArray bulk(8 * 1024 * 1024, 'B');
    expect(slowClient.write(bulk) == bulk.size(), "bulk payload queued toward slow peer");
    slowClient.waitForBytesWritten(3000);
    const int oneConnectionBound = SshLocalForwardPolicy::PerClientObservedQueueBytes;
    expect(waitUntil([&] {
        return session.localForwardBackpressureEvents() > initialBackpressure;
    }, 5000), "slow remote peer reaches forwarding backpressure");
    expect(session.localForwardBufferedBytes() <= oneConnectionBound,
           "forward staging and unacknowledged payload remain inside one-client queue bound");
    expect(session.localForwardBufferedBytesPeak()
               <= SshLocalForwardPolicy::MappingObservedQueueBytes,
           "observed forwarding queues remain below the mapping queue cap");
    expect(session.localForwardPendingConnectionsHighWater()
               <= SshLocalForwardPolicy::MaxPendingAcceptedSockets,
           "accepted descriptor queue high-water stays within its cap");
    slowClient.abort();

    session.disconnectSession();
    expect(waitUntil([&] { return session.sessionState() == QStringLiteral("Disconnected"); },
                     3000), "SSH teardown completes asynchronously");
    expect(!session.hasLocalForward(), "SSH disconnect retires the active forward mapping");
    QTcpSocket afterDisconnect;
    afterDisconnect.connectToHost(QHostAddress::LocalHost, slowLocalPort);
    expect(!afterDisconnect.waitForConnected(250),
           "SSH disconnect leaves no local forwarding listener");
    sshd.terminate();
    if (!sshd.waitForFinished(3000)) { sshd.kill(); sshd.waitForFinished(3000); }
    return failures == 0 ? 0 : 1;
}
