#include "LocalShellWorker.h"
#include "EnvironmentVariableNames.h"
#include "NativeHandleTransfer.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QSocketNotifier>
#include <QMutexLocker>
#include <QStringList>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <vector>
#include <thread>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <limits>
#include <string>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#ifdef Q_OS_MACOS
#include <util.h>
#else
#include <pty.h>
#endif
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <processthreadsapi.h>
#include <jobapi2.h>
#include <consoleapi3.h>
#endif

namespace {
QByteArray executableForShell(const QString &shell)
{
#ifdef Q_OS_WIN
    QString command;
    if (shell == QStringLiteral("cmd")) command = QStringLiteral("cmd.exe");
    else if (shell == QStringLiteral("powershell")) command = QStringLiteral("powershell.exe");
    else if (shell == QStringLiteral("pwsh")) command = QStringLiteral("pwsh.exe");
#else
    QString command;
    if (shell == QStringLiteral("bash")) command = QStringLiteral("bash");
    else if (shell == QStringLiteral("zsh")) command = QStringLiteral("zsh");
    else if (shell == QStringLiteral("pwsh")) command = QStringLiteral("pwsh");
#endif
    if (command.isEmpty())
        return {};
    return QStandardPaths::findExecutable(command).toUtf8();
}

#ifdef Q_OS_WIN
struct ConPtyApi {
    using CreateFn = HRESULT (WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
    using ResizeFn = HRESULT (WINAPI *)(HPCON, COORD);
    using CloseFn = void (WINAPI *)(HPCON);
    CreateFn create = nullptr;
    ResizeFn resize = nullptr;
    CloseFn close = nullptr;
};

const ConPtyApi &conPtyApi()
{
    static const ConPtyApi api = [] {
        ConPtyApi value;
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        if (kernel) {
            value.create = reinterpret_cast<ConPtyApi::CreateFn>(GetProcAddress(kernel, "CreatePseudoConsole"));
            value.resize = reinterpret_cast<ConPtyApi::ResizeFn>(GetProcAddress(kernel, "ResizePseudoConsole"));
            value.close = reinterpret_cast<ConPtyApi::CloseFn>(GetProcAddress(kernel, "ClosePseudoConsole"));
        }
        return value;
    }();
    return api;
}

QString windowsExecutableForShell(const QString &shell)
{
    if (shell == QStringLiteral("cmd")) return QStringLiteral("cmd.exe");
    if (shell == QStringLiteral("powershell")) return QStringLiteral("powershell.exe");
    if (shell == QStringLiteral("pwsh")) return QStringLiteral("pwsh.exe");
    return {};
}

QString quoteWindowsArgument(const QString &value)
{
    QString result = QStringLiteral("\"");
    int slashes = 0;
    for (QChar ch : value) {
        if (ch == QLatin1Char('\\')) {
            ++slashes;
        } else if (ch == QLatin1Char('\"')) {
            result += QString(slashes * 2 + 1, QLatin1Char('\\'));
            result += ch;
            slashes = 0;
        } else {
            result += QString(slashes, QLatin1Char('\\'));
            slashes = 0;
            result += ch;
        }
    }
    result += QString(slashes * 2, QLatin1Char('\\'));
    result += QLatin1Char('\"');
    return result;
}

QString windowsError(DWORD error)
{
    return QStringLiteral("Windows error %1").arg(error);
}

void closeNativeHandle(HANDLE &handle)
{
    if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
}

bool validNativeHandle(HANDLE handle)
{
    return handle != nullptr && handle != INVALID_HANDLE_VALUE;
}

QString nativeHandleType(HANDLE handle)
{
    if (handle == nullptr)
        return QStringLiteral("null");
    if (handle == INVALID_HANDLE_VALUE)
        return QStringLiteral("invalid");
    switch (GetFileType(handle)) {
    case FILE_TYPE_CHAR: return QStringLiteral("char");
    case FILE_TYPE_PIPE: return QStringLiteral("pipe");
    case FILE_TYPE_DISK: return QStringLiteral("disk");
    default: return QStringLiteral("unknown");
    }
}

QString consoleModeResult(HANDLE handle)
{
    if (!validNativeHandle(handle))
        return QStringLiteral("unavailable");
    DWORD mode = 0;
    return GetConsoleMode(handle, &mode)
        ? QStringLiteral("yes") : QStringLiteral("no");
}

QString currentThreadImpersonationToken()
{
    HANDLE token = nullptr;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) {
        CloseHandle(token);
        return QStringLiteral("present");
    }
    return GetLastError() == ERROR_NO_TOKEN
        ? QStringLiteral("none") : QStringLiteral("unavailable");
}

struct EnvironmentBlockAudit {
    bool doubleNulTerminated = false;
    bool utf16Valid = false;
    bool entriesParsed = false;
    bool mapMatches = false;
    size_t expectedEntries = 0;
    size_t parsedEntries = 0;

    bool passed() const
    {
        return doubleNulTerminated && utf16Valid && entriesParsed && mapMatches;
    }
};

bool validUtf16CodeUnits(const wchar_t *data, size_t length)
{
    static_assert(sizeof(wchar_t) == 2, "Windows environment blocks use UTF-16 code units");
    for (size_t i = 0; i < length; ++i) {
        const unsigned int codeUnit = static_cast<unsigned int>(data[i]);
        if (codeUnit >= 0xd800 && codeUnit <= 0xdbff) {
            if (i + 1 >= length)
                return false;
            const unsigned int low = static_cast<unsigned int>(data[i + 1]);
            if (low < 0xdc00 || low > 0xdfff)
                return false;
            ++i;
        } else if (codeUnit >= 0xdc00 && codeUnit <= 0xdfff) {
            return false;
        }
    }
    return true;
}

EnvironmentBlockAudit auditWindowsEnvironmentBlock(
    const std::vector<wchar_t> &block, const QProcessEnvironment &environment)
{
    EnvironmentBlockAudit audit;
    const QStringList keys = environment.keys();
    audit.expectedEntries = static_cast<size_t>(keys.size());

    QMap<QString, QString> expected;
    bool expectedMapValid = true;
    for (const QString &key : keys) {
        const QString normalizedName = key.toUpper();
        if (key.isEmpty() || expected.contains(normalizedName)) {
            expectedMapValid = false;
            continue;
        }
        expected.insert(normalizedName, environment.value(key));
    }

    if (block.size() < 2)
        return audit;
    audit.doubleNulTerminated = block[block.size() - 1] == L'\0'
        && block[block.size() - 2] == L'\0';
    if (!audit.doubleNulTerminated)
        return audit;
    audit.utf16Valid = true;

    QMap<QString, QString> parsed;
    bool parsedMapValid = true;
    size_t offset = 0;
    const size_t dataLimit = block.size() - 1;
    if (block.size() == 2 && block[0] == L'\0') {
        audit.entriesParsed = true;
    } else {
        while (offset < dataLimit) {
            size_t end = offset;
            while (end < dataLimit && block[end] != L'\0')
                ++end;
            if (end == offset || end == dataLimit) {
                parsedMapValid = false;
                break;
            }
            const size_t length = end - offset;
            if (!validUtf16CodeUnits(block.data() + offset, length)) {
                audit.utf16Valid = false;
                parsedMapValid = false;
                break;
            }
            if (length > static_cast<size_t>(std::numeric_limits<int>::max())) {
                parsedMapValid = false;
                break;
            }
            const QString entry = QString::fromWCharArray(
                block.data() + offset, static_cast<int>(length));
            const int delimiter = entry.startsWith(QLatin1Char('='))
                ? entry.indexOf(QLatin1Char('='), 1)
                : entry.indexOf(QLatin1Char('='));
            if (delimiter <= 0) {
                parsedMapValid = false;
                break;
            }
            const QString normalizedName = entry.left(delimiter).toUpper();
            if (parsed.contains(normalizedName)) {
                parsedMapValid = false;
                break;
            }
            parsed.insert(normalizedName, entry.mid(delimiter + 1));
            ++audit.parsedEntries;
            offset = end + 1;
        }
        audit.entriesParsed = parsedMapValid && offset == dataLimit;
    }

    audit.mapMatches = audit.entriesParsed && expectedMapValid
        && audit.expectedEntries == audit.parsedEntries && expected == parsed;
    return audit;
}
#endif
}

#ifdef Q_OS_WIN
struct LocalShellWorker::WindowsBackend {
    quint64 generation = 0;
    const std::chrono::steady_clock::time_point startupStarted = std::chrono::steady_clock::now();
    // Detached pumps retain this shared counter without dereferencing the worker.
    std::shared_ptr<std::atomic<qint64>> rxDroppedTotal;
    std::mutex mutex;
    std::condition_variable cv;
    QByteArray rx;
    QByteArray tx;
    qint64 rxDropped = 0;
    qint64 txDiscarded = 0;
    std::atomic<qint64> txAccepted{0};
    std::atomic<qint64> txWritten{0};
    HANDLE inputWrite = INVALID_HANDLE_VALUE;
    HANDLE outputRead = INVALID_HANDLE_VALUE;
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    HANDLE job = nullptr;
    HPCON pseudoConsole = nullptr;
    std::thread inputPump;
    std::thread outputPump;
    std::atomic<bool> stopInput{false};
    std::atomic<bool> closeReturned{false};
    std::atomic<bool> outputEof{false};
    std::atomic<bool> inputDone{false};
    std::atomic<bool> closeStarted{false};
    std::atomic<bool> processExited{false};
    std::atomic<bool> processExitStageRecorded{false};
    std::atomic<bool> terminateSent{false};
    std::atomic<bool> inputFailed{false};
    std::atomic<bool> outputFailed{false};
    std::atomic<DWORD> inputWriteError{ERROR_SUCCESS};
    std::atomic<DWORD> outputReadError{ERROR_SUCCESS};
    std::atomic<DWORD> processExitCode{STILL_ACTIVE};
    bool rxSealed = false;
    bool ioErrorReported = false;
    bool failedClose = false;
    bool complete = false;
    QString closeTrigger;
    QStringList startupStages;
    qint64 closeElapsedMs = 0;
};

void LocalShellWorker::recordWindowsStage(
    const std::shared_ptr<WindowsBackend> &backend, const QString &stage)
{
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - backend->startupStarted).count();
    std::lock_guard<std::mutex> lock(backend->mutex);
    if (backend->startupStages.size() < 64)
        backend->startupStages.append(QStringLiteral("[+%1ms] %2").arg(elapsed).arg(stage));
}
#endif

LocalShellWorker::LocalShellWorker(QObject *parent) : QObject(parent)
{}

void LocalShellWorker::initialize()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_timer = new QTimer(this);
    m_timer->setInterval(10);
    connect(m_timer, &QTimer::timeout, this, &LocalShellWorker::processIo);
    m_timer->start();
}

void LocalShellWorker::markCancelled(quint64 generation)
{
    m_cancelledGeneration.store(generation, std::memory_order_release);
}

bool LocalShellWorker::enqueueWrite(quint64 generation, const QByteArray &bytes)
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend)
        return false;
    std::lock_guard<std::mutex> lock(backend->mutex);
    if (!writeGenerationAllowed(backend->generation, generation,
            m_writeOpen.load(std::memory_order_acquire),
            m_writeGeneration.load(std::memory_order_acquire))
        || bytes.size() > MaxTxBytes - backend->tx.size())
        return false;
    backend->tx.append(bytes);
    backend->txAccepted.fetch_add(bytes.size(), std::memory_order_relaxed);
    backend->cv.notify_one();
    return true;
#else
    QMutexLocker lock(&m_bufferMutex);
    if (!m_writeOpen.load(std::memory_order_acquire)
        || m_writeGeneration.load(std::memory_order_acquire) != generation
        || bytes.size() > MaxTxBytes - m_tx.size())
        return false;
    m_tx.append(bytes);
    return true;
#endif
}

qint64 LocalShellWorker::txBytesWritten() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    return backend ? backend->txWritten.load(std::memory_order_relaxed) : 0;
#else
    return 0;
#endif
}

qint64 LocalShellWorker::txBytesAccepted() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    return backend ? backend->txAccepted.load(std::memory_order_relaxed) : 0;
#else
    return 0;
#endif
}

QString LocalShellWorker::windowsDiagnostics() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend)
        return QStringLiteral("Windows backend unavailable");
    std::lock_guard<std::mutex> lock(backend->mutex);
    return QStringLiteral("trigger=%1; accepted=%2; WriteFile-completed=%3; pending=%4; discarded=%5; inputFailed=%6; outputFailed=%7; WriteFile-GetLastError=%8; ReadFile-GetLastError=%9; child-exit-code=%10; startup-stages=[%11]")
        .arg(backend->closeTrigger)
        .arg(backend->txAccepted.load(std::memory_order_relaxed))
        .arg(backend->txWritten.load(std::memory_order_relaxed))
        .arg(backend->tx.size())
        .arg(backend->txDiscarded)
        .arg(backend->inputFailed.load(std::memory_order_acquire) ? 1 : 0)
        .arg(backend->outputFailed.load(std::memory_order_acquire) ? 1 : 0)
        .arg(backend->inputWriteError.load(std::memory_order_acquire))
        .arg(backend->outputReadError.load(std::memory_order_acquire))
        .arg(backend->processExitCode.load(std::memory_order_acquire))
        .arg(backend->startupStages.join(QStringLiteral(" | ")));
#else
    return QStringLiteral("Windows diagnostics unavailable on this platform");
#endif
}

QByteArray LocalShellWorker::takeReceivedBytes(int maxBytes)
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend)
        return {};
    std::lock_guard<std::mutex> lock(backend->mutex);
    const int count = qMin(qMax(0, maxBytes), backend->rx.size());
    const QByteArray result = backend->rx.left(count);
    backend->rx.remove(0, count);
    return result;
#else
    QMutexLocker lock(&m_bufferMutex);
    const int count = qMin(qMax(0, maxBytes), m_rx.size());
    const QByteArray result = m_rx.left(count);
    m_rx.remove(0, count);
    return result;
#endif
}

int LocalShellWorker::bufferedReceiveBytes() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend) return 0;
    std::lock_guard<std::mutex> lock(backend->mutex);
    return backend->rx.size();
#else
    QMutexLocker lock(&m_bufferMutex);
    return m_rx.size();
#endif
}

qint64 LocalShellWorker::receivedBytesDropped() const
{
    return m_rxDroppedTotal->load(std::memory_order_relaxed);
}

qint64 LocalShellWorker::txBytesDiscarded() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend) return 0;
    std::lock_guard<std::mutex> lock(backend->mutex);
    return backend->txDiscarded;
#else
    QMutexLocker lock(&m_bufferMutex);
    return m_txDiscarded;
#endif
}

qsizetype LocalShellWorker::pendingWriteBytes() const
{
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (!backend) return 0;
    std::lock_guard<std::mutex> lock(backend->mutex);
    return backend->tx.size();
#else
    QMutexLocker lock(&m_bufferMutex);
    return m_tx.size();
#endif
}

void LocalShellWorker::startSession(quint64 generation, const QString &shell,
                                    const QString &workingDirectory, int columns, int rows)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_shutdown || (m_state != QStringLiteral("Disconnected")
                       && m_state != QStringLiteral("Error")
                       && m_state != QStringLiteral("Cancelled")))
        return;
    if (m_masterFd >= 0 || m_shellPid > 0)
        return;
    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_rxSealed || !m_rx.isEmpty()) {
            emit stateChanged(generation, QStringLiteral("Error"));
            emit errorOccurred(generation, QStringLiteral("Drain the previous local shell output before starting another generation."));
            return;
        }
        m_rxSealed = false;
        m_incompleteRx = false;
    }
#ifdef Q_OS_WIN
    const auto previousBackend = m_windows.load();
    if (previousBackend) {
        // Serialize gate closure with enqueueWrite() on the prior queue. A
        // caller holding that old snapshot either completes before this point
        // or observes the closed gate; it cannot append after the generation
        // handoff.
        std::lock_guard<std::mutex> lock(previousBackend->mutex);
        m_writeOpen.store(false, std::memory_order_release);
        m_writeGeneration.store(generation, std::memory_order_release);
    } else {
        m_writeOpen.store(false, std::memory_order_release);
        m_writeGeneration.store(generation, std::memory_order_release);
    }
#else
    m_writeOpen.store(false, std::memory_order_release);
    m_writeGeneration.store(generation, std::memory_order_release);
#endif
    m_generation = generation;
    m_shellReaped = false;
    m_ptyEof = false;
    m_execConfirmed = false;
    m_closing = false;
    m_closeElapsedMs = 0;
    m_failurePending = false;
    m_failureMessage.clear();
#ifdef Q_OS_WIN
    auto newBackend = std::make_shared<WindowsBackend>();
    newBackend->generation = generation;
    newBackend->rxDroppedTotal = m_rxDroppedTotal;
    // Never reset and reuse a backend: detached close/pump/reaper work from an
    // older generation retains only its captured object and cannot mutate this
    // generation's completion flags or queues.
    m_windows.store(newBackend);
#endif
    {
        QMutexLocker lock(&m_bufferMutex);
        m_rx.clear();
        m_tx.clear();
    }
    setState(QStringLiteral("Opening"));
    if (m_cancelledGeneration.load(std::memory_order_acquire) == generation) {
        sealReceive(false);
        setState(QStringLiteral("Cancelled"));
        return;
    }

#ifdef Q_OS_UNIX
    const QByteArray executable = executableForShell(shell);
    QDir cwd(workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory);
    const QString absoluteCwd = cwd.absolutePath();
    if (executable.isEmpty() || !cwd.exists()) {
        retire(true, executable.isEmpty()
            ? QStringLiteral("The selected local shell is not installed; no fallback shell was started.")
            : QStringLiteral("The selected working directory does not exist."));
        return;
    }

    std::vector<QByteArray> argumentStorage;
    argumentStorage.push_back(executable);
    if (shell == QStringLiteral("bash") || shell == QStringLiteral("zsh")) {
        argumentStorage.push_back(QByteArray("--login"));
        argumentStorage.push_back(QByteArray("-i"));
    } else if (shell == QStringLiteral("pwsh")) {
        argumentStorage.push_back(QByteArray("-NoLogo"));
        argumentStorage.push_back(QByteArray("-NoExit"));
    }
    std::vector<char *> argv;
    for (QByteArray &argument : argumentStorage)
        argv.push_back(argument.data());
    argv.push_back(nullptr);

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    environment.insert(QStringLiteral("PWD"), absoluteCwd);
    std::vector<QByteArray> environmentStorage;
    for (const QString &key : environment.keys())
        environmentStorage.push_back((key + QLatin1Char('=') + environment.value(key)).toUtf8());
    std::vector<char *> envp;
    for (QByteArray &entry : environmentStorage)
        envp.push_back(entry.data());
    envp.push_back(nullptr);
    const QByteArray cwdBytes = absoluteCwd.toUtf8();

    int errorPipe[2] = {-1, -1};
    if (::pipe(errorPipe) != 0
        || ::fcntl(errorPipe[0], F_SETFD, FD_CLOEXEC) < 0
        || ::fcntl(errorPipe[1], F_SETFD, FD_CLOEXEC) < 0) {
        const QString message = QStringLiteral("Could not create the local shell exec-status pipe: %1")
            .arg(QString::fromLocal8Bit(std::strerror(errno)));
        if (errorPipe[0] >= 0) ::close(errorPipe[0]);
        if (errorPipe[1] >= 0) ::close(errorPipe[1]);
        retire(true, message);
        return;
    }

    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(qBound(1, columns, 500));
    size.ws_row = static_cast<unsigned short>(qBound(1, rows, 200));
    int master = -1;
    const pid_t child = ::forkpty(&master, nullptr, nullptr, &size);
    if (child == 0) {
        ::close(errorPipe[0]);
        if (::chdir(cwdBytes.constData()) != 0) {
            const int childError = errno;
            (void)::write(errorPipe[1], &childError, sizeof(childError));
            _exit(126);
        }
        ::execve(executable.constData(), argv.data(), envp.data());
        const int childError = errno;
        (void)::write(errorPipe[1], &childError, sizeof(childError));
        _exit(127);
    }
    ::close(errorPipe[1]);
    if (child < 0 || master < 0) {
        ::close(errorPipe[0]);
        if (master >= 0) ::close(master);
        retire(true, QStringLiteral("Could not create the local pseudo-terminal or shell process: %1")
            .arg(QString::fromLocal8Bit(std::strerror(errno))));
        return;
    }
    m_masterFd = master;
    m_execErrorFd = errorPipe[0];
    m_shellPid = child;
    m_initialProcessGroup = ::getpgid(child);
    const int flags = ::fcntl(m_masterFd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(m_masterFd, F_SETFL, flags | O_NONBLOCK) < 0) {
        beginClose();
        return;
    }
    m_execNotifier = new QSocketNotifier(m_execErrorFd, QSocketNotifier::Read, this);
    connect(m_execNotifier, &QSocketNotifier::activated, this, &LocalShellWorker::checkExecResult);
    processIo();
#elif defined(Q_OS_WIN)
    const QString executableName = windowsExecutableForShell(shell);
    const QString executable = QStandardPaths::findExecutable(executableName);
    const QDir cwd(workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory);
    if (executableName.isEmpty() || executable.isEmpty() || !cwd.exists()) {
        retire(true, executableName.isEmpty() || executable.isEmpty()
            ? QStringLiteral("The selected local shell is not installed; no fallback shell was started.")
            : QStringLiteral("The selected working directory does not exist."));
        return;
    }

    const auto backend = m_windows.load();
    if (!backend) {
        retire(true, QStringLiteral("Could not allocate Windows shell backend state."));
        return;
    }
    HANDLE inputRead = INVALID_HANDLE_VALUE;
    HANDLE outputWrite = INVALID_HANDLE_VALUE;
    HANDLE inputWrite = INVALID_HANDLE_VALUE;
    HANDLE outputRead = INVALID_HANDLE_VALUE;
    auto failStartup = [&](const QString &what, DWORD code) {
        recordWindowsStage(backend,
            QStringLiteral("startup-failed context=%1 winerr=%2").arg(what).arg(code));
        closeNativeHandle(inputRead);
        closeNativeHandle(inputWrite);
        closeNativeHandle(outputRead);
        closeNativeHandle(outputWrite);
        if (validNativeHandle(backend->process)) {
            TerminateProcess(backend->process, 1);
            WaitForSingleObject(backend->process, 5000);
            closeNativeHandle(backend->thread);
            closeNativeHandle(backend->process);
        }
        if (backend->pseudoConsole && conPtyApi().close) {
            const HPCON console = transferOwnedNativeHandle(backend->pseudoConsole);
            backend->closeStarted.store(true, std::memory_order_release);
            backend->complete = true;
            std::thread([backend, console] {
                conPtyApi().close(console);
                backend->closeReturned.store(true, std::memory_order_release);
            }).detach();
        }
        closeNativeHandle(backend->job);
        backend->complete = true;
        retire(true, what + QStringLiteral(": ") + windowsError(code));
    };

    recordWindowsStage(backend, QStringLiteral("pipe-create:start"));
    if (!CreatePipe(&inputRead, &inputWrite, nullptr, 64 * 1024)
        || !CreatePipe(&outputRead, &outputWrite, nullptr, 64 * 1024)) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("pipe-create:failed winerr=%1").arg(error));
        failStartup(QStringLiteral("Could not create ConPTY pipes"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("pipe-create:done; all endpoints non-inheritable"));

    COORD size{static_cast<SHORT>(qBound(1, columns, 500)),
               static_cast<SHORT>(qBound(1, rows, 200))};
    recordWindowsStage(backend, QStringLiteral("pseudoconsole-api-check:start"));
    if (!conPtyApi().create || !conPtyApi().resize || !conPtyApi().close) {
        recordWindowsStage(backend, QStringLiteral("pseudoconsole-api-check:failed missing-entry-point"));
        failStartup(QStringLiteral("This Windows version does not provide the required ConPTY APIs"),
                    ERROR_PROC_NOT_FOUND);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("pseudoconsole-api-check:done"));
    recordWindowsStage(backend, QStringLiteral("pseudoconsole-create:start"));
    const HRESULT ptyResult = conPtyApi().create(size, inputRead, outputWrite, 0,
                                                  &backend->pseudoConsole);
    if (FAILED(ptyResult)) {
        recordWindowsStage(backend, QStringLiteral("pseudoconsole-create:failed hr=%1")
            .arg(static_cast<quint32>(ptyResult)));
        failStartup(QStringLiteral("Could not create a Windows pseudo console"),
                    static_cast<DWORD>(ptyResult));
        return;
    }
    recordWindowsStage(backend, QStringLiteral("pseudoconsole-create:done"));

    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    std::vector<unsigned char> attributeStorage(attributeBytes);
    auto *attributes = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    const bool attributeListReady = InitializeProcThreadAttributeList(attributes, 1, 0,
                                                                       &attributeBytes) != 0;
    if (!attributeListReady) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("startup-attributes:init-failed winerr=%1")
            .arg(error));
        failStartup(QStringLiteral("Could not configure the ConPTY process attribute"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("startup-attributes:init-done"));
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   backend->pseudoConsole, sizeof(HPCON), nullptr, nullptr)) {
        const DWORD error = GetLastError();
        DeleteProcThreadAttributeList(attributes);
        recordWindowsStage(backend, QStringLiteral("startup-attributes:pseudoconsole-failed winerr=%1")
            .arg(error));
        failStartup(QStringLiteral("Could not configure the ConPTY process attribute"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("startup-attributes:pseudoconsole-done"));

    QStringList arguments{executable};
    if (shell == QStringLiteral("cmd")) arguments << QStringLiteral("/K");
    if (shell == QStringLiteral("powershell")) arguments << QStringLiteral("-NoLogo") << QStringLiteral("-NoExit");
    if (shell == QStringLiteral("pwsh")) arguments << QStringLiteral("-NoLogo") << QStringLiteral("-NoExit");
    QString commandLine;
    for (const QString &argument : arguments) {
        if (!commandLine.isEmpty()) commandLine += QLatin1Char(' ');
        commandLine += quoteWindowsArgument(argument);
    }
    const std::wstring commandString = commandLine.toStdWString();
    std::vector<wchar_t> mutableCommand(commandString.begin(), commandString.end());
    mutableCommand.push_back(L'\0');

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    QStringList environmentLines;
    const QStringList environmentKeys = sortedEnvironmentVariableNames(environment.keys());
    for (const QString &key : environmentKeys)
        environmentLines.append(key + QLatin1Char('=') + environment.value(key));
    std::vector<wchar_t> environmentBlock;
    for (const QString &entry : environmentLines) {
        const std::wstring wideEntry = entry.toStdWString();
        environmentBlock.insert(environmentBlock.end(), wideEntry.begin(), wideEntry.end());
        environmentBlock.push_back(L'\0');
    }
    environmentBlock.push_back(L'\0');

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    // Without this flag, console process creation can duplicate a redirected
    // parent's standard handles into the child even though ConPTY is attached.
    // Leave hStdInput/Output/Error null so the pseudoconsole supplies them.
    startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
    startup.lpAttributeList = attributes;
    const EnvironmentBlockAudit environmentAudit = auditWindowsEnvironmentBlock(
        environmentBlock, environment);
    recordWindowsStage(backend,
        QStringLiteral("environment-block-audit pass=%1 double-nul=%2 utf16=%3 parsed=%4 "
                       "map-match=%5 expected-entries=%6 parsed-entries=%7")
            .arg(environmentAudit.passed() ? 1 : 0)
            .arg(environmentAudit.doubleNulTerminated ? 1 : 0)
            .arg(environmentAudit.utf16Valid ? 1 : 0)
            .arg(environmentAudit.entriesParsed ? 1 : 0)
            .arg(environmentAudit.mapMatches ? 1 : 0)
            .arg(static_cast<qulonglong>(environmentAudit.expectedEntries))
            .arg(static_cast<qulonglong>(environmentAudit.parsedEntries)));
    PROCESS_INFORMATION processInfo{};
    const QString serializedApplicationToken = quoteWindowsArgument(executable);
    const bool applicationTokenMatches = commandLine == serializedApplicationToken
        || commandLine.startsWith(serializedApplicationToken + QLatin1Char(' '));
    const HANDLE parentStdin = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE parentStdout = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE parentStderr = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD creationFlags = EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED
        | CREATE_UNICODE_ENVIRONMENT;
    recordWindowsStage(backend,
        QStringLiteral("create-process:launch-audit app-token-match=%1 creation-flags=0x%2 "
                       "startup-flags=0x%3 pseudoconsole-attribute=1 std-handles-null=%4,%5,%6 "
                       "inherit-handles=0 cwd-exists=%7 impersonation-token=%8 "
                       "env-pass=%9 env-double-nul=%10 env-utf16=%11 env-parsed=%12 "
                       "env-map-match=%13 env-expected=%14 env-parsed-count=%15 "
                       "parent-stdin=%16/%17 parent-stdout=%18/%19 parent-stderr=%20/%21")
            .arg(applicationTokenMatches ? 1 : 0)
            .arg(static_cast<qulonglong>(creationFlags), 0, 16)
            .arg(static_cast<qulonglong>(startup.StartupInfo.dwFlags), 0, 16)
            .arg(startup.StartupInfo.hStdInput == nullptr ? 1 : 0)
            .arg(startup.StartupInfo.hStdOutput == nullptr ? 1 : 0)
            .arg(startup.StartupInfo.hStdError == nullptr ? 1 : 0)
            .arg(cwd.exists() ? 1 : 0)
            .arg(currentThreadImpersonationToken())
            .arg(environmentAudit.passed() ? 1 : 0)
            .arg(environmentAudit.doubleNulTerminated ? 1 : 0)
            .arg(environmentAudit.utf16Valid ? 1 : 0)
            .arg(environmentAudit.entriesParsed ? 1 : 0)
            .arg(environmentAudit.mapMatches ? 1 : 0)
            .arg(static_cast<qulonglong>(environmentAudit.expectedEntries))
            .arg(static_cast<qulonglong>(environmentAudit.parsedEntries))
            .arg(nativeHandleType(parentStdin)).arg(consoleModeResult(parentStdin))
            .arg(nativeHandleType(parentStdout)).arg(consoleModeResult(parentStdout))
            .arg(nativeHandleType(parentStderr)).arg(consoleModeResult(parentStderr)));
    recordWindowsStage(backend, QStringLiteral("create-process:start suspended=1"));
    const BOOL created = CreateProcessW(executable.toStdWString().c_str(), mutableCommand.data(),
        nullptr, nullptr, FALSE, creationFlags,
        environmentBlock.data(), cwd.absolutePath().toStdWString().c_str(),
        &startup.StartupInfo, &processInfo);
    DeleteProcThreadAttributeList(attributes);
    if (!created) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("create-process:failed winerr=%1").arg(error));
        failStartup(QStringLiteral("Could not start the selected local shell"), error);
        return;
    }
    backend->process = processInfo.hProcess;
    backend->thread = processInfo.hThread;
    recordWindowsStage(backend, QStringLiteral("create-process:done pid=%1 suspended" )
        .arg(processInfo.dwProcessId));

    // Match the documented ConPTY ownership handoff: after CreateProcess has
    // attached the child, release this process's copies of the ConPTY-side
    // endpoints before the child is resumed. The pumps retain only the app
    // endpoints; all four handles are non-inheritable.
    closeNativeHandle(inputRead);
    closeNativeHandle(outputWrite);
    recordWindowsStage(backend, QStringLiteral("pseudoconsole-endpoints:closed-before-resume"));

    recordWindowsStage(backend, QStringLiteral("job-create:start"));
    backend->job = CreateJobObjectW(nullptr, nullptr);
    if (!backend->job) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("job-create:failed winerr=%1").arg(error));
        failStartup(QStringLiteral("Could not create the local shell job"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("job-create:done"));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    recordWindowsStage(backend, QStringLiteral("job-assign:start"));
    if (!SetInformationJobObject(backend->job, JobObjectExtendedLimitInformation,
                                  &limits, sizeof(limits))
        || !AssignProcessToJobObject(backend->job, backend->process)) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("job-assign:failed winerr=%1").arg(error));
        failStartup(QStringLiteral("Could not assign the shell to its restricted job"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("job-assign:done kill-on-close=1"));
    recordWindowsStage(backend, QStringLiteral("resume-thread:start"));
    const DWORD previousSuspendCount = ResumeThread(backend->thread);
    if (previousSuspendCount == static_cast<DWORD>(-1)) {
        const DWORD error = GetLastError();
        recordWindowsStage(backend, QStringLiteral("resume-thread:failed winerr=%1").arg(error));
        failStartup(QStringLiteral("Could not resume the shell after job assignment"), error);
        return;
    }
    recordWindowsStage(backend, QStringLiteral("resume-thread:done previousSuspendCount=%1")
        .arg(previousSuspendCount));

    // The input/output pumps exclusively own the application endpoints.
    backend->inputWrite = inputWrite;
    backend->outputRead = outputRead;
    inputWrite = outputRead = INVALID_HANDLE_VALUE;
    backend->inputPump = std::thread([backend] {
        recordWindowsStage(backend, QStringLiteral("input-pump:start"));
        for (;;) {
            QByteArray batch;
            {
                std::unique_lock<std::mutex> lock(backend->mutex);
                backend->cv.wait(lock, [&] {
                    return backend->stopInput.load(std::memory_order_acquire)
                        || !backend->tx.isEmpty();
                });
                if (backend->stopInput.load(std::memory_order_acquire))
                    break;
                batch = backend->tx.left(4096);
            }
            DWORD written = 0;
            if (!WriteFile(backend->inputWrite, batch.constData(),
                           static_cast<DWORD>(batch.size()), &written, nullptr)) {
                backend->inputWriteError.store(GetLastError(), std::memory_order_release);
                if (!backend->stopInput.load(std::memory_order_acquire))
                    backend->inputFailed.store(true, std::memory_order_release);
                std::lock_guard<std::mutex> lock(backend->mutex);
                backend->txDiscarded += backend->tx.size();
                backend->tx.clear();
                break;
            }
            if (written > 0) {
                backend->txWritten.fetch_add(written, std::memory_order_relaxed);
                std::lock_guard<std::mutex> lock(backend->mutex);
                backend->tx.remove(0, static_cast<int>(written));
            }
        }
        closeNativeHandle(backend->inputWrite);
        backend->inputDone.store(true, std::memory_order_release);
        recordWindowsStage(backend, QStringLiteral("input-pump:done"));
    });
    backend->outputPump = std::thread([backend] {
        recordWindowsStage(backend, QStringLiteral("output-pump:start"));
        char buffer[16 * 1024];
        bool firstOutputRecorded = false;
        for (;;) {
            DWORD count = 0;
            const BOOL readOk = ReadFile(backend->outputRead, buffer, sizeof(buffer), &count, nullptr);
            if (!readOk || count == 0) {
                const DWORD error = readOk ? ERROR_SUCCESS : GetLastError();
                backend->outputReadError.store(error, std::memory_order_release);
                if (!readOk && !backend->closeStarted.load(std::memory_order_acquire)
                    && error != ERROR_BROKEN_PIPE)
                    backend->outputFailed.store(true, std::memory_order_release);
                recordWindowsStage(backend, QStringLiteral("output-pump:read-ended ok=%1 bytes=%2 winerr=%3")
                    .arg(readOk ? 1 : 0).arg(count).arg(error));
                break;
            }
            if (!firstOutputRecorded) {
                firstOutputRecorded = true;
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - backend->startupStarted).count();
                recordWindowsStage(backend,
                    QStringLiteral("first-output bytes=%1 elapsed-ms=%2")
                        .arg(count).arg(elapsed));
            }
            std::lock_guard<std::mutex> lock(backend->mutex);
            if (backend->rxSealed) {
                backend->rxDropped += count;
                backend->rxDroppedTotal->fetch_add(count, std::memory_order_relaxed);
                continue;
            }
            const qsizetype keep = qMin<qsizetype>(count, MaxRxBytes - backend->rx.size());
            if (keep > 0) backend->rx.append(buffer, static_cast<int>(keep));
            backend->rxDropped += count - keep;
            if (keep < count)
                backend->rxDroppedTotal->fetch_add(count - keep, std::memory_order_relaxed);
        }
        if (!firstOutputRecorded) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - backend->startupStarted).count();
            recordWindowsStage(backend,
                QStringLiteral("first-output none elapsed-ms=%1").arg(elapsed));
        }
        closeNativeHandle(backend->outputRead);
        backend->outputEof.store(true, std::memory_order_release);
        recordWindowsStage(backend, QStringLiteral("output-pump:done eof=1"));
    });
    recordWindowsStage(backend, QStringLiteral("pumps-created"));
    if (m_cancelledGeneration.load(std::memory_order_acquire) == generation)
        beginClose();
    else {
        recordWindowsStage(backend, QStringLiteral("session-state:Connected"));
        setState(QStringLiteral("Connected"));
    }
#else
    Q_UNUSED(rows);
    Q_UNUSED(columns);
    retire(true, QStringLiteral("Local shell backend is not available on this platform.")
        + QStringLiteral(" Shell: %1, cwd: %2").arg(shell, workingDirectory));
#endif
}

void LocalShellWorker::checkExecResult()
{
#ifdef Q_OS_UNIX
    if (m_execErrorFd < 0 || m_execConfirmed)
        return;
    int childError = 0;
    const ssize_t count = ::read(m_execErrorFd, &childError, sizeof(childError));
    if (count == 0) {
        m_execConfirmed = true;
        if (m_shellPid > 0) {
            const pid_t childPid = static_cast<pid_t>(m_shellPid);
            const pid_t processGroup = ::getpgid(childPid);
            const pid_t sessionId = ::getsid(childPid);
            m_initialProcessGroup = processGroup > 1 ? processGroup : -1;
            m_shellSessionId = sessionId > 1 ? sessionId : -1;
        }
        if (m_execNotifier) {
            m_execNotifier->setEnabled(false);
            m_execNotifier->deleteLater();
            m_execNotifier = nullptr;
        }
        ::close(m_execErrorFd);
        m_execErrorFd = -1;
        if (m_cancelledGeneration.load(std::memory_order_acquire) == m_generation)
            beginClose();
        else
            setState(QStringLiteral("Connected"));
    } else if (count == sizeof(childError)) {
        const QString message = QStringLiteral("Could not execute the selected local shell: %1")
            .arg(QString::fromLocal8Bit(std::strerror(childError)));
        if (m_shellPid > 0) {
            int status = 0;
            while (::waitpid(static_cast<pid_t>(m_shellPid), &status, 0) < 0 && errno == EINTR) {}
            m_shellReaped = true;
        }
        retire(true, message);
    } else if (count < 0 && errno != EAGAIN && errno != EINTR) {
        m_failurePending = true;
        m_failureMessage = QStringLiteral("Could not read local shell startup status: %1")
            .arg(QString::fromLocal8Bit(std::strerror(errno)));
        beginClose();
    }
#endif
}

void LocalShellWorker::resize(quint64 generation, int columns, int rows)
{
    Q_ASSERT(QThread::currentThread() == thread());
#ifdef Q_OS_UNIX
    if (generation != m_generation || m_masterFd < 0 || m_state != QStringLiteral("Connected"))
        return;
    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(qBound(1, columns, 500));
    size.ws_row = static_cast<unsigned short>(qBound(1, rows, 200));
    if (::ioctl(m_masterFd, TIOCSWINSZ, &size) != 0)
        emit errorOccurred(generation, QStringLiteral("Local shell terminal resize failed: %1")
            .arg(QString::fromLocal8Bit(std::strerror(errno))));
#elif defined(Q_OS_WIN)
    const auto backend = m_windows.load();
    if (generation != m_generation || !backend
        || m_state != QStringLiteral("Connected"))
        return;
    const HPCON pseudoConsole = backend->pseudoConsole;
    if (!pseudoConsole)
        return;
    const COORD size{static_cast<SHORT>(qBound(1, columns, 500)),
                     static_cast<SHORT>(qBound(1, rows, 200))};
    const HRESULT result = conPtyApi().resize
        ? conPtyApi().resize(pseudoConsole, size)
        : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    if (FAILED(result))
        emit errorOccurred(generation, QStringLiteral("Windows pseudo-terminal resize failed: %1")
            .arg(windowsError(static_cast<DWORD>(result))));
#else
    Q_UNUSED(generation); Q_UNUSED(columns); Q_UNUSED(rows);
#endif
}

void LocalShellWorker::disconnectSession(quint64 generation)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (generation == m_generation && m_state != QStringLiteral("Disconnected")
        && m_state != QStringLiteral("Error") && m_state != QStringLiteral("Cancelled"))
        beginClose(QStringLiteral("explicit session disconnect"));
}

void LocalShellWorker::beginClose(const QString &reason)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_closing)
        return;
    m_closing = true;
    m_closeElapsedMs = 0;
    m_writeOpen.store(false, std::memory_order_release);
#ifdef Q_OS_WIN
    const auto backend = m_windows.load();
    if (backend) {
        {
            std::lock_guard<std::mutex> lock(backend->mutex);
            backend->closeTrigger = reason;
            backend->txDiscarded += backend->tx.size();
            backend->tx.clear();
        }
        recordWindowsStage(backend, QStringLiteral("close-requested reason=%1").arg(reason));
        backend->stopInput.store(true, std::memory_order_release);
        backend->cv.notify_all();
        setState(QStringLiteral("Closing"));
        if (!backend->closeStarted.exchange(true, std::memory_order_acq_rel)) {
            const HPCON console = transferOwnedNativeHandle(backend->pseudoConsole);
            if (console) {
                std::thread([backend, console] {
                    conPtyApi().close(console);
                    backend->closeReturned.store(true, std::memory_order_release);
                }).detach();
            } else {
                backend->closeReturned.store(true, std::memory_order_release);
            }
        }
        return;
    }
#endif
#ifndef Q_OS_WIN
    Q_UNUSED(reason);
#endif
#ifdef Q_OS_UNIX
    if (m_masterFd >= 0) {
        const pid_t foreground = ::tcgetpgrp(m_masterFd);
        m_foregroundProcessGroup = foreground > 0 ? foreground : -1;
    }
#endif
    {
        QMutexLocker lock(&m_bufferMutex);
        m_txDiscarded += m_tx.size();
        m_tx.clear();
    }
    setState(QStringLiteral("Closing"));
#ifdef Q_OS_UNIX
    signalCloseTargets(SIGHUP);
#endif
}

void LocalShellWorker::signalCloseTargets(int signalNumber)
{
#ifdef Q_OS_UNIX
    if (m_shellPid > 0 && !m_shellReaped)
        (void)::kill(static_cast<pid_t>(m_shellPid), signalNumber);
    const pid_t selfGroup = ::getpgrp();
    const pid_t terminalSession = m_masterFd >= 0 ? ::tcgetsid(m_masterFd) : -1;
    const bool sessionMatches = m_shellSessionId > 1 && terminalSession == m_shellSessionId;
    if (sessionMatches && m_initialProcessGroup > 1 && m_initialProcessGroup != selfGroup)
        (void)::kill(-static_cast<pid_t>(m_initialProcessGroup), signalNumber);
    if (sessionMatches && m_foregroundProcessGroup > 1
        && m_foregroundProcessGroup != selfGroup
        && m_foregroundProcessGroup != m_initialProcessGroup)
        (void)::kill(-static_cast<pid_t>(m_foregroundProcessGroup), signalNumber);
#else
    Q_UNUSED(signalNumber);
#endif
}

void LocalShellWorker::processIo()
{
    if (m_shutdown) {
#ifdef Q_OS_WIN
        processWindowsIo();
#else
        if (m_timer)
            m_timer->stop();
        emit shutdownComplete();
#endif
        return;
    }
#ifdef Q_OS_WIN
    processWindowsIo();
#elif defined(Q_OS_UNIX)
    if (m_execErrorFd >= 0 && !m_execConfirmed)
        checkExecResult();
    if (m_masterFd >= 0 && !m_ptyEof) {
        char buffer[16 * 1024];
        int total = 0;
        while (total < MaxReadBytesPerTick) {
            const int capacity = qMin<int>(sizeof(buffer), MaxReadBytesPerTick - total);
            const ssize_t count = ::read(m_masterFd, buffer, capacity);
            if (count > 0) {
                appendReceived(buffer, static_cast<int>(count));
                total += static_cast<int>(count);
                continue;
            }
            if (count == 0 || (count < 0 && errno == EIO)) {
                m_ptyEof = true;
                break;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            m_failurePending = true;
            m_failureMessage = QStringLiteral("Local pseudo-terminal read failed: %1")
                .arg(QString::fromLocal8Bit(std::strerror(errno)));
            beginClose();
            return;
        }
    }
    if (m_masterFd >= 0 && !m_closing && m_state == QStringLiteral("Connected")) {
        QByteArray batch;
        {
            QMutexLocker lock(&m_bufferMutex);
            batch = m_tx.left(16 * 1024);
        }
        if (!batch.isEmpty()) {
            const ssize_t written = ::write(m_masterFd, batch.constData(), static_cast<size_t>(batch.size()));
            if (written > 0) {
                QMutexLocker lock(&m_bufferMutex);
                m_tx.remove(0, static_cast<int>(written));
            } else if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                m_failurePending = true;
                m_failureMessage = QStringLiteral("Local pseudo-terminal write failed: %1")
                    .arg(QString::fromLocal8Bit(std::strerror(errno)));
                beginClose();
                return;
            }
        }
    }
    if (m_shellPid > 0 && !m_shellReaped) {
        int status = 0;
        const pid_t result = ::waitpid(static_cast<pid_t>(m_shellPid), &status, WNOHANG);
        if (result == m_shellPid) {
            m_shellReaped = true;
        } else if (result < 0 && errno != EINTR) {
            m_failurePending = true;
            m_failureMessage = QStringLiteral("Could not reap the local shell process: %1")
                .arg(QString::fromLocal8Bit(std::strerror(errno)));
            beginClose();
            return;
        }
    }
    if (m_closing) {
        m_closeElapsedMs += 10;
        if (m_closeElapsedMs >= 1000 && m_closeElapsedMs < 1010)
            signalCloseTargets(SIGTERM);
        if (m_closeElapsedMs >= 2000 && m_closeElapsedMs < 2010)
            signalCloseTargets(SIGKILL);
        if ((m_shellReaped && m_ptyEof) || m_closeElapsedMs >= 5000) {
            const bool incomplete = !(m_shellReaped && m_ptyEof);
            if (incomplete && m_masterFd >= 0) {
                ::close(m_masterFd);
                m_masterFd = -1;
                m_ptyEof = true;
            }
            QString message = m_failureMessage;
            if (incomplete) {
                const QString timeout = QStringLiteral("Local shell close timed out; some background or detached descendants may remain and final output may be incomplete.");
                message = message.isEmpty() ? timeout : message + QLatin1Char(' ') + timeout;
            }
            retire(m_failurePending || incomplete, message);
        }
    } else if (m_shellReaped && m_ptyEof) {
        retire(m_failurePending, m_failureMessage);
    } else if (m_shellReaped) {
        // A descendant may still hold the PTY open after the shell exits.
        // Start bounded session cleanup rather than leaving a dead shell live.
        beginClose();
    }
#endif
}

#ifdef Q_OS_WIN
void LocalShellWorker::processWindowsIo()
{
    const auto backend = m_windows.load();
    if (!backend || backend->generation != m_generation)
        return;
    if (!m_closing && !backend->ioErrorReported
        && (backend->inputFailed.load(std::memory_order_acquire)
            || backend->outputFailed.load(std::memory_order_acquire))) {
        backend->ioErrorReported = true;
        const DWORD writeError = backend->inputWriteError.load(std::memory_order_acquire);
        emit errorOccurred(m_generation,
            QStringLiteral("Windows ConPTY pipe failure (input WriteFile error %1; accepted %2 bytes, written %3 bytes, queued %4); closing the local shell session.")
                .arg(writeError)
                .arg(backend->txAccepted.load(std::memory_order_relaxed))
                .arg(backend->txWritten.load(std::memory_order_relaxed))
                .arg(pendingWriteBytes()));
        beginClose(QStringLiteral("ConPTY input/output pipe failure"));
        return;
    }
    if (m_closing) {
        backend->closeElapsedMs += 10;
        if (backend->closeElapsedMs >= 1000
            && !backend->terminateSent.exchange(true, std::memory_order_acq_rel)) {
            if (validNativeHandle(backend->job))
                TerminateJobObject(backend->job, 1);
        }
    }
    if (validNativeHandle(backend->process)
        && WaitForSingleObject(backend->process, 0) == WAIT_OBJECT_0) {
        backend->processExited.store(true, std::memory_order_release);
        DWORD exitCode = STILL_ACTIVE;
        const bool exitCodeAvailable = GetExitCodeProcess(backend->process, &exitCode) != 0;
        if (exitCodeAvailable)
            backend->processExitCode.store(exitCode, std::memory_order_release);
        if (!backend->processExitStageRecorded.exchange(true, std::memory_order_acq_rel)) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - backend->startupStarted).count();
            recordWindowsStage(backend,
                QStringLiteral("shell-process:signaled exit=%1 elapsed-ms=%2")
                    .arg(exitCodeAvailable ? QString::number(exitCode)
                                           : QStringLiteral("unavailable"))
                    .arg(elapsed));
        }
    }

    if (!m_closing && backend->processExited.load(std::memory_order_acquire)) {
        // Preserve output already in the ConPTY pipe before normal retirement.
        emit errorOccurred(m_generation,
            QStringLiteral("Windows shell exited before disconnect (exit code %1; input bytes accepted %2, written to ConPTY pipe %3, still queued %4).")
                .arg(backend->processExitCode.load(std::memory_order_acquire))
                .arg(backend->txAccepted.load(std::memory_order_relaxed))
                .arg(backend->txWritten.load(std::memory_order_relaxed))
                .arg(pendingWriteBytes()));
        beginClose(QStringLiteral("shell process exited before requested disconnect"));
        return;
    }

    if (m_closing && !backend->complete && backend->closeReturned.load(std::memory_order_acquire)
        && backend->outputEof.load(std::memory_order_acquire)
        && backend->inputDone.load(std::memory_order_acquire)
        && backend->processExited.load(std::memory_order_acquire)) {
        if (backend->inputPump.joinable()) backend->inputPump.join();
        if (backend->outputPump.joinable()) backend->outputPump.join();
        closeNativeHandle(backend->thread);
        closeNativeHandle(backend->process);
        closeNativeHandle(backend->job);
        backend->complete = true;
        m_closing = false;
        sealReceive(backend->rxDropped > 0);
        setState(QStringLiteral("Disconnected"));
        if (m_shutdown) {
            if (m_timer)
                m_timer->stop();
            emit shutdownComplete();
        }
    } else if (m_closing && !m_rxSealed && backend->closeElapsedMs >= 5000) {
        // Preserve responsiveness if this platform's pseudo-console close or
        // output pipe cannot reach EOF. The backend remains owned by its pumps
        // and reaper, but no bytes can enter this sealed facade generation.
        sealReceive(true);
        emit errorOccurred(m_generation,
            QStringLiteral("Windows ConPTY output did not reach EOF within 5 seconds; final terminal output may be incomplete. Background cleanup continues without force-killing a thread."));
    }
}
#endif

void LocalShellWorker::appendReceived(const char *data, int size)
{
    QMutexLocker lock(&m_bufferMutex);
    if (m_rxSealed) {
        m_rxDroppedTotal->fetch_add(size, std::memory_order_relaxed);
        m_incompleteRx = true;
        return;
    }
    const qsizetype keep = qMin<qsizetype>(size, MaxRxBytes - m_rx.size());
    if (keep > 0)
        m_rx.append(data, static_cast<int>(keep));
    if (keep < size) {
        m_rxDroppedTotal->fetch_add(size - keep, std::memory_order_relaxed);
        m_incompleteRx = true;
    }
}

void LocalShellWorker::setState(const QString &state)
{
    if (m_state == state)
        return;
    if (state != QStringLiteral("Connected"))
        m_writeOpen.store(false, std::memory_order_release);
    else {
        m_writeGeneration.store(m_generation, std::memory_order_release);
        m_writeOpen.store(true, std::memory_order_release);
    }
    m_state = state;
    emit stateChanged(m_generation, state);
}

void LocalShellWorker::retire(bool failed, const QString &message)
{
#ifdef Q_OS_WIN
    if (auto backend = m_windows.load()) {
        if (backend->generation != m_generation)
            backend.reset();
        if (backend) {
            {
                std::lock_guard<std::mutex> lock(backend->mutex);
                backend->rxSealed = true;
                if (!backend->outputEof.load(std::memory_order_acquire))
                    m_incompleteRx = true;
            }
            backend->stopInput.store(true, std::memory_order_release);
            backend->cv.notify_all();
            if (validNativeHandle(backend->job))
                TerminateJobObject(backend->job, 1);
            if (backend->inputPump.joinable()
                && backend->inputDone.load(std::memory_order_acquire))
                backend->inputPump.join();
            else if (backend->inputPump.joinable())
                backend->inputPump.detach();
            if (backend->outputPump.joinable()
                && backend->outputEof.load(std::memory_order_acquire))
                backend->outputPump.join();
            else if (backend->outputPump.joinable())
                backend->outputPump.detach();
            closeNativeHandle(backend->thread);
            closeNativeHandle(backend->process);
            closeNativeHandle(backend->job);
            // The detached ClosePseudoConsole thread owns its captured HPCON
            // and backend if the OS call has not returned; no live resource is
            // freed here.
        }
    }
#endif
#ifdef Q_OS_UNIX
    if (m_execNotifier) {
        m_execNotifier->setEnabled(false);
        m_execNotifier->deleteLater();
        m_execNotifier = nullptr;
    }
    if (m_execErrorFd >= 0) { ::close(m_execErrorFd); m_execErrorFd = -1; }
    if (m_masterFd >= 0) { ::close(m_masterFd); m_masterFd = -1; }
    if (m_shellPid > 0 && !m_shellReaped) {
        int status = 0;
        const pid_t result = ::waitpid(static_cast<pid_t>(m_shellPid), &status, WNOHANG);
        m_shellReaped = result == m_shellPid;
    }
#endif
    {
        QMutexLocker lock(&m_bufferMutex);
        m_txDiscarded += m_tx.size();
        m_tx.clear();
    }
    m_shellPid = -1;
    m_shellSessionId = -1;
    m_initialProcessGroup = -1;
    m_foregroundProcessGroup = -1;
    m_execConfirmed = false;
    m_ptyEof = false;
    m_closing = false;
    m_failurePending = false;
    m_failureMessage.clear();
    sealReceive(failed && (m_state == QStringLiteral("Closing") || m_incompleteRx));
    const QString finalState = failed ? QStringLiteral("Error") : QStringLiteral("Disconnected");
    setState(finalState);
    if (!message.isEmpty())
        emit errorOccurred(m_generation, message);
}

void LocalShellWorker::sealReceive(bool incomplete)
{
    bool changed = false;
    bool finalIncomplete = false;
    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_rxSealed) {
            m_rxSealed = true;
            changed = true;
        }
        if (incomplete && !m_incompleteRx) {
            m_incompleteRx = true;
            changed = true;
        }
        finalIncomplete = m_incompleteRx;
    }
#ifdef Q_OS_WIN
    if (auto backend = m_windows.load()) {
        std::lock_guard<std::mutex> lock(backend->mutex);
        backend->rxSealed = true;
        if (backend->rxDropped > 0)
            finalIncomplete = true;
    }
#endif
    if (changed)
        emit rxSealed(m_generation, finalIncomplete);
}

void LocalShellWorker::shutdown()
{
    Q_ASSERT(QThread::currentThread() == thread());
#ifdef Q_OS_WIN
    if (auto backend = m_windows.load()) {
        if (backend->complete) {
            m_shutdown = true;
            if (m_timer)
                m_timer->stop();
            emit shutdownComplete();
            return;
        }
        beginClose(QStringLiteral("worker shutdown"));
        m_shutdown = true;
        return;
    }
#endif
    m_shutdown = true;
#ifdef Q_OS_UNIX
    if (m_shellPid > 0) {
        beginClose();
        signalCloseTargets(SIGKILL);
        int status = 0;
        if (!m_shellReaped) {
            const pid_t result = ::waitpid(static_cast<pid_t>(m_shellPid), &status, WNOHANG);
            m_shellReaped = result == m_shellPid;
        }
        if (m_masterFd >= 0) {
            ::close(m_masterFd);
            m_masterFd = -1;
            m_ptyEof = true;
        }
    }
#endif
    retire(false);
    if (m_timer)
        m_timer->stop();
    emit shutdownComplete();
}
