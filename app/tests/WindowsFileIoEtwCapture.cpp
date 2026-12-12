#include "WindowsFileIoEtwCapture.h"

#include <QDir>
#include <QString>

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
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

constexpr ULONG ExpectedFileIoVersion = 2;
constexpr USHORT FileIoCreateOpcode = 64;
constexpr USHORT FileIoOpEndOpcode = 76;
constexpr ULONG MaxPrePidEvents = 8192;
constexpr ULONG MaxTargetPidEvents = 1024;
constexpr size_t MaxPendingCreates = 128;
constexpr size_t MaxFailureRecords = 16;
constexpr ULONG MaxPropertyBytes = 64 * 1024;
constexpr ULONG TraceBufferKilobytes = 64;
constexpr ULONG RequestedMaxBuffers = 4;
constexpr qint64 MaxCaptureMilliseconds = 2500;
constexpr quint64 MaxTraceBufferBytes =
    static_cast<quint64>(TraceBufferKilobytes) * 1024 * RequestedMaxBuffers;

// FileIo class GUID from the Windows ETW FileIo documentation.
const GUID FileIoGuid = {
    0x90cbdc39, 0x4a3e, 0x11d1, {0x84, 0xf4, 0x00, 0x00, 0xf8, 0x04, 0x64, 0xe3}
};

enum class PathCategory : quint8 {
    SystemDirectory,
    WindowsDirectory,
    UserProfile,
    Other
};

const char *categoryName(PathCategory category)
{
    switch (category) {
    case PathCategory::SystemDirectory: return "system-directory";
    case PathCategory::WindowsDirectory: return "windows-directory";
    case PathCategory::UserProfile: return "user-profile";
    case PathCategory::Other: return "other";
    }
    return "other";
}

struct PendingCreate {
    PathCategory category = PathCategory::Other;
};

struct FailureRecord {
    quint32 status = 0;
    PathCategory category = PathCategory::Other;
};

struct PropertyStorage {
    std::vector<ULONG_PTR> words;

    EVENT_TRACE_PROPERTIES *properties()
    {
        return words.empty() ? nullptr
            : reinterpret_cast<EVENT_TRACE_PROPERTIES *>(words.data());
    }

    bool initialize(const std::wstring &loggerName)
    {
        constexpr size_t NameCharacters = 128;
        const size_t bytes = sizeof(EVENT_TRACE_PROPERTIES) + NameCharacters * sizeof(wchar_t);
        try {
            words.assign((bytes + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR), 0);
        } catch (...) {
            return false;
        }
        auto *props = properties();
        if (!props)
            return false;
        props->Wnode.BufferSize = static_cast<ULONG>(words.size() * sizeof(ULONG_PTR));
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        auto *storedName = reinterpret_cast<wchar_t *>(
            reinterpret_cast<BYTE *>(props) + props->LoggerNameOffset);
        return wcscpy_s(storedName, NameCharacters, loggerName.c_str()) == 0;
    }
};

bool getProperty(PEVENT_RECORD event, const wchar_t *name, std::vector<BYTE> *value)
{
    if (!event || !name || !value)
        return false;
    PROPERTY_DATA_DESCRIPTOR descriptor{};
    descriptor.PropertyName = reinterpret_cast<ULONGLONG>(name);
    descriptor.ArrayIndex = ULONG_MAX;
    ULONG bytes = 0;
    if (TdhGetPropertySize(event, 0, nullptr, 1, &descriptor, &bytes) != ERROR_SUCCESS
        || bytes == 0 || bytes > MaxPropertyBytes)
        return false;
    try {
        value->resize(bytes);
    } catch (...) {
        return false;
    }
    return TdhGetProperty(event, 0, nullptr, 1, &descriptor, bytes, value->data())
        == ERROR_SUCCESS;
}

bool schemaHasProperty(const TRACE_EVENT_INFO *info, ULONG infoBytes,
                       ULONG expectedPropertyCount,
                       const wchar_t *name, USHORT expectedInputType)
{
    if (!info || infoBytes < sizeof(TRACE_EVENT_INFO)
        || info->TopLevelPropertyCount != expectedPropertyCount)
        return false;
    const size_t propertyArrayOffset = offsetof(TRACE_EVENT_INFO, EventPropertyInfoArray);
    if (info->TopLevelPropertyCount > (infoBytes - propertyArrayOffset)
                                      / sizeof(EVENT_PROPERTY_INFO))
        return false;
    bool found = false;
    for (ULONG index = 0; index < info->TopLevelPropertyCount; ++index) {
        const EVENT_PROPERTY_INFO &property = info->EventPropertyInfoArray[index];
        if (property.NameOffset >= infoBytes)
            return false;
        const auto *propertyName = reinterpret_cast<const wchar_t *>(
            reinterpret_cast<const BYTE *>(info) + property.NameOffset);
        const size_t remainingBytes = infoBytes - property.NameOffset;
        if (remainingBytes < sizeof(wchar_t)
            || remainingBytes % sizeof(wchar_t) != 0
            || std::wmemchr(propertyName, L'\0', remainingBytes / sizeof(wchar_t)) == nullptr)
            return false;
        if (std::wcscmp(propertyName, name) == 0) {
            if (found || property.nonStructType.InType != expectedInputType)
                return false;
            found = true;
        }
    }
    return found;
}

bool validateSchema(PEVENT_RECORD event, USHORT expectedOpcode,
                    ULONG expectedPropertyCount,
                    const wchar_t *firstName, USHORT firstType,
                    const wchar_t *secondName, USHORT secondType)
{
    if (!event || !IsEqualGUID(event->EventHeader.ProviderId, FileIoGuid)
        || event->EventHeader.EventDescriptor.Version != ExpectedFileIoVersion
        || event->EventHeader.EventDescriptor.Opcode != expectedOpcode)
        return false;

    ULONG infoBytes = 0;
    ULONG status = TdhGetEventInformation(event, 0, nullptr, nullptr, &infoBytes);
    if (status != ERROR_INSUFFICIENT_BUFFER || infoBytes < sizeof(TRACE_EVENT_INFO)
        || infoBytes > MaxPropertyBytes)
        return false;
    std::vector<BYTE> storage;
    try {
        storage.resize(infoBytes);
    } catch (...) {
        return false;
    }
    auto *info = reinterpret_cast<TRACE_EVENT_INFO *>(storage.data());
    status = TdhGetEventInformation(event, 0, nullptr, info, &infoBytes);
    return status == ERROR_SUCCESS
        && IsEqualGUID(info->ProviderGuid, FileIoGuid)
        && info->EventDescriptor.Id == event->EventHeader.EventDescriptor.Id
        && info->EventDescriptor.Version == ExpectedFileIoVersion
        && info->EventDescriptor.Opcode == expectedOpcode
        && schemaHasProperty(info, infoBytes, expectedPropertyCount, firstName, firstType)
        && schemaHasProperty(info, infoBytes, expectedPropertyCount, secondName, secondType);
}

bool getUnsignedProperty(PEVENT_RECORD event, const wchar_t *name, quint64 *result,
                         size_t requiredBytes = 0)
{
    std::vector<BYTE> value;
    if (!result || !getProperty(event, name, &value)
        || (value.size() != sizeof(ULONG) && value.size() != sizeof(ULONGLONG))
        || (requiredBytes != 0 && value.size() != requiredBytes))
        return false;
    quint64 number = 0;
    std::memcpy(&number, value.data(), value.size());
    *result = number;
    return true;
}

bool getPathProperty(PEVENT_RECORD event, std::wstring *path)
{
    std::vector<BYTE> value;
    if (!path || !getProperty(event, L"OpenPath", &value)
        || value.size() < sizeof(wchar_t) || value.size() % sizeof(wchar_t) != 0)
        return false;
    const auto *characters = reinterpret_cast<const wchar_t *>(value.data());
    const size_t count = value.size() / sizeof(wchar_t);
    const wchar_t *terminator = std::wmemchr(characters, L'\0', count);
    if (!terminator)
        return false;
    const size_t length = static_cast<size_t>(terminator - characters);
    if (std::wmemchr(characters, L'\0', length) != nullptr)
        return false;
    try {
        path->assign(characters, length);
    } catch (...) {
        return false;
    }
    return true;
}

QString normalizePathForClassification(QString path)
{
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (path.startsWith(QStringLiteral("//?/"), Qt::CaseInsensitive)
        || path.startsWith(QStringLiteral("/??/"), Qt::CaseInsensitive))
        path.remove(0, 4);
    return QDir::cleanPath(path);
}

bool isAtOrBelow(QString path, QString root)
{
    if (path.isEmpty() || root.isEmpty())
        return false;
    path = normalizePathForClassification(std::move(path));
    root = normalizePathForClassification(std::move(root));
    if (path.compare(root, Qt::CaseInsensitive) == 0)
        return true;
    if (!root.endsWith(QLatin1Char('/')))
        root += QLatin1Char('/');
    return path.startsWith(root, Qt::CaseInsensitive);
}

PathCategory classifyPath(const QString &systemDirectory, const QString &windowsDirectory,
                          const QString &profileDirectory, const std::wstring &rawPath)
{
    const QString path = normalizePathForClassification(
        QString::fromWCharArray(rawPath.data(), static_cast<int>(rawPath.size())));
    const QString systemRootSystem32 = QStringLiteral("/SystemRoot/System32");
    if (isAtOrBelow(path, systemDirectory)
        || path.compare(systemRootSystem32, Qt::CaseInsensitive) == 0
        || path.startsWith(systemRootSystem32 + QLatin1Char('/'), Qt::CaseInsensitive))
        return PathCategory::SystemDirectory;
    if (isAtOrBelow(path, windowsDirectory))
        return PathCategory::WindowsDirectory;
    if (isAtOrBelow(path, profileDirectory))
        return PathCategory::UserProfile;
    return PathCategory::Other;
}
} // namespace

struct WindowsFileIoEtwCapture::State {
    std::wstring loggerName;
    PropertyStorage startProperties;
    PropertyStorage queryProperties;
    PropertyStorage stopProperties;
    TRACEHANDLE sessionHandle = 0;
    TRACEHANDLE consumerHandle = INVALID_PROCESSTRACE_HANDLE;
    std::thread consumerThread;
    std::atomic<quint32> targetPid{0};
    std::atomic<quint64> prePidEvents{0};
    std::atomic<quint64> targetPidEvents{0};
    std::atomic<quint64> targetCreates{0};
    std::atomic<quint64> correlatedCreates{0};
    std::atomic<bool> eventLimitExceeded{false};
    std::atomic<bool> targetLimitExceeded{false};
    std::atomic<bool> schemaFailed{false};
    std::atomic<bool> processTraceDone{false};
    std::atomic<ULONG> processTraceStatus{ERROR_IO_PENDING};
    std::mutex dataMutex;
    std::map<quint64, PendingCreate> pending;
    std::vector<FailureRecord> failures;
    QString windowsDirectory;
    QString systemDirectory;
    QString profileDirectory;
    ULONG startStatus = ERROR_IO_PENDING;
    ULONG queryStatus = ERROR_IO_PENDING;
    ULONG stopStatus = ERROR_IO_PENDING;
    ULONG closeStatus = ERROR_IO_PENDING;
    ULONG queryEventsLost = 0;
    ULONG queryLogBuffersLost = 0;
    ULONG queryRealtimeBuffersLost = 0;
    ULONG finalEventsLost = 0;
    ULONG finalLogBuffersLost = 0;
    ULONG finalRealtimeBuffersLost = 0;
    std::atomic<ULONG> callbackEventsLost{0};
    ULONG actualBufferSizeKb = 0;
    ULONG actualMinimumBuffers = 0;
    ULONG actualMaximumBuffers = 0;
    ULONG actualNumberBuffers = 0;
    quint64 actualBufferPoolBytes = 0;
    bool actualBufferBoundValid = false;
    bool startAttempted = false;
    bool ownsSession = false;
    bool consumerOpened = false;
    bool consumerCloseAccepted = false;
    bool stopAttempted = false;
    bool closeAttempted = false;
    bool finished = false;
    bool unresolvedCreates = false;
    GUID sessionGuid{};
    qint64 startToFinishMs = -1;
    qint64 captureWindowMs = -1;
    qint64 stopCleanupMs = -1;
    Clock::time_point operationStarted{};
    Clock::time_point captureStarted{};

    State()
    {
        std::vector<wchar_t> buffer(32768);
        UINT length = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
        if (length > 0 && length < buffer.size())
            windowsDirectory = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
        length = GetSystemDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
        if (length > 0 && length < buffer.size())
            systemDirectory = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
        DWORD profileLength = GetEnvironmentVariableW(L"USERPROFILE", buffer.data(),
                                                       static_cast<DWORD>(buffer.size()));
        if (profileLength > 0 && profileLength < buffer.size())
            profileDirectory = QString::fromWCharArray(buffer.data(), static_cast<int>(profileLength));
    }
};

namespace {
void onEvent(PEVENT_RECORD event)
{
    if (!event || !event->UserContext)
        return;
    auto *state = static_cast<WindowsFileIoEtwCapture::State *>(event->UserContext);
    const quint64 total = state->prePidEvents.fetch_add(1, std::memory_order_relaxed) + 1;
    if (total > MaxPrePidEvents) {
        state->eventLimitExceeded.store(true, std::memory_order_release);
        return;
    }
    if (!IsEqualGUID(event->EventHeader.ProviderId, FileIoGuid))
        return;

    const DWORD targetPid = state->targetPid.load(std::memory_order_acquire);
    const DWORD processId = event->EventHeader.ProcessId;
    if (targetPid == 0 || processId != targetPid)
        return;
    const quint64 targetCount = state->targetPidEvents.fetch_add(1, std::memory_order_relaxed) + 1;
    if (targetCount > MaxTargetPidEvents) {
        state->targetLimitExceeded.store(true, std::memory_order_release);
        return;
    }

    const USHORT opcode = event->EventHeader.EventDescriptor.Opcode;
    if (opcode == FileIoCreateOpcode) {
        state->targetCreates.fetch_add(1, std::memory_order_relaxed);
        if (!validateSchema(event, FileIoCreateOpcode, 7, L"IrpPtr", TDH_INTYPE_POINTER,
                            L"OpenPath", TDH_INTYPE_UNICODESTRING)) {
            state->schemaFailed.store(true, std::memory_order_release);
            return;
        }
        quint64 irp = 0;
        std::wstring rawPath;
        if (!getUnsignedProperty(event, L"IrpPtr", &irp) || irp == 0
            || !getPathProperty(event, &rawPath)) {
            state->schemaFailed.store(true, std::memory_order_release);
            return;
        }
        const PathCategory category = classifyPath(state->systemDirectory,
            state->windowsDirectory, state->profileDirectory, rawPath);
        std::lock_guard<std::mutex> lock(state->dataMutex);
        if (state->pending.size() >= MaxPendingCreates
            || !state->pending.emplace(irp, PendingCreate{category}).second) {
            state->schemaFailed.store(true, std::memory_order_release);
        }
        return;
    }
    if (opcode != FileIoOpEndOpcode)
        return;

    if (!validateSchema(event, FileIoOpEndOpcode, 3, L"IrpPtr", TDH_INTYPE_POINTER,
                        L"NtStatus", TDH_INTYPE_UINT32)) {
        state->schemaFailed.store(true, std::memory_order_release);
        return;
    }
    quint64 irp = 0;
    quint64 status = 0;
    if (!getUnsignedProperty(event, L"IrpPtr", &irp)
        || !getUnsignedProperty(event, L"NtStatus", &status, sizeof(ULONG))) {
        state->schemaFailed.store(true, std::memory_order_release);
        return;
    }
    std::lock_guard<std::mutex> lock(state->dataMutex);
    const auto found = state->pending.find(irp);
    if (found == state->pending.end())
        return;
    const PathCategory category = found->second.category;
    state->pending.erase(found);
    state->correlatedCreates.fetch_add(1, std::memory_order_relaxed);
    if (static_cast<LONG>(static_cast<ULONG>(status)) < 0) {
        if (state->failures.size() >= MaxFailureRecords) {
            state->schemaFailed.store(true, std::memory_order_release);
            return;
        }
        state->failures.push_back(FailureRecord{static_cast<quint32>(status), category});
    }
}

void WINAPI eventRecordCallback(PEVENT_RECORD event)
{
    try {
        onEvent(event);
    } catch (...) {
        if (event && event->UserContext) {
            auto *state = static_cast<WindowsFileIoEtwCapture::State *>(event->UserContext);
            state->schemaFailed.store(true, std::memory_order_release);
        }
    }
}

ULONG WINAPI bufferCallback(PEVENT_TRACE_LOGFILEW logfile)
{
    if (logfile && logfile->Context) {
        auto *state = static_cast<WindowsFileIoEtwCapture::State *>(logfile->Context);
        const ULONG observed = logfile->LogfileHeader.EventsLost;
        ULONG previous = state->callbackEventsLost.load(std::memory_order_relaxed);
        while (previous < observed
               && !state->callbackEventsLost.compare_exchange_weak(
                   previous, observed, std::memory_order_release, std::memory_order_relaxed)) {
        }
    }
    return TRUE; // There is no callback cancellation path in this observer.
}
} // namespace

WindowsFileIoEtwCapture::WindowsFileIoEtwCapture() : m_state(std::make_unique<State>())
{
}

WindowsFileIoEtwCapture::~WindowsFileIoEtwCapture()
{
    finish();
}

bool WindowsFileIoEtwCapture::start()
{
    State &state = *m_state;
    if (state.startAttempted)
        return state.ownsSession && state.consumerOpened;
    state.startAttempted = true;
    state.operationStarted = Clock::now();
    state.loggerName = L"WindTerm-ConPTY-FileIo-Diagnostic-" +
        std::to_wstring(GetCurrentProcessId());
    const HRESULT guidStatus = CoCreateGuid(&state.sessionGuid);
    if (FAILED(guidStatus)) {
        state.startStatus = HRESULT_CODE(guidStatus);
        return false;
    }
    if (!state.startProperties.initialize(state.loggerName)
        || !state.queryProperties.initialize(state.loggerName)
        || !state.stopProperties.initialize(state.loggerName)) {
        state.startStatus = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    auto *props = state.startProperties.properties();
    props->Wnode.Guid = state.sessionGuid;
    props->Wnode.ClientContext = 1;
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->BufferSize = TraceBufferKilobytes;
    props->MinimumBuffers = 2;
    props->MaximumBuffers = RequestedMaxBuffers;
    props->FlushTimer = 1;
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE
        | EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
    props->EnableFlags = EVENT_TRACE_FLAG_FILE_IO | EVENT_TRACE_FLAG_FILE_IO_INIT;

    state.startStatus = StartTraceW(&state.sessionHandle, state.loggerName.c_str(), props);
    if (state.startStatus != ERROR_SUCCESS)
        return false; // Never query or stop a session that this call did not create.
    state.ownsSession = true;
    state.captureStarted = Clock::now();

    auto *query = state.queryProperties.properties();
    query->Wnode.Guid = state.sessionGuid;
    query->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    state.queryStatus = ControlTraceW(state.sessionHandle, state.loggerName.c_str(),
        query, EVENT_TRACE_CONTROL_QUERY);
    if (state.queryStatus == ERROR_SUCCESS) {
        state.actualBufferSizeKb = query->BufferSize;
        state.actualMinimumBuffers = query->MinimumBuffers;
        state.actualMaximumBuffers = query->MaximumBuffers;
        state.actualNumberBuffers = query->NumberOfBuffers;
        state.actualBufferPoolBytes = static_cast<quint64>(query->BufferSize) * 1024
            * query->MaximumBuffers;
        state.queryEventsLost = query->EventsLost;
        state.queryLogBuffersLost = query->LogBuffersLost;
        state.queryRealtimeBuffersLost = query->RealTimeBuffersLost;
        const bool noPerProcessor = (query->LogFileMode & EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING) != 0;
        state.actualBufferBoundValid = noPerProcessor
            && query->BufferSize == TraceBufferKilobytes
            && query->MinimumBuffers >= 2
            && query->MinimumBuffers <= RequestedMaxBuffers
            && query->MaximumBuffers >= query->MinimumBuffers
            && query->MaximumBuffers <= RequestedMaxBuffers
            && query->NumberOfBuffers >= query->MinimumBuffers
            && query->NumberOfBuffers <= query->MaximumBuffers
            && state.actualBufferPoolBytes <= MaxTraceBufferBytes;
    }

    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = state.loggerName.data();
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logfile.EventRecordCallback = eventRecordCallback;
    logfile.BufferCallback = bufferCallback;
    logfile.Context = &state;
    state.consumerHandle = OpenTraceW(&logfile);
    if (state.consumerHandle == INVALID_PROCESSTRACE_HANDLE) {
        state.closeStatus = GetLastError();
        return false;
    }
    state.consumerOpened = true;
    try {
        State *statePointer = &state;
        const TRACEHANDLE consumer = state.consumerHandle;
        state.consumerThread = std::thread([statePointer, consumer] {
            TRACEHANDLE trace = consumer;
            const ULONG result = ProcessTrace(&trace, 1, nullptr, nullptr);
            statePointer->processTraceStatus.store(result, std::memory_order_release);
            statePointer->processTraceDone.store(true, std::memory_order_release);
        });
    } catch (...) {
        state.closeStatus = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    return state.queryStatus == ERROR_SUCCESS && state.actualBufferBoundValid;
}

void WindowsFileIoEtwCapture::setTargetProcessId(quint32 processId)
{
    m_state->targetPid.store(processId, std::memory_order_release);
}

void WindowsFileIoEtwCapture::finish()
{
    if (!m_state || m_state->finished)
        return;
    State &state = *m_state;
    state.finished = true;
    const Clock::time_point cleanupStarted = Clock::now();
    if (state.captureStarted != Clock::time_point{}) {
        state.captureWindowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            cleanupStarted - state.captureStarted).count();
    }
    if (state.ownsSession && !state.stopAttempted) {
        state.stopAttempted = true;
        auto *props = state.stopProperties.properties();
        if (props) {
            props->Wnode.Guid = state.sessionGuid;
            props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        }
        state.stopStatus = ControlTraceW(state.sessionHandle, state.loggerName.c_str(),
            props, EVENT_TRACE_CONTROL_STOP);
        if (props) {
            state.finalEventsLost = props->EventsLost;
            state.finalLogBuffersLost = props->LogBuffersLost;
            state.finalRealtimeBuffersLost = props->RealTimeBuffersLost;
        }
        if (state.stopStatus == ERROR_SUCCESS) {
            state.ownsSession = false;
            state.sessionHandle = 0;
        }
    }
    if (state.consumerOpened && !state.closeAttempted) {
        state.closeAttempted = true;
        const TRACEHANDLE consumer = state.consumerHandle;
        state.consumerHandle = INVALID_PROCESSTRACE_HANDLE;
        state.closeStatus = CloseTrace(consumer);
        state.consumerCloseAccepted = state.closeStatus == ERROR_SUCCESS
            || state.closeStatus == ERROR_CTX_CLOSE_PENDING;
        if (state.consumerCloseAccepted)
            state.consumerOpened = false;
    }
    if (state.consumerThread.joinable())
        state.consumerThread.join(); // No detach: an outer CTest timeout is the last resort.
    const Clock::time_point finishedAt = Clock::now();
    state.stopCleanupMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        finishedAt - cleanupStarted).count();
    if (state.operationStarted != Clock::time_point{}) {
        state.startToFinishMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            finishedAt - state.operationStarted).count();
    }
    std::lock_guard<std::mutex> lock(state.dataMutex);
    state.unresolvedCreates = !state.pending.empty();
}

QStringList WindowsFileIoEtwCapture::report() const
{
    const State &state = *m_state;
    std::vector<FailureRecord> failures;
    size_t pendingCount = 0;
    {
        std::lock_guard<std::mutex> lock(state.dataMutex);
        failures = state.failures;
        pendingCount = state.pending.size();
    }
    const quint64 prePidCount = state.prePidEvents.load(std::memory_order_acquire);
    const quint64 targetPidCount = state.targetPidEvents.load(std::memory_order_acquire);
    const quint64 targetCreateCount = state.targetCreates.load(std::memory_order_acquire);
    const quint64 correlatedCount = state.correlatedCreates.load(std::memory_order_acquire);
    const ULONG eventsLost = std::max(state.queryEventsLost, state.finalEventsLost);
    const ULONG logBuffersLost = std::max(state.queryLogBuffersLost, state.finalLogBuffersLost);
    const ULONG realtimeBuffersLost = std::max(state.queryRealtimeBuffersLost,
                                                 state.finalRealtimeBuffersLost);
    const ULONG callbackEventsLost = state.callbackEventsLost.load(std::memory_order_acquire);
    const bool lost = eventsLost != 0 || logBuffersLost != 0 || realtimeBuffersLost != 0
        || callbackEventsLost != 0;
    const bool valid = state.startAttempted && !state.ownsSession
        && state.startStatus == ERROR_SUCCESS && state.queryStatus == ERROR_SUCCESS
        && state.stopAttempted && state.stopStatus == ERROR_SUCCESS
        && state.closeAttempted && state.consumerCloseAccepted
        && state.processTraceDone.load(std::memory_order_acquire)
        && state.processTraceStatus.load(std::memory_order_acquire) == ERROR_SUCCESS
        && state.actualBufferBoundValid
        && state.captureWindowMs >= 0 && state.captureWindowMs <= MaxCaptureMilliseconds
        && !state.eventLimitExceeded.load(std::memory_order_acquire)
        && !state.targetLimitExceeded.load(std::memory_order_acquire)
        && !state.schemaFailed.load(std::memory_order_acquire)
        && !lost && targetCreateCount > 0 && correlatedCount == targetCreateCount
        && pendingCount == 0;
    QString reason = QStringLiteral("complete");
    if (!state.startAttempted || state.startStatus != ERROR_SUCCESS)
        reason = QStringLiteral("session-unavailable");
    else if (state.queryStatus != ERROR_SUCCESS || !state.actualBufferBoundValid)
        reason = QStringLiteral("buffer-properties-invalid");
    else if (state.ownsSession || !state.stopAttempted || state.stopStatus != ERROR_SUCCESS)
        reason = QStringLiteral("owned-session-stop-failed");
    else if (!state.closeAttempted || !state.consumerCloseAccepted
             || !state.processTraceDone.load(std::memory_order_acquire))
        reason = QStringLiteral("consumer-close-incomplete");
    else if (state.processTraceStatus.load(std::memory_order_acquire) != ERROR_SUCCESS)
        reason = QStringLiteral("process-trace-status-invalid");
    else if (state.captureWindowMs < 0 || state.captureWindowMs > MaxCaptureMilliseconds)
        reason = QStringLiteral("capture-window-exceeded");
    else if (lost)
        reason = QStringLiteral("events-or-buffers-lost");
    else if (state.eventLimitExceeded.load(std::memory_order_acquire)
             || state.targetLimitExceeded.load(std::memory_order_acquire))
        reason = QStringLiteral("event-limit-exceeded");
    else if (state.schemaFailed.load(std::memory_order_acquire))
        reason = QStringLiteral("schema-or-record-limit");
    else if (targetCreateCount == 0 || correlatedCount != targetCreateCount || pendingCount != 0)
        reason = QStringLiteral("incomplete-irp-correlation");

    QStringList lines;
    lines << QStringLiteral("file-io-etw: evidence=%1 reason=%2 pre-pid-events=%3 "
                           "target-pid-events=%4 creates=%5 correlated=%6 failures=%7 pending=%8 "
                           "events-lost=%9 log-buffers-lost=%10 realtime-buffers-lost=%11 "
                           "buffer-kb=%12 min-buffers=%13 max-buffers=%14 actual-buffers=%15 "
                           "configured-buffer-pool-bytes=%16 callback-events-lost=%17 "
                           "capture-window-ms=%18 stop-cleanup-ms=%19 start-to-finish-ms=%20 "
                           "raw-paths-logged=0 etl-written=0")
        .arg(valid ? QStringLiteral("valid") : QStringLiteral("invalid"))
        .arg(reason).arg(prePidCount).arg(targetPidCount).arg(targetCreateCount)
        .arg(correlatedCount).arg(static_cast<quint64>(failures.size()))
        .arg(pendingCount).arg(eventsLost).arg(logBuffersLost).arg(realtimeBuffersLost)
        .arg(state.actualBufferSizeKb).arg(state.actualMinimumBuffers)
        .arg(state.actualMaximumBuffers).arg(state.actualNumberBuffers)
        .arg(state.actualBufferPoolBytes)
        .arg(callbackEventsLost).arg(state.captureWindowMs)
        .arg(state.stopCleanupMs).arg(state.startToFinishMs);
    lines << QStringLiteral("file-io-etw-status: start=%1 query=%2 stop=%3 close=%4 "
                           "process-trace=%5 no-per-processor-buffering=%6")
        .arg(state.startStatus).arg(state.queryStatus).arg(state.stopStatus).arg(state.closeStatus)
        .arg(state.processTraceStatus.load(std::memory_order_acquire))
        .arg(state.actualBufferBoundValid ? 1 : 0);
    for (size_t index = 0; index < failures.size(); ++index) {
        lines << QStringLiteral("file-io-etw-failure: index=%1 category=%2 ntstatus=0x%3")
            .arg(index + 1).arg(QString::fromLatin1(categoryName(failures[index].category)))
            .arg(failures[index].status, 8, 16, QLatin1Char('0'));
    }
    return lines;
}
