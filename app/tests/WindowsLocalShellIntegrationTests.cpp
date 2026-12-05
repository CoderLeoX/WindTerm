#include "../LocalShellSession.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <iostream>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

QByteArray takeAvailable(LocalShellSession &session)
{
    QByteArray result;
    while (session.bufferedReceiveBytes() > 0)
        result += session.takeReceivedBytes(64 * 1024);
    return result;
}

bool waitForOutput(LocalShellSession &session, QByteArray &captured,
                   const QByteArray &marker, int timeoutMs,
                   bool stopWhenDisconnected = false)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        captured += takeAvailable(session);
        if (captured.contains(marker))
            return true;
        if (stopWhenDisconnected
            && session.sessionState() != QStringLiteral("Connected")) {
            QCoreApplication::processEvents();
            captured += takeAvailable(session);
            return captured.contains(marker);
        }
        QThread::msleep(5);
    }
    QCoreApplication::processEvents();
    captured += takeAvailable(session);
    const bool found = captured.contains(marker);
    if (!found) {
        std::cerr << "Timed out after " << timeoutMs << "ms waiting for marker "
                  << marker.constData() << "; captured " << captured.size() << " bytes:\n";
        std::cerr.write(captured.constData(), captured.size());
        std::cerr << "\nConPTY diagnostics: "
                  << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
    }
    return found;
}

bool waitForState(LocalShellSession &session, const QString &state, int timeoutMs)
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
    const bool reached = session.sessionState() == state;
    if (!reached) {
        std::cerr << "Timed out waiting for state " << state.toLocal8Bit().constData()
                  << "; actual=" << session.sessionState().toLocal8Bit().constData()
                  << "; " << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
    }
    return reached;
}

bool waitForInitialPrompt(LocalShellSession &session, QByteArray &captured,
                          const char *shell, int timeoutMs)
{
    if (waitForOutput(session, captured, ">", timeoutMs, true))
        return true;
    std::cerr << shell << " did not emit a shell prompt before input; session state: "
              << session.sessionState().toLocal8Bit().constData()
              << ", pending TX bytes: " << session.pendingWriteBytes()
              << ", TX accepted by worker: " << session.txBytesAccepted()
              << ", TX bytes written to ConPTY pipe: " << session.txBytesWritten()
              << "; " << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
    return false;
}

void printPromptFailureCapture(const char *shell, const QByteArray &captured,
                               bool closeDrainComplete, const QString &diagnostics)
{
    std::cerr << shell << " final prompt-failure capture after close/drain wait ("
              << (closeDrainComplete ? "drain-complete" : "drain-incomplete") << "): "
              << captured.size() << " bytes:\n";
    std::cerr.write(captured.constData(), captured.size());
    std::cerr << "\nFinal ConPTY diagnostics: "
              << diagnostics.toLocal8Bit().constData() << '\n';
}

bool waitForInputPipeWrite(LocalShellSession &session, qint64 expectedTotal,
                           const char *shell, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        if (session.txBytesAccepted() >= expectedTotal
            && session.txBytesWritten() >= expectedTotal)
            return true;
        if (session.sessionState() != QStringLiteral("Connected"))
            break;
        QThread::msleep(5);
    }
    std::cerr << shell << " input-pipe write diagnostic: expected cumulative " << expectedTotal
              << " bytes, worker accepted " << session.txBytesAccepted()
              << ", WriteFile completed " << session.txBytesWritten() << ", pending "
              << session.pendingWriteBytes() << ", discarded " << session.txBytesDiscarded()
              << ", state " << session.sessionState().toLocal8Bit().constData()
              << "; " << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
    return session.txBytesAccepted() >= expectedTotal
        && session.txBytesWritten() >= expectedTotal;
}

bool waitForClosedAndDrain(LocalShellSession &session, QByteArray &captured,
                           int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        captured += takeAvailable(session);
        if (session.sessionState() == QStringLiteral("Disconnected")
            && session.rxSealed() && session.bufferedReceiveBytes() == 0)
            return true;
        QThread::msleep(5);
    }
    QCoreApplication::processEvents();
    captured += takeAvailable(session);
    return session.sessionState() == QStringLiteral("Disconnected")
        && session.rxSealed() && session.bufferedReceiveBytes() == 0;
}

quint32 parsePid(const QByteArray &captured, const QByteArray &marker)
{
    const int markerOffset = captured.indexOf(marker);
    if (markerOffset < 0)
        return 0;
    int cursor = markerOffset + marker.size();
    while (cursor < captured.size() && (captured.at(cursor) == ' ' || captured.at(cursor) == '='))
        ++cursor;
    quint64 value = 0;
    int digits = 0;
    while (cursor < captured.size() && captured.at(cursor) >= '0' && captured.at(cursor) <= '9') {
        value = value * 10 + static_cast<unsigned char>(captured.at(cursor) - '0');
        if (value > MAXDWORD)
            return 0;
        ++cursor;
        ++digits;
    }
    return digits > 0 ? static_cast<quint32>(value) : 0;
}

HANDLE openProcessForPid(quint32 pid)
{
    if (!pid)
        return nullptr;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 2000) {
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (process)
            return process;
        QThread::msleep(10);
    }
    return nullptr;
}

void checkProcessExited(HANDLE process, const char *message)
{
    if (!process) {
        expect(false, message);
        return;
    }
    expect(WaitForSingleObject(process, 5000) == WAIT_OBJECT_0, message);
    CloseHandle(process);
}

void reportSessionErrors(LocalShellSession &session, const QString &shell)
{
    QObject::connect(&session, &ByteSession::stateChanged, &session,
                     [shell](const QString &state) {
        std::cerr << "Local shell state (" << shell.toLocal8Bit().constData() << "): "
                  << state.toLocal8Bit().constData() << '\n';
    });
    QObject::connect(&session, &ByteSession::errorOccurred, &session,
                     [shell, &session](const QString &message) {
        std::cerr << "Local shell error (" << shell.toLocal8Bit().constData() << "): "
                  << message.toLocal8Bit().constData() << "; "
                  << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
    });
}

void testPowerShellCore(const QTemporaryDir &cwd)
{
    LocalShellSession session;
    reportSessionErrors(session, QStringLiteral("pwsh"));
    QByteArray output;
    expect(session.start(QStringLiteral("pwsh"), cwd.path(), 80, 24),
           "pwsh session request is accepted");
    if (!waitForState(session, QStringLiteral("Connected"), 5000)) {
        std::cerr << "pwsh state at startup timeout: "
                  << session.sessionState().toLocal8Bit().constData() << "; "
                  << session.windowsDiagnostics().toLocal8Bit().constData() << '\n';
        expect(false, "pwsh reaches Connected within 5 seconds");
        session.disconnectSession();
        waitForClosedAndDrain(session, output, 15000);
        session.shutdown();
        return;
    }
    if (!waitForInitialPrompt(session, output, "pwsh", 10000)) {
        expect(false, "pwsh emits its initial prompt before commands are sent");
        session.disconnectSession();
        const bool closeDrainComplete = waitForClosedAndDrain(session, output, 15000);
        printPromptFailureCapture("pwsh", output, closeDrainComplete,
                                  session.windowsDiagnostics());
        session.shutdown();
        return;
    }

    const QByteArray cwdCommand =
        "Write-Output ('__WT_' + 'CWD__=' + (Get-Location).Path); "
        "Write-Output ('__WT_' + 'TERM__=' + $env:TERM); "
        "Write-Output ('__WT_' + 'PID__=' + $PID)\r";
    expect(session.sendBytes(cwdCommand) == cwdCommand.size(), "pwsh input is accepted");
    const qint64 cwdTotal = cwdCommand.size();
    expect(waitForInputPipeWrite(session, cwdTotal, "pwsh"),
           "pwsh command bytes are written to the ConPTY input pipe");
    expect(waitForOutput(session, output, "__WT_PID__=", 5000),
           "pwsh returns cwd, TERM and PID output");
    QByteArray expectedCwd = QDir::toNativeSeparators(cwd.path()).toUtf8();
    expect(output.contains(QByteArray("__WT_CWD__=") + expectedCwd),
           "pwsh starts in the requested working directory");
    expect(output.contains("__WT_TERM__=dumb"), "pwsh receives TERM=dumb");

    expect(session.resize(97, 31), "pwsh resize request is queued");
    const QByteArray resizeCommand =
        "Write-Output ('__WT_' + 'SIZE__=' + $Host.UI.RawUI.WindowSize.Width + ',' + "
        "$Host.UI.RawUI.WindowSize.Height)\r";
    expect(session.sendBytes(resizeCommand) == resizeCommand.size(), "pwsh resize probe is accepted");
    const qint64 resizeTotal = cwdTotal + resizeCommand.size();
    expect(waitForInputPipeWrite(session, resizeTotal, "pwsh"),
           "pwsh resize probe bytes are written to the ConPTY input pipe");
    expect(waitForOutput(session, output, "__WT_SIZE__=", 5000),
           "pwsh returns a terminal size after resize");
    expect(output.contains("__WT_SIZE__=97,31"), "ConPTY resize reaches pwsh as 97x31");

    const QByteArray childCommand =
        "$c = Start-Process -FilePath $env:ComSpec "
        "-ArgumentList @('/c','ping -t 127.0.0.1 > nul') -PassThru; "
        "Write-Output ('__WT_CHILD_' + 'PID__=' + $c.Id)\r";
    expect(session.sendBytes(childCommand) == childCommand.size(), "pwsh descendant command is accepted");
    const qint64 childTotal = resizeTotal + childCommand.size();
    expect(waitForInputPipeWrite(session, childTotal, "pwsh"),
           "pwsh descendant command bytes are written to the ConPTY input pipe");
    expect(waitForOutput(session, output, "__WT_CHILD_PID__=", 5000),
           "pwsh reports a child process in its Job tree");
    const quint32 shellPid = parsePid(output, "__WT_PID__=");
    const quint32 childPid = parsePid(output, "__WT_CHILD_PID__=");
    expect(shellPid != 0, "pwsh reports a parseable process ID");
    expect(childPid != 0, "pwsh reports a parseable descendant process ID");
    HANDLE shellProcess = openProcessForPid(shellPid);
    HANDLE childProcess = openProcessForPid(childPid);
    expect(shellProcess != nullptr, "test opens pwsh process wait handle");
    expect(childProcess != nullptr, "test opens child process wait handle");

    const QByteArray tailCommand =
        "Write-Output ('__WT_CLOSE_' + 'TAIL__'); Start-Sleep -Seconds 60\r";
    expect(session.sendBytes(tailCommand) == tailCommand.size(), "pwsh close-tail command is accepted");
    const qint64 tailTotal = childTotal + tailCommand.size();
    expect(waitForInputPipeWrite(session, tailTotal, "pwsh"),
           "pwsh close-tail bytes are written to the ConPTY input pipe");
    expect(waitForOutput(session, output, "__WT_CLOSE_TAIL__", 5000),
           "final output marker reaches the receive queue before close");
    session.disconnectSession();
    expect(waitForClosedAndDrain(session, output, 15000),
           "pwsh close reaches Disconnected and the receive queue drains");
    expect(output.contains("__WT_CLOSE_TAIL__"), "close retains the final ConPTY output marker");
    expect(!session.incompleteRx(), "pwsh close completes without truncated receive output");
    expect(session.bufferedReceiveBytes() == 0, "pwsh receive queue is empty after close");
    checkProcessExited(shellProcess, "pwsh process exits after close");
    checkProcessExited(childProcess, "pwsh Job descendant exits after close");
    session.shutdown();
}

void testCmd(const QTemporaryDir &cwd)
{
    LocalShellSession session;
    reportSessionErrors(session, QStringLiteral("cmd.exe"));
    QByteArray output;
    expect(session.start(QStringLiteral("cmd"), cwd.path(), 80, 24),
           "cmd.exe session request is accepted");
    expect(waitForState(session, QStringLiteral("Connected"), 5000),
           "cmd.exe reaches Connected within 5 seconds");
    if (session.isConnected()) {
        if (!waitForInitialPrompt(session, output, "cmd.exe", 10000)) {
            expect(false, "cmd.exe emits its initial prompt before commands are sent");
            session.disconnectSession();
            const bool closeDrainComplete = waitForClosedAndDrain(session, output, 15000);
            printPromptFailureCapture("cmd.exe", output, closeDrainComplete,
                                      session.windowsDiagnostics());
            session.shutdown();
            return;
        }
        const QByteArray variables =
            "set \"WTMARK=__WT_CMD_\" & set \"WTCWD=CWD__=\" & "
            "set \"WTTERM=TERM__=\" & set \"WTSETUP=SETUP_DONE\"\r";
        expect(session.sendBytes(variables) == variables.size(), "cmd.exe marker setup is accepted");
        qint64 expectedWritten = variables.size();
        expect(waitForInputPipeWrite(session, expectedWritten, "cmd.exe"),
               "cmd.exe setup bytes are written to the ConPTY input pipe");
        const QByteArray setupProbe = "echo __WT_%WTSETUP%__\r";
        expect(session.sendBytes(setupProbe) == setupProbe.size(), "cmd.exe setup probe is accepted");
        expectedWritten += setupProbe.size();
        expect(waitForInputPipeWrite(session, expectedWritten, "cmd.exe"),
               "cmd.exe setup probe bytes are written to the ConPTY input pipe");
        expect(waitForOutput(session, output, "__WT_SETUP_DONE__", 5000),
               "cmd.exe marker variables are set before cwd/TERM probes");
        const QByteArray command = "echo %WTMARK%%WTCWD%%CD% & echo %WTMARK%%WTTERM%%TERM%\r";
        expect(session.sendBytes(command) == command.size(), "cmd.exe input is accepted");
        expectedWritten += command.size();
        expect(waitForInputPipeWrite(session, expectedWritten, "cmd.exe"),
               "cmd.exe probe bytes are written to the ConPTY input pipe");
        expect(waitForOutput(session, output, "__WT_CMD_TERM__=", 5000),
               "cmd.exe returns cwd and TERM output");
        const QByteArray cwdMarker = QByteArray("__WT_CMD_CWD__=")
            + QDir::toNativeSeparators(cwd.path()).toUtf8();
        expect(output.contains(cwdMarker), "cmd.exe starts in the requested working directory");
        expect(output.contains("__WT_CMD_TERM__=dumb"), "cmd.exe receives TERM=dumb");
    }
    session.disconnectSession();
    expect(waitForClosedAndDrain(session, output, 15000),
           "cmd.exe close reaches Disconnected and drains output");
    session.shutdown();
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir pwshCwd;
    QTemporaryDir cmdCwd;
    expect(pwshCwd.isValid(), "pwsh temporary working directory exists");
    expect(cmdCwd.isValid(), "cmd.exe temporary working directory exists");

    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    const bool onGitHubRunner = qEnvironmentVariable("GITHUB_ACTIONS") == QStringLiteral("true");
    if (pwsh.isEmpty()) {
        if (onGitHubRunner) {
            expect(false, "pwsh.exe is installed on the required Windows CI runner");
        } else {
            std::cout << "SKIP: pwsh.exe is unavailable outside the required CI runner.\n";
        }
    } else {
        testPowerShellCore(pwshCwd);
    }
    testCmd(cmdCwd);

    if (failures != 0)
        return 1;
    std::cout << "Windows ConPTY shell integration vectors passed.\n";
    return 0;
}
