#include <QCoreApplication>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <jobapi2.h>
#include <processthreadsapi.h>
#include <consoleapi3.h>
#include <winreg.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

struct ConPtyApi {
    using CreateFn = HRESULT (WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
    using CloseFn = void (WINAPI *)(HPCON);
    CreateFn create = nullptr;
    CloseFn close = nullptr;
};

ConPtyApi conPtyApi()
{
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel)
        return {};
    return {
        reinterpret_cast<ConPtyApi::CreateFn>(GetProcAddress(kernel, "CreatePseudoConsole")),
        reinterpret_cast<ConPtyApi::CloseFn>(GetProcAddress(kernel, "ClosePseudoConsole"))
    };
}

QString wideString(const std::wstring &value)
{
    return QString::fromWCharArray(value.data(), static_cast<int>(value.size()));
}

std::wstring quoteArgument(const std::wstring &value)
{
    std::wstring result(1, L'"');
    size_t slashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++slashes;
        } else if (ch == L'"') {
            result.append(slashes * 2 + 1, L'\\');
            result.push_back(ch);
            slashes = 0;
        } else {
            result.append(slashes, L'\\');
            slashes = 0;
            result.push_back(ch);
        }
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

std::wstring makeCommandLine(const QString &executable, const QStringList &arguments)
{
    std::wstring result = quoteArgument(executable.toStdWString());
    for (const QString &argument : arguments) {
        result.push_back(L' ');
        result += quoteArgument(argument.toStdWString());
    }
    return result;
}

QString environmentNames(const QStringList &names)
{
    QStringList sorted = names;
    std::sort(sorted.begin(), sorted.end(), [](const QString &a, const QString &b) {
        return QString::compare(a, b, Qt::CaseInsensitive) < 0;
    });
    return sorted.join(QLatin1Char(','));
}

std::vector<wchar_t> makeApplicationEnvironmentBlock(QString *nameSummary)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    QStringList lines;
    QStringList names = environment.keys();
    for (const QString &key : names)
        lines.append(key + QLatin1Char('=') + environment.value(key));
    std::sort(lines.begin(), lines.end(), [](const QString &a, const QString &b) {
        return QString::compare(a, b, Qt::CaseInsensitive) < 0;
    });
    std::vector<wchar_t> block;
    for (const QString &line : lines) {
        const std::wstring wide = line.toStdWString();
        block.insert(block.end(), wide.begin(), wide.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    *nameSummary = environmentNames(names);
    return block;
}

QString registryAutoRunPresence(HKEY hive, const wchar_t *hiveName)
{
    constexpr wchar_t keyPath[] = L"Software\\Microsoft\\Command Processor";
    HKEY key = nullptr;
    const LONG opened = RegOpenKeyExW(hive, keyPath, 0, KEY_QUERY_VALUE, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND)
        return QStringLiteral("%1:absent").arg(QString::fromWCharArray(hiveName));
    if (opened != ERROR_SUCCESS)
        return QStringLiteral("%1:query-error-%2").arg(QString::fromWCharArray(hiveName)).arg(opened);
    DWORD type = 0;
    DWORD bytes = 0;
    const LONG queried = RegQueryValueExW(key, L"AutoRun", nullptr, &type, nullptr, &bytes);
    RegCloseKey(key);
    const bool exists = queried == ERROR_SUCCESS || queried == ERROR_MORE_DATA;
    return QStringLiteral("%1:%2%3")
        .arg(QString::fromWCharArray(hiveName), exists ? QStringLiteral("present") : QStringLiteral("absent"),
             exists ? QStringLiteral("(type=%1)").arg(type) : QString());
}

QString pwshProfileSummary(const QString &pwshPath)
{
    QStringList candidates;
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!documents.isEmpty()) {
        const QString userPowerShell = QDir(documents).filePath(QStringLiteral("PowerShell"));
        candidates << QDir(userPowerShell).filePath(QStringLiteral("profile.ps1"))
                   << QDir(userPowerShell).filePath(QStringLiteral("Microsoft.PowerShell_profile.ps1"));
    }
    const QString psHome = QFileInfo(pwshPath).absolutePath();
    candidates << QDir(psHome).filePath(QStringLiteral("profile.ps1"))
               << QDir(psHome).filePath(QStringLiteral("Microsoft.PowerShell_profile.ps1"));
    QStringList result;
    for (const QString &path : candidates)
        result << QStringLiteral("%1=%2").arg(QDir::toNativeSeparators(path),
                    QFileInfo::exists(path) ? QStringLiteral("present") : QStringLiteral("absent"));
    return result.join(QStringLiteral(";"));
}

struct EventLog {
    explicit EventLog() : started(Clock::now()) {}
    void add(const QString &message)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - started).count();
        const quint64 ordinal = sequence.fetch_add(1, std::memory_order_relaxed) + 1;
        lines << QStringLiteral("[%1 +%2ms] %3")
                     .arg(ordinal, 4, 10, QLatin1Char('0')).arg(elapsed).arg(message);
    }
    QStringList snapshot() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return lines;
    }
    Clock::time_point started;
    mutable std::mutex mutex;
    std::atomic<quint64> sequence{0};
    QStringList lines;
};

struct Capture {
    std::mutex mutex;
    QByteArray bytes;
    std::atomic<DWORD> readError{ERROR_SUCCESS};
    std::atomic<bool> eof{false};
};

struct Scenario {
    QString label;
    QString executable;
    QStringList arguments;
    bool controlChild = false;
    bool withJob = true;
    int observeMs = 1400;
};

struct ControlWriteStatus {
    bool present = false;
    bool succeeded = false;
    quint32 written = 0;
    quint32 expected = 0;
    quint32 error = 0;
};

ControlWriteStatus controlWriteStatus(const QByteArray &captured)
{
    static const QRegularExpression statusPattern(
        QStringLiteral("WT_CONPTY_WAIT_CONTROL_WRITE ok=(\\d+) written=(\\d+) expected=(\\d+) error=(\\d+)"));
    const auto match = statusPattern.match(QString::fromLatin1(captured));
    if (!match.hasMatch())
        return {};
    bool okValue = false;
    bool writtenOk = false;
    bool expectedOk = false;
    bool errorOk = false;
    const quint32 ok = match.captured(1).toUInt(&okValue);
    const quint32 written = match.captured(2).toUInt(&writtenOk);
    const quint32 expected = match.captured(3).toUInt(&expectedOk);
    const quint32 error = match.captured(4).toUInt(&errorOk);
    return {okValue && writtenOk && expectedOk && errorOk,
            ok == 1, written, expected, error};
}

bool runScenario(const Scenario &scenario, const QString &workingDirectory)
{
    auto events = std::make_shared<EventLog>();
    auto capture = std::make_shared<Capture>();
    const ConPtyApi api = conPtyApi();
    HANDLE inputRead = INVALID_HANDLE_VALUE;
    HANDLE inputWrite = INVALID_HANDLE_VALUE;
    HANDLE outputRead = INVALID_HANDLE_VALUE;
    HANDLE outputWrite = INVALID_HANDLE_VALUE;
    HANDLE process = nullptr;
    HANDLE primaryThread = nullptr;
    HANDLE job = nullptr;
    HPCON console = nullptr;
    PPROC_THREAD_ATTRIBUTE_LIST attributes = nullptr;
    std::vector<unsigned char> attributeStorage;
    std::thread outputPump;
    std::thread closeThread;
    bool failed = false;

    const auto recordFailure = [&](const QString &stage, DWORD error) {
        events->add(QStringLiteral("%1:failed winerr=%2").arg(stage).arg(error));
        failed = true;
    };
    const auto closeHandle = [](HANDLE &handle) {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    };
    auto printResult = [&] {
        if (outputPump.joinable()) {
            if (capture->eof.load(std::memory_order_acquire))
                outputPump.join();
            else
                outputPump.detach();
        }
        if (closeThread.joinable()) {
            // ClosePseudoConsole is allowed to outlive this diagnostic process;
            // never block the test indefinitely on a platform close call.
            closeThread.detach();
        }
        QByteArray raw;
        {
            std::lock_guard<std::mutex> lock(capture->mutex);
            raw = capture->bytes;
        }
        const QByteArray expectedMarker("WT_CONPTY_WAIT_CONTROL_STARTED");
        const bool markerFound = raw.contains(expectedMarker);
        const ControlWriteStatus writeStatus = controlWriteStatus(raw);
        if (scenario.controlChild) {
            events->add(QStringLiteral("control-marker=%1 expected-token-bytes=%2; child-WriteFile-present=%3 success=%4 written=%5 expected=%6 getLastError=%7")
                .arg(markerFound ? QStringLiteral("matched") : QStringLiteral("not-matched"))
                .arg(expectedMarker.size())
                .arg(writeStatus.present ? 1 : 0)
                .arg(writeStatus.succeeded ? 1 : 0)
                .arg(writeStatus.written)
                .arg(writeStatus.expected)
                .arg(writeStatus.error));
        }
        std::cout << "\n=== ConPTY launch diagnostic: "
                  << scenario.label.toUtf8().constData() << " ===\n";
        for (const QString &line : events->snapshot())
            std::cout << line.toUtf8().constData() << '\n';
        std::cout << "captured-output-bytes=" << raw.size()
                  << " output-received=" << (raw.isEmpty() ? "no" : "yes")
                  << " fixed-control-marker="
                  << (scenario.controlChild ? (markerFound ? "matched" : "not-matched") : "not-applicable")
                  << "\n"
                  << "=== end diagnostic ===\n" << std::flush;
        return !scenario.controlChild || (markerFound && writeStatus.present
            && writeStatus.succeeded && writeStatus.written == writeStatus.expected
            && writeStatus.error == ERROR_SUCCESS);
    };
    const auto cleanupBeforePumps = [&] {
        if (attributes)
            DeleteProcThreadAttributeList(attributes);
        closeHandle(inputRead);
        closeHandle(inputWrite);
        closeHandle(outputRead);
        closeHandle(outputWrite);
        if (process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
            TerminateProcess(process, 1);
        if (process)
            WaitForSingleObject(process, 5000);
        if (console && api.close)
            api.close(console);
        closeHandle(primaryThread);
        closeHandle(process);
        closeHandle(job);
    };

    events->add(QStringLiteral("scenario:start control=%1 job=%2 env=application-compatible-built-block")
        .arg(scenario.controlChild ? 1 : 0).arg(scenario.withJob ? 1 : 0));
    if (!api.create || !api.close) {
        recordFailure(QStringLiteral("conpty-api"), ERROR_PROC_NOT_FOUND);
        printResult();
        return false;
    }
    if (!CreatePipe(&inputRead, &inputWrite, nullptr, 64 * 1024)
        || !CreatePipe(&outputRead, &outputWrite, nullptr, 64 * 1024)) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("pipe-create"), error);
        cleanupBeforePumps();
        printResult();
        return false;
    }
    events->add(QStringLiteral("pipe-create:done inheritHandles=0 buffer=65536"));
    COORD size{80, 24};
    const HRESULT createdConsole = api.create(size, inputRead, outputWrite, 0, &console);
    if (FAILED(createdConsole)) {
        recordFailure(QStringLiteral("pseudoconsole-create-hr"), static_cast<DWORD>(createdConsole));
        cleanupBeforePumps();
        printResult();
        return false;
    }
    events->add(QStringLiteral("pseudoconsole-create:done"));

    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    attributeStorage.resize(attributeBytes);
    attributes = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("attribute-list-init"), error);
        cleanupBeforePumps();
        printResult();
        return false;
    }
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   console, sizeof(HPCON), nullptr, nullptr)) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("attribute-console"), error);
        cleanupBeforePumps();
        printResult();
        return false;
    }
    events->add(QStringLiteral("startup-attribute:pseudoconsole=done"));

    QStringList arguments = scenario.arguments;
    if (scenario.controlChild)
        arguments << QStringLiteral("--diagnostic-hold-ms") << QStringLiteral("5000");
    const std::wstring commandLine = makeCommandLine(scenario.executable, arguments);
    events->add(QStringLiteral("executable=%1")
        .arg(QDir::toNativeSeparators(scenario.executable)));
    events->add(QStringLiteral("arguments=%1")
        .arg(arguments.join(QLatin1Char(' '))));
    events->add(QStringLiteral("command-line=%1").arg(wideString(commandLine)));
    events->add(QStringLiteral("cwd=%1").arg(QDir::toNativeSeparators(workingDirectory)));

    QString builtNames;
    std::vector<wchar_t> environmentBlock = makeApplicationEnvironmentBlock(&builtNames);
    events->add(QStringLiteral("environment-mode=app-compatible-built-block variable-names=%1")
        .arg(builtNames));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION processInfo{};
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    events->add(QStringLiteral("CreateProcessW:start suspended=1 inheritHandles=0"));
    const BOOL processCreated = CreateProcessW(scenario.executable.toStdWString().c_str(),
        mutableCommand.data(), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
        environmentBlock.data(),
        workingDirectory.toStdWString().c_str(), &startup.StartupInfo, &processInfo);
    DeleteProcThreadAttributeList(attributes);
    attributes = nullptr;
    if (!processCreated) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("CreateProcessW"), error);
        cleanupBeforePumps();
        printResult();
        return false;
    }
    process = processInfo.hProcess;
    primaryThread = processInfo.hThread;
    events->add(QStringLiteral("CreateProcessW:done pid=%1")
        .arg(processInfo.dwProcessId));
    closeHandle(inputRead);
    closeHandle(outputWrite);
    events->add(QStringLiteral("parent-conpty-endpoints:closed"));

    if (scenario.withJob) {
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("job-create"), error);
            cleanupBeforePumps();
            printResult();
            return false;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                     &limits, sizeof(limits))
            || !AssignProcessToJobObject(job, process)) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("job-assign-or-configure"), error);
            cleanupBeforePumps();
            printResult();
            return false;
        }
        events->add(QStringLiteral("job-assign:done kill-on-close=1"));
    } else {
        events->add(QStringLiteral("job-assign:skipped"));
    }
    const DWORD resumeCount = ResumeThread(primaryThread);
    if (resumeCount == static_cast<DWORD>(-1)) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("ResumeThread"), error);
        cleanupBeforePumps();
        printResult();
        return false;
    }
    events->add(QStringLiteral("ResumeThread:done previous-count=%1").arg(resumeCount));

    auto outputHandle = std::make_shared<HANDLE>(outputRead);
    outputRead = INVALID_HANDLE_VALUE;
    outputPump = std::thread([capture, events, outputHandle] {
        events->add(QStringLiteral("output-pump:start"));
        char buffer[4096];
        for (;;) {
            DWORD bytes = 0;
            const BOOL ok = ReadFile(*outputHandle, buffer, sizeof(buffer), &bytes, nullptr);
            if (ok && bytes > 0) {
                std::lock_guard<std::mutex> lock(capture->mutex);
                capture->bytes.append(buffer, static_cast<int>(bytes));
                continue;
            }
            const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
            capture->readError.store(error, std::memory_order_release);
            capture->eof.store(true, std::memory_order_release);
            events->add(QStringLiteral("output-pump:read-ended ok=%1 bytes=%2 winerr=%3")
                .arg(ok ? 1 : 0).arg(bytes).arg(error));
            break;
        }
        CloseHandle(*outputHandle);
        *outputHandle = INVALID_HANDLE_VALUE;
        events->add(QStringLiteral("output-pump:done"));
    });

    const auto observeStarted = Clock::now();
    bool reportedAlive = false;
    while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - observeStarted).count()
           < scenario.observeMs) {
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
            break;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
            - observeStarted).count();
        if (!reportedAlive && elapsed >= 300) {
            events->add(QStringLiteral("process-observation:alive-at-%1ms").arg(elapsed));
            reportedAlive = true;
        }
        Sleep(10);
    }
    const bool exitedBeforeClose = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    DWORD observedExitCode = STILL_ACTIVE;
    if (exitedBeforeClose) {
        GetExitCodeProcess(process, &observedExitCode);
        events->add(QStringLiteral("process-exit:observed code=%1 elapsed-ms=%2")
            .arg(observedExitCode)
            .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - observeStarted).count()));
    }
    events->add(QStringLiteral("observation-result=%1 exit-code=%2 elapsed-ms=%3")
        .arg(exitedBeforeClose ? QStringLiteral("exited") : QStringLiteral("alive"))
        .arg(observedExitCode)
        .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - observeStarted).count()));

    events->add(QStringLiteral("ClosePseudoConsole:request"));
    closeThread = std::thread([events, api, console] {
        events->add(QStringLiteral("ClosePseudoConsole:start"));
        api.close(console);
        events->add(QStringLiteral("ClosePseudoConsole:return"));
    });
    console = nullptr;

    if (!exitedBeforeClose) {
        const DWORD grace = WaitForSingleObject(process, 1000);
        if (grace == WAIT_TIMEOUT) {
            events->add(QStringLiteral("process-cleanup:terminate-after-close-grace"));
            if (scenario.withJob) {
                if (!TerminateJobObject(job, 1))
                    events->add(QStringLiteral("TerminateJobObject:failed winerr=%1").arg(GetLastError()));
            } else if (!TerminateProcess(process, 1)) {
                events->add(QStringLiteral("TerminateProcess:failed winerr=%1").arg(GetLastError()));
            }
        }
    }
    const DWORD processWait = WaitForSingleObject(process, 5000);
    if (processWait == WAIT_OBJECT_0) {
        DWORD exitCode = STILL_ACTIVE;
        GetExitCodeProcess(process, &exitCode);
        events->add(QStringLiteral("process-wait:exited code=%1").arg(exitCode));
    } else {
        events->add(QStringLiteral("process-wait:timeout result=%1").arg(processWait));
        failed = true;
    }

    const auto closeWaitStarted = Clock::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - closeWaitStarted).count()
           < 6000) {
        const QStringList lines = events->snapshot();
        if (lines.join(QLatin1Char('\n')).contains(QStringLiteral("ClosePseudoConsole:return")))
            break;
        Sleep(10);
    }
    const bool closeReturned = events->snapshot().join(QLatin1Char('\n'))
        .contains(QStringLiteral("ClosePseudoConsole:return"));
    if (closeReturned)
        closeThread.join();
    else {
        events->add(QStringLiteral("ClosePseudoConsole:still-pending-at-6000ms"));
        closeThread.detach();
        failed = true;
    }

    const auto eofWaitStarted = Clock::now();
    while (!capture->eof.load(std::memory_order_acquire)
           && std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - eofWaitStarted).count()
                < 6000)
        Sleep(10);
    if (capture->eof.load(std::memory_order_acquire)) {
        outputPump.join();
        events->add(QStringLiteral("output-pump:eof-observed"));
    } else {
        events->add(QStringLiteral("output-pump:eof-timeout-at-6000ms"));
        outputPump.detach();
        failed = true;
    }
    closeHandle(primaryThread);
    closeHandle(process);
    closeHandle(job);

    if (scenario.controlChild && !reportedAlive) {
        events->add(QStringLiteral("CONTROL-FAIL:waiting child was not observed alive at 300ms"));
        failed = true;
    } else if (scenario.controlChild) {
        events->add(QStringLiteral("CONTROL-PASS:waiting child survived beyond 300ms"));
    }
    const bool markerPassed = printResult();
    return !failed && markerPassed;
}

QString currentExecutablePath()
{
    std::vector<wchar_t> buffer(32768);
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return count > 0 && count < buffer.size()
        ? QString::fromWCharArray(buffer.data(), static_cast<int>(count)) : QString();
}
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::string(argv[1]) == "--diagnostic-hold-ms") {
        const int duration = std::max(1, std::atoi(argv[2]));
        constexpr char marker[] = "WT_CONPTY_WAIT_CONTROL_STARTED\r\n";
        DWORD written = 0;
        SetLastError(ERROR_SUCCESS);
        const BOOL writeOk = WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), marker,
                                       sizeof(marker) - 1, &written, nullptr);
        const DWORD writeError = writeOk ? ERROR_SUCCESS : GetLastError();
        char status[160]{};
        const int statusLength = std::snprintf(status, sizeof(status),
            "WT_CONPTY_WAIT_CONTROL_WRITE ok=%u written=%lu expected=%lu error=%lu\r\n",
            writeOk ? 1u : 0u, static_cast<unsigned long>(written),
            static_cast<unsigned long>(sizeof(marker) - 1),
            static_cast<unsigned long>(writeError));
        DWORD statusWritten = 0;
        if (statusLength > 0 && static_cast<size_t>(statusLength) < sizeof(status))
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), status,
                      static_cast<DWORD>(statusLength), &statusWritten, nullptr);
        Sleep(static_cast<DWORD>(duration));
        return 0;
    }

    QCoreApplication app(argc, argv);
    const QString self = currentExecutablePath();
    const QString cwd = QDir::currentPath();
    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    const QString cmd = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    std::cout << "ConPTY launch diagnostic metadata: "
              << "HKLM AutoRun " << registryAutoRunPresence(HKEY_LOCAL_MACHINE, L"HKLM").toUtf8().constData()
              << "; HKCU AutoRun " << registryAutoRunPresence(HKEY_CURRENT_USER, L"HKCU").toUtf8().constData()
              << '\n';
    if (!pwsh.isEmpty())
        std::cout << "PowerShell profile paths/existence (contents never read): "
                  << pwshProfileSummary(pwsh).toUtf8().constData() << '\n';
    else
        std::cout << "PowerShell profile paths unavailable: pwsh.exe not found\n";

    QTemporaryDir temp;
    if (!temp.isValid()) {
        std::cerr << "FAIL: could not create diagnostic working directory\n";
        return 1;
    }
    const QString diagnosticCwd = temp.path();
    std::vector<Scenario> scenarios;
    scenarios.push_back({QStringLiteral("control-child/no-job"), self, {}, true, false, 800});
    scenarios.push_back({QStringLiteral("control-child/job"), self, {}, true, true, 800});
    if (!pwsh.isEmpty()) {
        scenarios.push_back({QStringLiteral("pwsh/current/job/built-env"), pwsh,
                             {QStringLiteral("-NoLogo"), QStringLiteral("-NoExit")}, false, true, 1400});
        scenarios.push_back({QStringLiteral("pwsh/no-profile/job/built-env"), pwsh,
                             {QStringLiteral("-NoProfile"), QStringLiteral("-NoLogo"), QStringLiteral("-NoExit")}, false, true, 1400});
    } else {
        std::cout << "SKIP: pwsh.exe not installed; PowerShell scenarios unavailable\n";
    }
    if (!cmd.isEmpty()) {
        scenarios.push_back({QStringLiteral("cmd/current/job/built-env"), cmd, {}, false, true, 1400});
        scenarios.push_back({QStringLiteral("cmd/disable-autorun/job/built-env"), cmd,
                             {QStringLiteral("/D"), QStringLiteral("/K"),
                              QStringLiteral("echo WT_CMD_DIAGNOSTIC_READY")}, false, true, 1400});
    } else {
        std::cout << "FAIL: cmd.exe not found\n";
        return 1;
    }

    bool allControlsPassed = true;
    bool allHarnessRunsPassed = true;
    for (const Scenario &scenario : scenarios) {
        const bool passed = runScenario(scenario, diagnosticCwd);
        if (!passed)
            allHarnessRunsPassed = false;
        if (scenario.controlChild && !passed)
            allControlsPassed = false;
    }
    if (!allHarnessRunsPassed) {
        std::cerr << "FAIL: one or more ConPTY diagnostic scenarios failed to create, drain, or close cleanly\n";
        return 1;
    }
    if (!allControlsPassed) {
        std::cerr << "FAIL: deterministic waiting-child control did not survive in every job mode\n";
        return 1;
    }
    std::cout << "Diagnostic matrix complete. Shell early-exit outcomes are observational, not pass/fail fixes.\n";
    return 0;
}
