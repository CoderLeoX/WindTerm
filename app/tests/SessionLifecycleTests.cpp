#include "../RawTcpSession.h"
#include "../RawTcpWorker.h"
#include "../ReceiveDrainGate.h"
#include "../GenerationSealNotifier.h"
#include "../SerialSession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include <functional>
#include <iostream>

class RawTcpWorkerTestAccess final
{
public:
    static void appendReceivedBytes(RawTcpWorker &worker, const QByteArray &bytes)
    {
        worker.appendReceivedBytes(bytes);
    }
};

namespace {
int failures = 0;

void expect(bool value, const char *label)
{
    if (!value) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
}

bool waitFor(const std::function<bool()> &predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        if (predicate())
            return true;
        QThread::msleep(2);
    }
    QCoreApplication::processEvents();
    return predicate();
}

void testDrainGate()
{
    ReceiveDrainGate gate;
    gate.begin(1);
    expect(!gate.finish(1, 0), "temporary empty queue cannot finish before seal");
    expect(gate.seal(1, false), "active generation seals once");
    expect(!gate.seal(1, true), "duplicate seal does not mutate retired metadata");
    expect(!gate.finish(1, 3), "sealed queue must drain before finish");
    expect(gate.finish(1, 0), "sealed and drained generation finishes");
    expect(!gate.finish(1, 0), "finish is exactly once");
    gate.begin(2);
    expect(!gate.seal(1, true), "late old-generation seal is ignored");
    expect(!gate.isSealed() && !gate.finish(2, 0), "old generation cannot finish the next one");
}

void testSshCloseSealRequestHandoff()
{
    GenerationSealNotifier notifier;
    for (quint64 requestId = 41; requestId < 141; requestId += 2) {
        expect(notifier.shouldNotify(requestId, false),
               "cancelled SSH opening generation emits its seal");
        expect(!notifier.shouldNotify(requestId, false),
               "duplicate seal for the same SSH request is suppressed");
        expect(notifier.shouldNotify(requestId + 1, false),
               "new SSH close request receives a seal after the cancelled ID");
        expect(!notifier.shouldNotify(requestId + 1, false),
               "SSH close-generation seal is emitted once");
    }

    ReceiveDrainGate gate;
    gate.begin(8);
    expect(gate.seal(8, false), "SSH close-generation seal advances the UI drain gate");
    expect(gate.finish(8, 0), "SSH close can finish after the sealed queue is drained");
}

void testSerialWorkerThreadAffinity()
{
    SerialSession session;
    expect(session.ioWorkerAffinityValid(),
           "SerialPortWorker is parentless and moved to the dedicated I/O thread");
    bool shutdownFinished = false;
    QObject::connect(&session, &ByteSession::shutdownFinished, &session,
                     [&] { shutdownFinished = true; });
    session.shutdownAsync();
    expect(waitFor([&] { return shutdownFinished; }, 3000),
           "serial worker and payload logger complete asynchronous shutdown");
}

void testRawTcpLateRxAfterSeal()
{
    RawTcpWorker worker;
    worker.initialize();
    bool incompleteSealObserved = false;
    QObject::connect(&worker, &RawTcpWorker::receiveSealed, &worker,
                     [&](quint64, bool incomplete) { incompleteSealObserved |= incomplete; });
    worker.connectToHost(QString(), 23, 1000, 9);
    expect(worker.rxSealed(), "invalid Raw TCP attempt creates a sealed generation");
    expect(!worker.incompleteRx(), "empty failed generation begins complete");

    RawTcpWorkerTestAccess::appendReceivedBytes(worker, QByteArray("late", 4));
    expect(worker.bufferedReceiveBytes() == 0, "late bytes after seal are never queued");
    expect(worker.receivedBytesDropped() == 4, "late byte count is recorded exactly");
    expect(worker.incompleteRx() && incompleteSealObserved,
           "late RX incompleteness is observable through the seal notification");
    worker.connectToHost(QString(), 23, 1000, 10);
    expect(worker.rxSealed(), "next Raw TCP generation also reaches a seal");
    expect(worker.receivedBytesDropped() == 4,
           "dropped-byte counter remains cumulative across generations");
    expect(!worker.incompleteRx(),
           "loss in the previous generation does not mark this empty generation incomplete");
    worker.shutdown();
}

void testRawTcpTailAndShutdown()
{
    QTcpServer listener;
    const bool listening = listener.listen(QHostAddress::LocalHost, 0);
    if (!listening)
        std::cerr << "loopback listen error: " << listener.errorString().toStdString() << '\n';
    expect(listening, "loopback listener starts");
    if (!listener.isListening())
        return;

    RawTcpSession session;
    QTcpSocket *peer = nullptr;
    bool connectedObserved = false;
    QObject::connect(&session, &ByteSession::stateChanged, &session,
                     [&](const QString &state) {
        if (state == QStringLiteral("Connected"))
            connectedObserved = true;
    });
    QObject::connect(&listener, &QTcpServer::newConnection, &listener, [&] {
        peer = listener.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::connected, peer, [] {});
        peer->write("tail-before-eof");
        peer->disconnectFromHost();
    });
    expect(session.connectToHost(QStringLiteral("127.0.0.1"), listener.serverPort(), 3000),
           "Raw TCP connect request queues");
    expect(waitFor([&] { return connectedObserved && session.rxSealed(); }, 3000),
           "Raw TCP connected state is observed before orderly close seals RX");
    expect(connectedObserved, "loopback vector observed the connected phase");
    if (connectedObserved) {
        const int queuedBeforeDrain = session.bufferedReceiveBytes();
        expect(queuedBeforeDrain >= 15, "tail bytes remain queued at seal");
        const QByteArray tail = session.takeReceivedBytes(1024);
        expect(tail == QByteArray("tail-before-eof"), "loopback tail arrives byte-for-byte");
        expect(session.bufferedReceiveBytes() == 0, "tail drain reaches zero");
        const qint64 stableDropped = session.receivedBytesDropped();
        QThread::msleep(20);
        QCoreApplication::processEvents();
        expect(session.rxSealed() && session.bufferedReceiveBytes() == 0
                   && session.receivedBytesDropped() == stableDropped,
               "old socket cannot append after receive seal");
    }
    bool shutdownCompleted = false;
    QObject::connect(&session, &ByteSession::shutdownFinished, &session,
                     [&] { shutdownCompleted = true; });
    session.shutdownAsync();
    expect(waitFor([&] { return shutdownCompleted; }, 3000),
           "facade remains alive until asynchronous worker shutdown completes");
    if (peer)
        peer->deleteLater();

    RawTcpSession cancelled;
    expect(cancelled.connectToHost(QStringLiteral("127.0.0.1"), listener.serverPort(), 3000),
           "cancel-before-connect request queues");
    cancelled.disconnectSession();
    expect(waitFor([&] { return cancelled.rxSealed(); }, 3000),
           "cancel-before-connect seals its empty generation");
    expect(cancelled.bufferedReceiveBytes() == 0,
           "cancel-before-connect leaves no receive bytes");
    bool cancelShutdown = false;
    QObject::connect(&cancelled, &ByteSession::shutdownFinished, &cancelled,
                     [&] { cancelShutdown = true; });
    cancelled.shutdownAsync();
    expect(waitFor([&] { return cancelShutdown; }, 3000),
           "cancelled facade worker shuts down asynchronously");
}

void testRawTcpErrorAndTimeoutPaths()
{
    RawTcpWorker worker;
    worker.initialize();
    bool sealed = false;
    bool timedOut = false;
    QObject::connect(&worker, &RawTcpWorker::receiveSealed, &worker,
                     [&](quint64, bool) { sealed = true; });
    QObject::connect(&worker, &RawTcpWorker::errorOccurred, &worker,
                     [&](quint64, const QString &message) {
        timedOut = message.contains(QStringLiteral("timed out"));
    });
    worker.connectToHost(QString(), 23, 1000, 1);
    expect(sealed && worker.rxSealed(), "invalid connect error seals without waiting for EOF");
    worker.shutdown();

    QTcpServer listener;
    expect(listener.listen(QHostAddress::LocalHost, 0), "timeout vector listener starts");
    if (!listener.isListening())
        return;
    RawTcpWorker timeoutWorker;
    timeoutWorker.initialize();
    bool timeoutSealed = false;
    QObject::connect(&timeoutWorker, &RawTcpWorker::receiveSealed, &timeoutWorker,
                     [&](quint64, bool) { timeoutSealed = true; });
    QObject::connect(&timeoutWorker, &RawTcpWorker::errorOccurred, &timeoutWorker,
                     [&](quint64, const QString &message) {
        timedOut = message.contains(QStringLiteral("timed out"));
    });
    timeoutWorker.connectToHost(QStringLiteral("127.0.0.1"), listener.serverPort(), 1000, 2);
    expect(QMetaObject::invokeMethod(&timeoutWorker, "handleConnectTimeout", Qt::DirectConnection),
           "connect deadline handler is reachable through its production slot");
    expect(timeoutSealed && timeoutWorker.rxSealed(), "connect timeout seals generation");
    expect(timedOut, "connect timeout emits actionable timeout error");
    timeoutWorker.shutdown();
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testDrainGate();
    testSshCloseSealRequestHandoff();
    testSerialWorkerThreadAffinity();
    testRawTcpLateRxAfterSeal();
    testRawTcpTailAndShutdown();
    testRawTcpErrorAndTimeoutPaths();
    return failures == 0 ? 0 : 1;
}
