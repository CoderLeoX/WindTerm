#include "WindowsFileIoEtwCapture.h"

#include <QDir>
#include <QStandardPaths>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <tdh.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

constexpr ULONG MaxTraceEvents = 8192;
constexpr size_t MaxPendingCreates = 128;
constexpr size_t MaxFailureRecords = 16;
constexpr ULONG MaxPropertyBytes = 64 * 1024;
constexpr qint64 MaxCaptureMilliseconds = 2500;
constexpr ULONG TraceBufferKilobytes = 64;
constexpr ULONG RequestedMinimumBuffers = 2;
constexpr ULONG RequestedMaximumBuffers = 4;

// Microsoft-Windows-Kernel-File / legacy FileIo provider GUID.
const GUID FileIoProviderGuid = {
    0x90cbdc39, 0x4a3e, 0x11d1, {0x84, 0xf4, 0x00, 0x00, 0xf8, 0x04, 0x64, 0xe3}
};

struct PendingCreate {
    QString safePathClass;
};

struct FailureRecord {
    quint32 processId = 0;
    quint32 status = 0;
    QString safePathClass;
};

struct TraceState;
EVENT_TRACE_PROPERTIES *properties(TraceState &state);

struct TraceState {
    std::wstring loggerName;
    std::vector<ULONG_PTR> propertiesStorage;
    TRACEHANDLE sessionHandle = 0;
    TRACEHANDLE consumerHandle = INVALID_PROCESSTRACE_HANDLE;
    std::thread consumerThread;
    std::thread deadlineThread;
    HANDLE stopConsumerEvent = nullptr;
    std::atomic<quint32> targetProcessId{0};
    std::atomic<ULONG> eventsSeen{0};
    std::atomic<ULONG> targetCreateEvents{0};
    std::atomic<ULONG> correlatedCreateResults{0};
    std::atomic<ULONG> callbackEventsLost{0};
    std::atomic<bool> eventLimitExceeded{false};
    std::atomic<bool> parseFailed{false};
    std::atomic<bool> bufferLossReported{false};
    std::atomic<ULONG> processTraceStatus{ERROR_IO_PENDING};
    std::atomic<bool> processTraceDone{false};
    std::atomic<bool> captureDeadlineExpired{false};
    mutable std::mutex dataMutex;
    mutable std::mutex stopMutex;
    std::unordered_map<quint64, PendingCreate> pending;
    std::vector<FailureRecord> failures;
    ULONG startStatus = ERROR_IO_PENDING;
    ULONG bufferQueryStatus = ERROR_IO_PENDING;
    ULONG openStatus = ERROR_IO_PENDING;
    ULONG stopStatus = ERROR_IO_PENDING;
    ULONG eventsLost = 0;
    ULONG logBuffersLost = 0;
    ULONG realtimeBuffersLost = 0;
    ULONG actualBufferSizeKb = 0;
    ULONG actualMinimumBuffers = 0;
    ULONG actualMaximumBuffers = 0;
    ULONG actualNumberOfBuffers = 0;
    quint32 targetPid = 0;
    bool startAttempted = false;
    bool ownsSession = false;
    bool sessionCreated = false;
    bool consumerOpened = false;
    bool finished = false;
    bool consumerJoinTimedOut = false;
    bool deadlineThreadDetached = false;
    bool unresolvedCreates = false;
    bool noPerProcessorBuffering = false;
    bool bufferConfigurationAccepted = false;
    bool captureStopRecorded = false;
    qint64 captureWindowElapsedMs = -1;
    qint64 startToFinishElapsedMs = -1;
    qint64 stopToFinishElapsedMs = -1;
    Clock::time_point captureStarted{};
    QString windowsDirectory;
    QString systemDirectory;
    QString tempDirectory;
    QString profileDirectory;

    ~TraceState()
    {
        if (ownsSession && sessionHandle != 0) {
            std::lock_guard<std::mutex> lock(stopMutex);
            if (ownsSession && sessionHandle != 0) {
                auto *props = properties(*this);
                const ULONG status = ControlTraceW(sessionHandle, loggerName.c_str(),
                    props, EVENT_TRACE_CONTROL_STOP);
                if (status == ERROR_SUCCESS) {
                    ownsSession = false;
                    sessionHandle = 0;
                } else {
                    std::fprintf(stderr,
                        "file-io-etw-cleanup: final-stop=failed status=%lu session-may-remain=1\n",
                        static_cast<unsigned long>(status));
                }
            }
        }
        if (stopConsumerEvent)
            CloseHandle(stopConsumerEvent);
    }
};

EVENT_TRACE_PROPERTIES *properties(TraceState &state)
{
    return state.propertiesStorage.empty() ? nullptr
        : reinterpret_cast<EVENT_TRACE_PROPERTIES *>(state.propertiesStorage.data());
}

QString normalizedWindowsPath(QString path)
{
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (path.startsWith(QStringLiteral("\\??\\"), Qt::CaseInsensitive)
        || path.startsWith(QStringLiteral("\\\\?\\"), Qt::CaseInsensitive))
        path.remove(0, 4);
    path = QDir::cleanPath(path);
    // QDir uses slash separators in cleaned paths; normalize back to the form
    // used by the prefix-boundary checks below.
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return path;
}

bool isPathAtOrBelow(const QString &path, const QString &root, QString *relative = nullptr)
{
    if (path.isEmpty() || root.isEmpty())
        return false;
    const QString cleanPath = normalizedWindowsPath(path);
    const QString cleanRoot = normalizedWindowsPath(root);
    if (cleanPath.compare(cleanRoot, Qt::CaseInsensitive) == 0) {
        if (relative)
            relative->clear();
        return true;
    }
    QString prefix = cleanRoot;
    if (!prefix.endsWith(QLatin1Char('\\')))
        prefix += QLatin1Char('\\');
    if (!cleanPath.startsWith(prefix, Qt::CaseInsensitive))
        return false;
    if (relative)
        *relative = cleanPath.mid(prefix.size());
    return true;
}

QString classifyPathWithoutDisclosingIt(const TraceState &state, const std::wstring &rawPath)
{
    QString path = normalizedWindowsPath(QString::fromWCharArray(rawPath.data(),
        static_cast<int>(rawPath.size())));
    if (isPathAtOrBelow(path, state.systemDirectory)
        || path.startsWith(QStringLiteral("\\SystemRoot\\System32\\"), Qt::CaseInsensitive))
        return QStringLiteral("system-dir");
    if (isPathAtOrBelow(path, state.windowsDirectory))
        return QStringLiteral("windows-root");
    if (isPathAtOrBelow(path, state.profileDirectory))
        return QStringLiteral("user-profile");
    if (isPathAtOrBelow(path, state.tempDirectory))
        return QStringLiteral("temporary-directory");
    return QStringLiteral("unclassified");
}

QString formatFailureRecordLine(size_t index, const FailureRecord &failure)
{
    return QStringLiteral("file-io-etw-failure: index=%1 target-pid=%2 irp-correlated=1 "
                          "operation=create path-class=%3 ntstatus=0x%4")
        .arg(index + 1).arg(failure.processId).arg(failure.safePathClass)
        .arg(failure.status, 8, 16, QLatin1Char('0'));
}

QString privacyRedactionVectorResult()
{
    TraceState state;
    state.systemDirectory = QStringLiteral("C:\\Windows\\System32");
    const std::array<std::wstring, 2> paths{
        L"C:\\Windows\\System32\\ETW_SAFE_LEAF_SENTINEL_7F3A.exe",
        L"C:\\Windows\\System32\\private name with spaces and symbols!"
    };
    for (size_t index = 0; index < paths.size(); ++index) {
        const QString pathClass = classifyPathWithoutDisclosingIt(state, paths[index]);
        const FailureRecord failure{1234, 0xc0000034u, pathClass};
        const QString output = formatFailureRecordLine(index, failure);
        const bool expectedClass = pathClass == QStringLiteral("system-dir");
        const bool sentinelLeaked = output.contains(QStringLiteral("ETW_SAFE_LEAF_SENTINEL_7F3A"),
                                                     Qt::CaseInsensitive);
        const bool privateNameLeaked = output.contains(QStringLiteral("private name with spaces"),
                                                        Qt::CaseInsensitive);
        if (!expectedClass || sentinelLeaked || privateNameLeaked) {
            // Never include either input path or filename in this diagnostic.
            return QStringLiteral("case=%1 system-class=%2 sentinel-leak=%3 private-name-leak=%4")
                .arg(index + 1).arg(expectedClass ? 1 : 0).arg(sentinelLeaked ? 1 : 0)
                .arg(privateNameLeaked ? 1 : 0);
        }
    }
    return QStringLiteral("pass");
}

bool getProperty(PEVENT_RECORD event, const wchar_t *propertyName,
                 std::vector<BYTE> *value)
{
    if (!event || !propertyName || !value)
        return false;
    PROPERTY_DATA_DESCRIPTOR descriptor{};
    descriptor.PropertyName = reinterpret_cast<ULONGLONG>(propertyName);
    descriptor.ArrayIndex = ULONG_MAX;
    ULONG size = 0;
    if (TdhGetPropertySize(event, 0, nullptr, 1, &descriptor, &size) != ERROR_SUCCESS
        || size == 0 || size > MaxPropertyBytes)
        return false;
    value->resize(size);
    return TdhGetProperty(event, 0, nullptr, 1, &descriptor, size, value->data())
        == ERROR_SUCCESS;
}

bool getUnsignedProperty(PEVENT_RECORD event, const wchar_t *propertyName, quint64 *result)
{
    std::vector<BYTE> value;
    if (!getProperty(event, propertyName, &value)
        || (value.size() != sizeof(ULONG) && value.size() != sizeof(ULONGLONG)))
        return false;
    quint64 number = 0;
    std::memcpy(&number, value.data(), value.size());
    *result = number;
    return true;
}

bool getStringProperty(PEVENT_RECORD event, const wchar_t *propertyName,
                       std::wstring *result)
{
    std::vector<BYTE> value;
    if (!getProperty(event, propertyName, &value) || value.size() < sizeof(wchar_t)
        || value.size() % sizeof(wchar_t) != 0)
        return false;
    const auto *characters = reinterpret_cast<const wchar_t *>(value.data());
    const size_t count = value.size() / sizeof(wchar_t);
    size_t length = 0;
    while (length < count && characters[length] != L'\0')
        ++length;
    if (length == count)
        return false;
    result->assign(characters, length);
    return true;
}

void stopOwnedSession(TraceState &state)
{
    std::lock_guard<std::mutex> lock(state.stopMutex);
    if (!state.ownsSession || state.sessionHandle == 0)
        return;
    if (!state.captureStopRecorded) {
        state.captureWindowElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - state.captureStarted).count();
        state.captureStopRecorded = true;
    }
    auto *props = properties(state);
    state.stopStatus = ControlTraceW(state.sessionHandle, state.loggerName.c_str(),
        props, EVENT_TRACE_CONTROL_STOP);
    if (props) {
        state.eventsLost = std::max(state.eventsLost, props->EventsLost);
        state.logBuffersLost = std::max(state.logBuffersLost, props->LogBuffersLost);
        state.realtimeBuffersLost = std::max(state.realtimeBuffersLost, props->RealTimeBuffersLost);
    }
    if (state.stopStatus == ERROR_SUCCESS) {
        state.sessionHandle = 0;
        state.ownsSession = false;
    }
}

VOID WINAPI eventRecordCallback(PEVENT_RECORD event)
{
    if (!event || !event->UserContext)
        return;
    auto *state = static_cast<TraceState *>(event->UserContext);
    if (state->eventLimitExceeded.load(std::memory_order_acquire))
        return;
    const ULONG seen = state->eventsSeen.fetch_add(1, std::memory_order_relaxed) + 1;
    if (seen > MaxTraceEvents) {
        state->eventLimitExceeded.store(true, std::memory_order_release);
        return;
    }
    if (!IsEqualGUID(event->EventHeader.ProviderId, FileIoProviderGuid))
        return;

    const USHORT eventId = event->EventHeader.EventDescriptor.Id;
    const UCHAR opcode = event->EventHeader.EventDescriptor.Opcode;
    const DWORD targetPid = state->targetProcessId.load(std::memory_order_acquire);
    if (targetPid == 0)
        return;

    try {
        if ((eventId == 64 || opcode == 64)
            && event->EventHeader.ProcessId == targetPid) {
            quint64 irp = 0;
            std::wstring path;
            if (!getUnsignedProperty(event, L"IrpPtr", &irp)
                || !getStringProperty(event, L"OpenPath", &path) || irp == 0) {
                state->parseFailed.store(true, std::memory_order_release);
                return;
            }
            const QString safeClass = classifyPathWithoutDisclosingIt(*state, path);
            state->targetCreateEvents.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(state->dataMutex);
            if (state->pending.size() >= MaxPendingCreates
                || !state->pending.emplace(irp, PendingCreate{safeClass}).second) {
                state->parseFailed.store(true, std::memory_order_release);
                return;
            }
            return;
        }
        if (eventId == 76 || opcode == 76) {
            quint64 irp = 0;
            quint64 status = 0;
            if (!getUnsignedProperty(event, L"IrpPtr", &irp)
                || !getUnsignedProperty(event, L"NtStatus", &status)) {
                // OpEnd events are system-wide; only a matching target IRP matters.
                return;
            }
            std::lock_guard<std::mutex> lock(state->dataMutex);
            const auto found = state->pending.find(irp);
            if (found == state->pending.end())
                return;
            const QString safePathClass = found->second.safePathClass;
            state->pending.erase(found);
            state->correlatedCreateResults.fetch_add(1, std::memory_order_relaxed);
            if (static_cast<LONG>(static_cast<ULONG>(status)) < 0) {
                if (state->failures.size() < MaxFailureRecords) {
                    state->failures.push_back(FailureRecord{
                        static_cast<quint32>(targetPid), static_cast<quint32>(status), safePathClass});
                } else {
                    state->parseFailed.store(true, std::memory_order_release);
                }
            }
        }
    } catch (...) {
        state->parseFailed.store(true, std::memory_order_release);
    }
}

ULONG WINAPI bufferCallback(PEVENT_TRACE_LOGFILEW logfile)
{
    if (!logfile || !logfile->Context)
        return TRUE;
    auto *state = static_cast<TraceState *>(logfile->Context);
    const ULONG lost = logfile->LogfileHeader.EventsLost;
    if (lost != 0) {
        state->callbackEventsLost.store(lost, std::memory_order_release);
        state->bufferLossReported.store(true, std::memory_order_release);
    }
    return TRUE;
}

} // namespace

struct WindowsFileIoEtwCapture::State : TraceState {};

QString WindowsFileIoEtwCapture::privacyRedactionVectorResultForTests()
{
    return privacyRedactionVectorResult();
}

WindowsFileIoEtwCapture::WindowsFileIoEtwCapture() : m_state(std::make_shared<State>())
{
    std::vector<wchar_t> buffer(32768);
    UINT length = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
    if (length > 0 && length < buffer.size())
        m_state->windowsDirectory = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
    length = GetSystemDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
    if (length > 0 && length < buffer.size())
        m_state->systemDirectory = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
    m_state->tempDirectory = QDir::tempPath();
    m_state->profileDirectory = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
}

WindowsFileIoEtwCapture::~WindowsFileIoEtwCapture()
{
    finish();
}

bool WindowsFileIoEtwCapture::start()
{
    auto &state = *m_state;
    if (state.startAttempted)
        return state.ownsSession && state.consumerOpened;
    state.startAttempted = true;
    state.captureStarted = Clock::now();

    state.stopConsumerEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!state.stopConsumerEvent) {
        state.startStatus = GetLastError();
        return false;
    }
    GUID sessionGuid{};
    const HRESULT guidResult = CoCreateGuid(&sessionGuid);
    if (FAILED(guidResult)) {
        state.startStatus = HRESULT_CODE(guidResult);
        return false;
    }
    state.loggerName = L"TerminalCmdFileIo-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64());

    constexpr size_t loggerNameCharacters = 128;
    const size_t propertyBytes = sizeof(EVENT_TRACE_PROPERTIES)
        + loggerNameCharacters * sizeof(wchar_t);
    try {
        state.propertiesStorage.resize((propertyBytes + sizeof(ULONG_PTR) - 1)
                                       / sizeof(ULONG_PTR));
    } catch (...) {
        state.startStatus = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    auto *props = properties(state);
    std::memset(props, 0, state.propertiesStorage.size() * sizeof(ULONG_PTR));
    props->Wnode.BufferSize = static_cast<ULONG>(propertyBytes);
    props->Wnode.Guid = sessionGuid;
    props->Wnode.ClientContext = 1; // QPC timestamps
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->BufferSize = TraceBufferKilobytes;
    props->MinimumBuffers = RequestedMinimumBuffers;
    props->MaximumBuffers = RequestedMaximumBuffers;
    props->FlushTimer = 1;
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE
        | EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
    props->EnableFlags = EVENT_TRACE_FLAG_FILE_IO | EVENT_TRACE_FLAG_FILE_IO_INIT
        | EVENT_TRACE_FLAG_NO_SYSCONFIG;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    auto *storedName = reinterpret_cast<wchar_t *>(
        reinterpret_cast<BYTE *>(props) + props->LoggerNameOffset);
    if (wcscpy_s(storedName, loggerNameCharacters, state.loggerName.c_str()) != 0) {
        state.startStatus = ERROR_INVALID_PARAMETER;
        return false;
    }

    state.startStatus = StartTraceW(&state.sessionHandle, state.loggerName.c_str(), props);
    if (state.startStatus != ERROR_SUCCESS)
        return false; // Never query, update, or stop a session we did not create.
    state.ownsSession = true;
    state.sessionCreated = true;

    // A query records the configuration ETW accepted; reject evidence if the
    // system adjusted the requested buffer limits outside this diagnostic's bounds.
    props->LogFileNameOffset = 0;
    state.bufferQueryStatus = ControlTraceW(state.sessionHandle, state.loggerName.c_str(),
        props, EVENT_TRACE_CONTROL_QUERY);
    if (state.bufferQueryStatus != ERROR_SUCCESS) {
        finish();
        return false;
    }
    state.actualBufferSizeKb = props->BufferSize;
    state.actualMinimumBuffers = props->MinimumBuffers;
    state.actualMaximumBuffers = props->MaximumBuffers;
    state.actualNumberOfBuffers = props->NumberOfBuffers;
    state.noPerProcessorBuffering =
        (props->LogFileMode & EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING) != 0;
    state.bufferConfigurationAccepted = state.noPerProcessorBuffering
        && state.actualBufferSizeKb == TraceBufferKilobytes
        && state.actualMinimumBuffers == RequestedMinimumBuffers
        && state.actualMaximumBuffers == RequestedMaximumBuffers
        && state.actualNumberOfBuffers >= state.actualMinimumBuffers
        && state.actualNumberOfBuffers <= state.actualMaximumBuffers;
    if (!state.bufferConfigurationAccepted) {
        state.parseFailed.store(true, std::memory_order_release);
        finish();
        return false;
    }

    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = state.loggerName.data();
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logfile.EventRecordCallback = eventRecordCallback;
    logfile.BufferCallback = bufferCallback;
    logfile.Context = &state;
    state.consumerHandle = OpenTraceW(&logfile);
    if (state.consumerHandle == INVALID_PROCESSTRACE_HANDLE) {
        state.openStatus = GetLastError();
        finish();
        return false;
    }
    state.consumerOpened = true;
    state.openStatus = ERROR_SUCCESS;
    const TRACEHANDLE consumer = state.consumerHandle;
    const std::shared_ptr<State> sharedState = m_state;
    try {
        state.consumerThread = std::thread([sharedState, consumer] {
            TRACEHANDLE trace = consumer;
            const ULONG result = ProcessTrace(&trace, 1, nullptr, nullptr);
            sharedState->processTraceStatus.store(result, std::memory_order_release);
            sharedState->processTraceDone.store(true, std::memory_order_release);
        });
    } catch (...) {
        state.openStatus = ERROR_NOT_ENOUGH_MEMORY;
        finish();
        return false;
    }
    try {
        state.deadlineThread = std::thread([sharedState] {
            const auto deadline = sharedState->captureStarted
                + std::chrono::milliseconds(MaxCaptureMilliseconds);
            const auto remaining = deadline - Clock::now();
            const DWORD waitMs = remaining > Clock::duration::zero()
                ? static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    remaining).count()) : 0;
            const DWORD wait = WaitForSingleObject(sharedState->stopConsumerEvent, waitMs);
            if (wait == WAIT_TIMEOUT) {
                sharedState->captureDeadlineExpired.store(true, std::memory_order_release);
                stopOwnedSession(*sharedState);
            } else if (wait == WAIT_FAILED) {
                sharedState->parseFailed.store(true, std::memory_order_release);
            }
        });
    } catch (...) {
        state.parseFailed.store(true, std::memory_order_release);
        finish();
        return false;
    }
    return true;
}

void WindowsFileIoEtwCapture::setTargetProcessId(quint32 processId)
{
    m_state->targetPid = processId;
    m_state->targetProcessId.store(processId, std::memory_order_release);
}

void WindowsFileIoEtwCapture::finish()
{
    if (!m_state || m_state->finished)
        return;
    auto &state = *m_state;
    state.finished = true;
    if (state.stopConsumerEvent)
        SetEvent(state.stopConsumerEvent);
    stopOwnedSession(state);
    bool sessionStillOwned = false;
    {
        std::lock_guard<std::mutex> lock(state.stopMutex);
        sessionStillOwned = state.ownsSession;
    }
    if (sessionStillOwned)
        stopOwnedSession(state); // One bounded retry on the handle created by this observer.
    {
        std::lock_guard<std::mutex> lock(state.stopMutex);
        if (state.consumerHandle != INVALID_PROCESSTRACE_HANDLE) {
            const TRACEHANDLE consumer = state.consumerHandle;
            state.consumerHandle = INVALID_PROCESSTRACE_HANDLE;
            const ULONG closeStatus = CloseTrace(consumer);
            if (closeStatus != ERROR_SUCCESS && closeStatus != ERROR_CTX_CLOSE_PENDING)
                state.parseFailed.store(true, std::memory_order_release);
        }
    }
    if (state.consumerThread.joinable()) {
        const DWORD wait = WaitForSingleObject(state.consumerThread.native_handle(), 1500);
        if (wait == WAIT_OBJECT_0) {
            state.consumerThread.join();
        } else {
            state.consumerJoinTimedOut = true;
            state.consumerThread.detach(); // Callback state remains owned by the thread capture.
        }
    }
    if (state.deadlineThread.joinable()) {
        const DWORD wait = WaitForSingleObject(state.deadlineThread.native_handle(), 500);
        if (wait == WAIT_OBJECT_0) {
            state.deadlineThread.join();
        } else {
            state.consumerJoinTimedOut = true;
            state.deadlineThreadDetached = true;
            state.deadlineThread.detach();
        }
    }
    if (!state.deadlineThreadDetached && !state.deadlineThread.joinable()
        && state.stopConsumerEvent) {
        CloseHandle(state.stopConsumerEvent);
        state.stopConsumerEvent = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(state.dataMutex);
        state.unresolvedCreates = !state.pending.empty();
    }
    const Clock::time_point finishCompleted = Clock::now();
    if (state.startAttempted) {
        state.startToFinishElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            finishCompleted - state.captureStarted).count();
    }
    {
        std::lock_guard<std::mutex> lock(state.stopMutex);
        if (state.captureStopRecorded) {
            state.stopToFinishElapsedMs = std::max<qint64>(0,
                state.startToFinishElapsedMs - state.captureWindowElapsedMs);
        }
    }
}

QStringList WindowsFileIoEtwCapture::report() const
{
    const auto &state = *m_state;
    QStringList lines;
    std::vector<FailureRecord> failureSnapshot;
    size_t pendingCount = 0;
    {
        std::lock_guard<std::mutex> lock(state.dataMutex);
        failureSnapshot = state.failures;
        pendingCount = state.pending.size();
    }
    ULONG stopStatus = ERROR_IO_PENDING;
    ULONG bufferQueryStatus = ERROR_IO_PENDING;
    ULONG eventsLost = 0;
    ULONG logBuffersLost = 0;
    ULONG realtimeBuffersLost = 0;
    ULONG actualBufferSizeKb = 0;
    ULONG actualMinimumBuffers = 0;
    ULONG actualMaximumBuffers = 0;
    ULONG actualNumberOfBuffers = 0;
    bool sessionStillOwned = false;
    bool noPerProcessorBuffering = false;
    bool bufferConfigurationAccepted = false;
    qint64 captureWindowElapsedMs = -1;
    qint64 startToFinishElapsedMs = -1;
    qint64 stopToFinishElapsedMs = -1;
    {
        std::lock_guard<std::mutex> lock(state.stopMutex);
        stopStatus = state.stopStatus;
        bufferQueryStatus = state.bufferQueryStatus;
        eventsLost = state.eventsLost;
        logBuffersLost = state.logBuffersLost;
        realtimeBuffersLost = state.realtimeBuffersLost;
        sessionStillOwned = state.ownsSession;
        actualBufferSizeKb = state.actualBufferSizeKb;
        actualMinimumBuffers = state.actualMinimumBuffers;
        actualMaximumBuffers = state.actualMaximumBuffers;
        actualNumberOfBuffers = state.actualNumberOfBuffers;
        noPerProcessorBuffering = state.noPerProcessorBuffering;
        bufferConfigurationAccepted = state.bufferConfigurationAccepted;
        captureWindowElapsedMs = state.captureWindowElapsedMs;
        startToFinishElapsedMs = state.startToFinishElapsedMs;
        stopToFinishElapsedMs = state.stopToFinishElapsedMs;
    }
    const ULONG callbackLost = state.callbackEventsLost.load(std::memory_order_acquire);
    const quint32 targetCreates = state.targetCreateEvents.load(std::memory_order_acquire);
    const quint32 correlated = state.correlatedCreateResults.load(std::memory_order_acquire);
    const bool lost = callbackLost != 0 || eventsLost != 0
        || logBuffersLost != 0 || realtimeBuffersLost != 0;
    const bool valid = state.startAttempted && !sessionStillOwned
        && state.startStatus == ERROR_SUCCESS && state.openStatus == ERROR_SUCCESS
        && bufferQueryStatus == ERROR_SUCCESS && bufferConfigurationAccepted
        && stopStatus == ERROR_SUCCESS && state.processTraceDone.load(std::memory_order_acquire)
        && state.processTraceStatus.load(std::memory_order_acquire) == ERROR_SUCCESS
        && !state.consumerJoinTimedOut && !state.captureDeadlineExpired.load(std::memory_order_acquire)
        && captureWindowElapsedMs >= 0 && captureWindowElapsedMs <= MaxCaptureMilliseconds
        && !state.eventLimitExceeded.load(std::memory_order_acquire)
        && !state.parseFailed.load(std::memory_order_acquire) && !lost
        && targetCreates > 0 && correlated >= targetCreates && pendingCount == 0;
    QString reason = QStringLiteral("complete");
    if (!state.startAttempted)
        reason = QStringLiteral("not-started");
    else if (state.startStatus != ERROR_SUCCESS)
        reason = QStringLiteral("start-unavailable");
    else if (bufferQueryStatus != ERROR_SUCCESS || !bufferConfigurationAccepted)
        reason = QStringLiteral("etw-buffer-configuration-unverified");
    else if (state.openStatus != ERROR_SUCCESS)
        reason = QStringLiteral("consumer-open-failed");
    else if (stopStatus != ERROR_SUCCESS || sessionStillOwned)
        reason = QStringLiteral("owned-session-stop-failed");
    else if (state.consumerJoinTimedOut)
        reason = QStringLiteral("consumer-stop-timeout");
    else if (captureWindowElapsedMs > MaxCaptureMilliseconds)
        reason = QStringLiteral("capture-window-exceeded");
    else if (state.processTraceDone.load(std::memory_order_acquire)
             && state.processTraceStatus.load(std::memory_order_acquire) != ERROR_SUCCESS)
        reason = QStringLiteral("process-trace-failed");
    else if (state.captureDeadlineExpired.load(std::memory_order_acquire))
        reason = QStringLiteral("capture-deadline-fired");
    else if (lost)
        reason = QStringLiteral("etw-events-or-buffers-lost");
    else if (state.eventLimitExceeded.load(std::memory_order_acquire))
        reason = QStringLiteral("event-limit-exceeded");
    else if (state.parseFailed.load(std::memory_order_acquire))
        reason = QStringLiteral("bounded-parser-or-record-limit");
    else if (targetCreates == 0 || correlated < targetCreates || pendingCount != 0)
        reason = QStringLiteral("incomplete-target-irp-correlation");
    lines << QStringLiteral("file-io-etw: evidence=%1 reason=%2 session-created=%3 "
                           "owned-session-may-remain=%4 target-pid=%5 "
                           "capture-window-ms=%6 stop-to-finish-ms=%7 start-to-finish-ms=%8 "
                           "events=%9 target-create=%10 correlated=%11 failures=%12 "
                           "pending=%13 event-limit=%14 events-lost=%15 log-buffers-lost=%16 "
                           "realtime-buffers-lost=%17 raw-paths-logged=0 etl-written=0")
        .arg(valid ? QStringLiteral("valid") : QStringLiteral("invalid"))
        .arg(reason)
        .arg(state.sessionCreated ? 1 : 0)
        .arg(sessionStillOwned ? 1 : 0)
        .arg(state.targetPid)
        .arg(captureWindowElapsedMs)
        .arg(stopToFinishElapsedMs)
        .arg(startToFinishElapsedMs)
        .arg(state.eventsSeen.load(std::memory_order_acquire))
        .arg(targetCreates)
        .arg(correlated)
        .arg(static_cast<quint32>(failureSnapshot.size()))
        .arg(pendingCount != 0 ? 1 : 0)
        .arg(state.eventLimitExceeded.load(std::memory_order_acquire) ? 1 : 0)
        .arg(static_cast<quint64>(eventsLost) + callbackLost)
        .arg(logBuffersLost)
        .arg(realtimeBuffersLost);
    lines << QStringLiteral("file-io-etw-status: start=%1 buffer-query=%2 open=%3 stop=%4 "
                           "process-trace=%5 consumer-timeout=%6")
        .arg(state.startStatus).arg(bufferQueryStatus).arg(state.openStatus).arg(stopStatus)
        .arg(state.processTraceStatus.load(std::memory_order_acquire))
        .arg(state.consumerJoinTimedOut ? 1 : 0);
    lines << QStringLiteral("file-io-etw-buffers: mode-no-per-processor=%1 accepted=%2 "
                           "size-kb=%3 minimum=%4 maximum=%5 allocated=%6")
        .arg(noPerProcessorBuffering ? 1 : 0).arg(bufferConfigurationAccepted ? 1 : 0)
        .arg(actualBufferSizeKb).arg(actualMinimumBuffers).arg(actualMaximumBuffers)
        .arg(actualNumberOfBuffers);
    for (size_t index = 0; index < failureSnapshot.size(); ++index) {
        const FailureRecord &failure = failureSnapshot[index];
        lines << formatFailureRecordLine(index, failure);
    }
    return lines;
}
