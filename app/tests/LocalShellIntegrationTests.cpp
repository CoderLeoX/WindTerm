#include "../LocalShellSession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>

namespace {
int failures = 0;
void expect(bool value, const char *label)
{
    if (!value) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
}

bool waitFor(LocalShellSession &session, QByteArray &captured,
             const QByteArray &needle, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        captured += session.takeReceivedBytes(64 * 1024);
        if (captured.contains(needle))
            return true;
        QThread::msleep(5);
    }
    QCoreApplication::processEvents();
    captured += session.takeReceivedBytes(1024 * 1024);
    return captured.contains(needle);
}

bool waitState(LocalShellSession &session, const QString &state, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        if (session.sessionState() == state)
            return true;
        QThread::msleep(5);
    }
    QCoreApplication::processEvents();
    return session.sessionState() == state;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir cwd;
    expect(cwd.isValid(), "temporary working directory exists");
    LocalShellSession session;
    QByteArray output;
    expect(session.start(QStringLiteral("bash"), cwd.path(), 80, 24), "queue cancel-before-open session");
    session.disconnectSession();
    expect(waitState(session, QStringLiteral("Cancelled"), 3000),
           "cancellation token survives a queued open generation");
    expect(session.start(QStringLiteral("not-a-shell"), cwd.path(), 80, 24), "queue invalid shell request");
    expect(waitState(session, QStringLiteral("Error"), 3000), "unknown shell fails without fallback");
    expect(session.start(QStringLiteral("bash"), cwd.path(), 80, 24), "start selected bash shell");
    expect(waitState(session, QStringLiteral("Connected"), 5000), "shell reaches connected state");
    session.sendBytes(QByteArray("stty -echo\n"));
    QThread::msleep(100);
    session.sendBytes(QByteArray("printf '__CWD_TERM__:%s:%s\\n' \"$PWD\" \"$TERM\"; stty size\n"));
    expect(waitFor(session, output, QByteArray("__CWD_TERM__:") + cwd.path().toUtf8() + ":dumb", 5000),
           "shell inherits selected cwd and TERM=dumb");

    session.resize(97, 31);
    QThread::msleep(50);
    session.sendBytes(QByteArray("stty size; printf '__RESIZE_DONE__\\n'\n"));
    expect(waitFor(session, output, QByteArray("31 97"), 5000), "PTY resize reaches shell dimensions");

    session.sendBytes(QByteArray("sleep 20\n"));
    QThread::msleep(150);
    session.sendBytes(QByteArray(1, '\003'));
    QThread::msleep(150);
    session.sendBytes(QByteArray("printf '__CTRL_C_RECOVERED__\\n'\n"));
    expect(waitFor(session, output, "__CTRL_C_RECOVERED__", 5000), "Ctrl-C returns control to shell");

    output.clear();
    session.sendBytes(QByteArray("head -c 1200000 /dev/zero | tr '\\000' x; printf '\\n__RX_BURST_DONE__\\n'\n"));
    QElapsedTimer overflowTimer;
    overflowTimer.start();
    while (overflowTimer.elapsed() < 5000 && session.receivedBytesDropped() == 0) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    expect(session.receivedBytesDropped() > 0, "worker counts overflow before the consumer drains");
    expect(waitFor(session, output, "__RX_BURST_DONE__", 15000), "large PTY output completes while UI drains");

    output.clear();
    QElapsedTimer quietTimer;
    quietTimer.start();
    while (quietTimer.elapsed() < 150) {
        QCoreApplication::processEvents();
        session.takeReceivedBytes(64 * 1024);
        QThread::msleep(5);
    }
    session.sendBytes(QByteArray("printf '__FINAL_RX_MARKER__\\n'; sleep 20\n"));
    QElapsedTimer finalOutputTimer;
    finalOutputTimer.start();
    while (finalOutputTimer.elapsed() < 5000 && session.bufferedReceiveBytes() == 0) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    expect(session.bufferedReceiveBytes() > 0, "final output reaches the queue before disconnect");
    QThread::msleep(75);
    session.disconnectSession();
    expect(waitState(session, QStringLiteral("Disconnected"), 6000), "foreground child and shell are reaped on close");
    output += session.takeReceivedBytes(1024 * 1024);
    expect(output.contains("__FINAL_RX_MARKER__"), "closing generation preserves final RX through drain");
    expect(session.bufferedReceiveBytes() == 0, "final receive queue is fully drained");
    session.shutdown();

    if (failures != 0)
        return 1;
    std::cout << "Local shell PTY integration vectors passed.\n";
    return 0;
}
