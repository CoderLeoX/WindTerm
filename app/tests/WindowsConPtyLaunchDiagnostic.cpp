#include <QCoreApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryFile>
#include <QTemporaryDir>

#include "../EnvironmentVariableNames.h"
#include "WindowsFileIoEtwCapture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <jobapi2.h>
#include <processthreadsapi.h>
#include <consoleapi3.h>
#include <winreg.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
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
    // Quote every product argv token.
    std::wstring result = quoteArgument(executable.toStdWString());
    for (const QString &argument : arguments) {
        result.push_back(L' ');
        result += quoteArgument(argument.toStdWString());
    }
    return result;
}

std::wstring makeCmdRawTailCommandLine(const QString &executable,
                                       const QString &rawCommandTail)
{
    std::wstring result = quoteArgument(executable.toStdWString());
    result += rawCommandTail.toStdWString();
    return result;
}

struct EnvironmentSnapshot {
    std::vector<wchar_t> block;
    QStringList names;
    QMap<QString, QString> variables;
    bool valid = false;
    QString error;
};

EnvironmentSnapshot captureParentEnvironment()
{
    EnvironmentSnapshot snapshot;
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) {
        snapshot.error = QStringLiteral("GetEnvironmentStringsW failed (%1)").arg(GetLastError());
        return snapshot;
    }

    size_t totalCharacters = 0;
    const wchar_t *entry = raw;
    while (*entry != L'\0') {
        const size_t length = std::wcslen(entry);
        if (length + 2 > 32767 || totalCharacters > 32767 - (length + 2)) {
            snapshot.error = QStringLiteral("Parent environment block exceeds CreateProcessW limit");
            break;
        }
        const QString line = QString::fromWCharArray(entry, static_cast<int>(length));
        const int equals = line.startsWith(QLatin1Char('='))
            ? line.indexOf(QLatin1Char('='), 1) : line.indexOf(QLatin1Char('='));
        if (equals <= 0) {
            snapshot.error = QStringLiteral("Parent environment contains a malformed entry");
            break;
        }
        const QString name = line.left(equals);
        const QString normalizedName = name.toUpper();
        if (snapshot.variables.contains(normalizedName)) {
            snapshot.error = QStringLiteral("Parent environment contains duplicate variable names");
            break;
        }
        snapshot.names.append(name);
        snapshot.variables.insert(normalizedName, line.mid(equals + 1));
        snapshot.block.insert(snapshot.block.end(), entry, entry + length);
        snapshot.block.push_back(L'\0');
        totalCharacters += length + 1;
        entry += length + 1;
    }
    FreeEnvironmentStringsW(raw);

    if (!snapshot.error.isEmpty())
        return snapshot;
    if (snapshot.block.empty())
        snapshot.block.push_back(L'\0');
    snapshot.block.push_back(L'\0');

    snapshot.valid = true;
    return snapshot;
}

bool environmentSnapshotsEqual(const EnvironmentSnapshot &left,
                               const EnvironmentSnapshot &right)
{
    return left.valid && right.valid && left.names.size() == right.names.size()
        && left.variables == right.variables;
}

bool criticalEnvironmentValuesEqual(const EnvironmentSnapshot &left,
                                    const EnvironmentSnapshot &right)
{
    static const QStringList criticalNames{
        QStringLiteral("COMSPEC"), QStringLiteral("SYSTEMROOT"), QStringLiteral("WINDIR"),
        QStringLiteral("PATH"), QStringLiteral("TEMP"), QStringLiteral("TMP"),
        QStringLiteral("USERPROFILE"), QStringLiteral("PROMPT"),
        QStringLiteral("WT_CONPTY_DIAGNOSTIC_CANARY")
    };
    for (const QString &name : criticalNames) {
        const QString normalizedName = name.toUpper();
        const bool leftPresent = left.variables.contains(normalizedName);
        const bool rightPresent = right.variables.contains(normalizedName);
        if (leftPresent != rightPresent)
            return false;
        if (leftPresent && left.variables.value(normalizedName) != right.variables.value(normalizedName))
            return false;
    }
    return true;
}

QString criticalEnvironmentNames()
{
    return QStringLiteral("COMSPEC,SYSTEMROOT,WINDIR,PATH,TEMP,TMP,USERPROFILE,PROMPT,"
                          "WT_CONPTY_DIAGNOSTIC_CANARY");
}

class ScopedDiagnosticEnvironment {
public:
    ScopedDiagnosticEnvironment()
    {
        m_valid = overrideVariable(L"TERM", L"dumb")
            && overrideVariable(L"WT_CONPTY_DIAGNOSTIC_CANARY", L"WT_CMD_PERSISTENCE_CANARY");
    }

    ~ScopedDiagnosticEnvironment()
    {
        restore();
    }

    bool isValid() const { return m_valid; }

    bool restore()
    {
        if (m_restored)
            return m_restoreOk;
        for (auto it = m_saved.rbegin(); it != m_saved.rend(); ++it) {
            if (!SetEnvironmentVariableW(it->name.c_str(),
                                         it->wasSet ? it->value.c_str() : nullptr))
                m_restoreOk = false;
        }
        m_restored = true;
        return m_restoreOk;
    }

private:
    struct SavedValue {
        std::wstring name;
        bool wasSet = false;
        std::wstring value;
    };

    bool overrideVariable(const wchar_t *name, const wchar_t *value)
    {
        SavedValue saved;
        saved.name = name;
        SetLastError(ERROR_SUCCESS);
        const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
        const DWORD readError = GetLastError();
        if (required == 0) {
            if (readError == ERROR_ENVVAR_NOT_FOUND) {
                saved.wasSet = false;
            } else if (readError == ERROR_SUCCESS) {
                saved.wasSet = true;
            } else {
                return false;
            }
        } else {
            std::vector<wchar_t> previous(required);
            const DWORD copied = GetEnvironmentVariableW(name, previous.data(), required);
            if (copied >= required)
                return false;
            saved.wasSet = true;
            saved.value.assign(previous.data(), copied);
        }
        m_saved.push_back(std::move(saved));
        return SetEnvironmentVariableW(name, value) != 0;
    }

    std::vector<SavedValue> m_saved;
    bool m_valid = false;
    bool m_restored = false;
    bool m_restoreOk = true;
};

EnvironmentSnapshot makeProductionQProcessEnvironmentSnapshot()
{
    EnvironmentSnapshot snapshot;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    environment.insert(QStringLiteral("WT_CONPTY_DIAGNOSTIC_CANARY"),
                       QStringLiteral("WT_CMD_PERSISTENCE_CANARY"));
    QStringList lines;
    QStringList names = sortedEnvironmentVariableNames(environment.keys());
    for (const QString &key : names)
        lines.append(key + QLatin1Char('=') + environment.value(key));
    size_t totalCharacters = 0;
    for (const QString &line : lines) {
        const int equals = line.startsWith(QLatin1Char('='))
            ? line.indexOf(QLatin1Char('='), 1) : line.indexOf(QLatin1Char('='));
        if (equals <= 0) {
            snapshot.error = QStringLiteral("QProcessEnvironment produced a malformed entry");
            return snapshot;
        }
        const QString name = line.left(equals);
        const QString normalizedName = name.toUpper();
        if (snapshot.variables.contains(normalizedName)) {
            snapshot.error = QStringLiteral("QProcessEnvironment produced duplicate variable names");
            return snapshot;
        }
        snapshot.names.append(name);
        snapshot.variables.insert(normalizedName, line.mid(equals + 1));
        const std::wstring wide = line.toStdWString();
        if (wide.size() + 2 > 32767 || totalCharacters > 32767 - (wide.size() + 2)) {
            snapshot.error = QStringLiteral("QProcessEnvironment block exceeds CreateProcessW limit");
            return snapshot;
        }
        snapshot.block.insert(snapshot.block.end(), wide.begin(), wide.end());
        snapshot.block.push_back(L'\0');
        totalCharacters += wide.size() + 1;
    }
    if (snapshot.block.empty())
        snapshot.block.push_back(L'\0');
    snapshot.block.push_back(L'\0');
    snapshot.valid = true;
    return snapshot;
}

bool rebuildEnvironmentBlock(EnvironmentSnapshot &snapshot)
{
    snapshot.block.clear();
    size_t totalCharacters = 0;
    for (const QString &name : snapshot.names) {
        const QString normalizedName = name.toUpper();
        const auto value = snapshot.variables.constFind(normalizedName);
        if (value == snapshot.variables.cend()) {
            snapshot.error = QStringLiteral("Environment snapshot is missing a named value");
            snapshot.valid = false;
            return false;
        }
        const std::wstring wide = (name + QLatin1Char('=') + value.value()).toStdWString();
        if (wide.size() + 2 > 32767 || totalCharacters > 32767 - (wide.size() + 2)) {
            snapshot.error = QStringLiteral("Environment block exceeds CreateProcessW limit");
            snapshot.valid = false;
            return false;
        }
        snapshot.block.insert(snapshot.block.end(), wide.begin(), wide.end());
        snapshot.block.push_back(L'\0');
        totalCharacters += wide.size() + 1;
    }
    if (snapshot.block.empty())
        snapshot.block.push_back(L'\0');
    snapshot.block.push_back(L'\0');
    snapshot.valid = true;
    snapshot.error.clear();
    return true;
}

const QStringList &minimalCmdRequiredEnvironmentNames()
{
    static const QStringList names{
        QStringLiteral("COMSPEC"), QStringLiteral("SYSTEMROOT"), QStringLiteral("PATH"),
        QStringLiteral("TEMP"), QStringLiteral("TMP"), QStringLiteral("TERM"),
        QStringLiteral("WT_CONPTY_DIAGNOSTIC_CANARY")
    };
    return names;
}

const QStringList &minimalCmdOptionalEnvironmentNames()
{
    static const QStringList names{
        QStringLiteral("WINDIR"), QStringLiteral("SYSTEMDRIVE"), QStringLiteral("USERPROFILE"),
        QStringLiteral("HOMEDRIVE"), QStringLiteral("HOMEPATH"), QStringLiteral("PROMPT")
    };
    return names;
}

EnvironmentSnapshot minimalCmdEnvironmentSnapshot(const EnvironmentSnapshot &source,
                                                   QStringList &omittedOptionalNames)
{
    EnvironmentSnapshot snapshot;
    if (!source.valid) {
        snapshot.error = QStringLiteral("Production environment snapshot is invalid");
        return snapshot;
    }

    QStringList missingRequiredNames;
    const auto appendFromSource = [&](const QString &requestedName, bool required) {
        const QString normalizedName = requestedName.toUpper();
        const auto value = source.variables.constFind(normalizedName);
        if (value == source.variables.cend()) {
            if (required)
                missingRequiredNames.append(requestedName);
            else
                omittedOptionalNames.append(requestedName);
            return;
        }

        QString storedName = requestedName;
        for (const QString &sourceName : source.names) {
            if (sourceName.compare(requestedName, Qt::CaseInsensitive) == 0) {
                storedName = sourceName;
                break;
            }
        }
        snapshot.names.append(storedName);
        snapshot.variables.insert(normalizedName, value.value());
    };

    for (const QString &name : minimalCmdRequiredEnvironmentNames())
        appendFromSource(name, true);
    for (const QString &name : minimalCmdOptionalEnvironmentNames())
        appendFromSource(name, false);

    if (!missingRequiredNames.isEmpty()) {
        snapshot.error = QStringLiteral("Required minimal CMD environment variables are missing: %1")
            .arg(missingRequiredNames.join(QLatin1Char(',')));
        return snapshot;
    }

    snapshot.names = sortedEnvironmentVariableNames(snapshot.names);
    if (!rebuildEnvironmentBlock(snapshot))
        return snapshot;
    return snapshot;
}

int environmentEntryCount(const EnvironmentSnapshot &snapshot, const QString &name)
{
    int count = 0;
    for (const QString &entryName : snapshot.names) {
        if (entryName.compare(name, Qt::CaseInsensitive) == 0)
            ++count;
    }
    return count;
}

bool environmentSnapshotsEqualExcept(const EnvironmentSnapshot &left,
                                     const EnvironmentSnapshot &right,
                                     const QString &excludedName)
{
    if (!left.valid || !right.valid)
        return false;
    QMap<QString, QString> leftValues = left.variables;
    QMap<QString, QString> rightValues = right.variables;
    const QString normalizedName = excludedName.toUpper();
    leftValues.remove(normalizedName);
    rightValues.remove(normalizedName);
    return leftValues == rightValues;
}

EnvironmentSnapshot minimalCmdEnvironmentWithDriveD(const EnvironmentSnapshot &fullEnvironment,
                                                     const EnvironmentSnapshot &minimalEnvironment,
                                                     bool &fullHasSingleDriveEntry,
                                                     bool &minimalHasNoDriveEntry,
                                                     bool &otherMappingsEqual,
                                                     bool &copiedValueMatches)
{
    EnvironmentSnapshot snapshot = minimalEnvironment;
    const QString driveName = QStringLiteral("=D:");
    fullHasSingleDriveEntry = environmentEntryCount(fullEnvironment, driveName) == 1;
    minimalHasNoDriveEntry = environmentEntryCount(minimalEnvironment, driveName) == 0;
    otherMappingsEqual = false;
    copiedValueMatches = false;
    if (!fullEnvironment.valid || !minimalEnvironment.valid
        || !fullHasSingleDriveEntry || !minimalHasNoDriveEntry) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Drive-entry pair preflight failed");
        return snapshot;
    }

    const auto sourceValue = fullEnvironment.variables.constFind(driveName.toUpper());
    if (sourceValue == fullEnvironment.variables.cend()) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Drive-entry pair value is unavailable");
        return snapshot;
    }
    QString sourceName = driveName;
    for (const QString &name : fullEnvironment.names) {
        if (name.compare(driveName, Qt::CaseInsensitive) == 0) {
            sourceName = name;
            break;
        }
    }
    snapshot.names.append(sourceName);
    snapshot.variables.insert(driveName.toUpper(), sourceValue.value());
    snapshot.names = sortedEnvironmentVariableNames(snapshot.names);
    if (!rebuildEnvironmentBlock(snapshot))
        return snapshot;

    otherMappingsEqual = environmentSnapshotsEqualExcept(
        minimalEnvironment, snapshot, driveName);
    copiedValueMatches = snapshot.variables.value(driveName.toUpper()) == sourceValue.value();
    if (!otherMappingsEqual || !copiedValueMatches) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Drive-entry pair equality check failed");
    }
    return snapshot;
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
    QStringList presence;
    for (const QString &path : candidates)
        presence << (QFileInfo::exists(path) ? QStringLiteral("1") : QStringLiteral("0"));
    return QStringLiteral("checked=%1 present-bits=%2")
        .arg(presence.size()).arg(presence.join(QString()));
}

bool containsAbsoluteWindowsPath(const QString &value)
{
    for (int index = 0; index < value.size(); ++index) {
        if (value.at(index) == QLatin1Char('\\') && index + 1 < value.size()
            && value.at(index + 1) == QLatin1Char('\\')) {
            return true;
        }
        if (index + 2 < value.size()
            && ((value.at(index) >= QLatin1Char('A') && value.at(index) <= QLatin1Char('Z'))
                || (value.at(index) >= QLatin1Char('a') && value.at(index) <= QLatin1Char('z')))
            && value.at(index + 1) == QLatin1Char(':')
            && (value.at(index + 2) == QLatin1Char('\\')
                || value.at(index + 2) == QLatin1Char('/'))) {
            return true;
        }
    }
    return false;
}

QStringList redactedDiagnosticArguments(const QStringList &arguments)
{
    QStringList redacted = arguments;
    bool redactNextPath = false;
    for (QString &argument : redacted) {
        if (redactNextPath || containsAbsoluteWindowsPath(argument)) {
            argument = QStringLiteral("<redacted path>");
            redactNextPath = false;
            continue;
        }
        if (argument == QStringLiteral("--diagnostic-status-file"))
            redactNextPath = true;
        argument.replace(QStringLiteral("WT_CMD_INITIAL_COMMAND_MARKER"),
                         QStringLiteral("<fixed startup marker>"));
    }
    return redacted;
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
    std::atomic<int> pumpsRemaining{0};
    std::atomic<bool> eof{false};
};

struct Scenario {
    QString label;
    QString executable;
    QStringList arguments;
    bool controlChild = false;
    bool withJob = true;
    int observeMs = 1400;
    bool inputProbe = false;
    bool cmdInputCanary = false;
    bool useStartfUseStdHandles = true;
    bool stdioPipe = false;
    QString workingDirectoryOverride;
    bool cmdStartupResultMarker = false;
    bool cmdStartupCommandMarker = false;
    bool cmdRawCommandTail = false;
    bool minimalCmdEnvironment = false;
    bool minimalCmdEnvironmentWithDriveD = false;
    bool captureFileIoEtw = false;
};

struct ScenarioResult {
    bool harnessPassed = false;
    bool behavioralGatePassed = false;
};

enum ControlStatusField : size_t {
    StartupFlags,
    StartupStdInHandle, StartupStdOutHandle, StartupStdErrHandle,
    StdInHandle, StdOutHandle, StdErrHandle,
    StdInNull, StdInInvalid, StdInFileType, StdInFileTypeError,
    StdInConsoleModeOk, StdInConsoleModeError,
    StdOutNull, StdOutInvalid, StdOutFileType, StdOutFileTypeError,
    StdOutConsoleModeOk, StdOutConsoleModeError,
    StdErrNull, StdErrInvalid, StdErrFileType, StdErrFileTypeError,
    StdErrConsoleModeOk, StdErrConsoleModeError,
    StdOutWriteAttempted, StdOutWriteOk, StdOutWritten, StdOutExpected, StdOutWriteError,
    ConOutOpenOk, ConOutOpenError, ConOutHandle, ConOutNull, ConOutInvalid,
    ConOutFileType, ConOutFileTypeError, ConOutConsoleModeOk, ConOutConsoleModeError,
    ConOutWriteAttempted, ConOutWriteOk, ConOutWritten, ConOutExpected, ConOutWriteError,
    InputReadAttempted, InputReadCompleted, InputReadOk, InputReadBytes, InputReadExpected,
    InputReadError, InputTokenMatch,
    ControlStatusFieldCount
};

constexpr const char *ControlStatusFieldNames[] = {
    "startupFlags",
    "startupStdInHandle", "startupStdOutHandle", "startupStdErrHandle",
    "stdinHandle", "stdoutHandle", "stderrHandle",
    "stdinNull", "stdinInvalid", "stdinFileType", "stdinFileTypeError",
    "stdinConsoleModeOk", "stdinConsoleModeError",
    "stdoutNull", "stdoutInvalid", "stdoutFileType", "stdoutFileTypeError",
    "stdoutConsoleModeOk", "stdoutConsoleModeError",
    "stderrNull", "stderrInvalid", "stderrFileType", "stderrFileTypeError",
    "stderrConsoleModeOk", "stderrConsoleModeError",
    "stdoutWriteAttempted", "stdoutWriteOk", "stdoutWritten", "stdoutExpected", "stdoutWriteError",
    "conoutOpenOk", "conoutOpenError", "conoutHandle", "conoutNull", "conoutInvalid",
    "conoutFileType", "conoutFileTypeError", "conoutConsoleModeOk", "conoutConsoleModeError",
    "conoutWriteAttempted", "conoutWriteOk", "conoutWritten", "conoutExpected", "conoutWriteError",
    "inputReadAttempted", "inputReadCompleted", "inputReadOk", "inputReadBytes", "inputReadExpected",
    "inputReadError", "inputTokenMatch"
};
static_assert(sizeof(ControlStatusFieldNames) / sizeof(ControlStatusFieldNames[0])
              == ControlStatusFieldCount);

struct NativeHandleProbe {
    quint64 value = 0;
    bool isNull = false;
    bool isInvalid = false;
    DWORD fileType = FILE_TYPE_UNKNOWN;
    DWORD fileTypeError = ERROR_SUCCESS;
    bool consoleModeOk = false;
    DWORD consoleModeError = ERROR_SUCCESS;
};

NativeHandleProbe probeHandle(HANDLE handle)
{
    NativeHandleProbe probe;
    probe.value = static_cast<quint64>(reinterpret_cast<quintptr>(handle));
    probe.isNull = handle == nullptr;
    probe.isInvalid = handle == INVALID_HANDLE_VALUE;
    SetLastError(ERROR_SUCCESS);
    probe.fileType = GetFileType(handle);
    probe.fileTypeError = GetLastError();
    DWORD consoleMode = 0;
    SetLastError(ERROR_SUCCESS);
    probe.consoleModeOk = GetConsoleMode(handle, &consoleMode) != 0;
    probe.consoleModeError = probe.consoleModeOk ? ERROR_SUCCESS : GetLastError();
    return probe;
}

struct ControlWriteStatus {
    bool present = false;
    std::array<quint64, ControlStatusFieldCount> fields{};
};

ControlWriteStatus controlWriteStatus(const QByteArray &record)
{
    const QList<QByteArray> parts = record.trimmed().split(',');
    if (parts.size() != static_cast<qsizetype>(ControlStatusFieldCount))
        return {};
    ControlWriteStatus status;
    for (qsizetype index = 0; index < parts.size(); ++index) {
        bool ok = false;
        status.fields[static_cast<size_t>(index)] = parts.at(index).toULongLong(&ok);
        if (!ok)
            return {};
    }
    status.present = true;
    return status;
}

ControlWriteStatus readControlStatusFile(const QString &path)
{
    QFile statusFile(path);
    if (!statusFile.open(QIODevice::ReadOnly))
        return {};
    const QByteArray bytes = statusFile.readAll();
    const bool readOk = statusFile.error() == QFileDevice::NoError;
    statusFile.close();
    return readOk ? controlWriteStatus(bytes) : ControlWriteStatus{};
}

bool writeControlStatusRecord(const QString &path,
                              const std::array<quint64, ControlStatusFieldCount> &fields)
{
    HANDLE file = CreateFileW(path.toStdWString().c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER zero{};
    const bool positioned = SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) != 0;
    const bool truncated = positioned && SetEndOfFile(file) != 0;
    bool writtenFully = false;
    if (truncated) {
        std::string record;
        for (size_t index = 0; index < fields.size(); ++index) {
            if (index != 0)
                record.push_back(',');
            record += std::to_string(fields[index]);
        }
        record += "\r\n";
        DWORD written = 0;
        const BOOL writeOk = WriteFile(file, record.data(),
            static_cast<DWORD>(record.size()), &written, nullptr);
        writtenFully = writeOk && written == static_cast<DWORD>(record.size());
        if (writtenFully)
            FlushFileBuffers(file);
    }
    CloseHandle(file);
    return writtenFully;
}

struct HandleIdentityResult {
    bool duplicateOk = false;
    DWORD duplicateError = ERROR_SUCCESS;
    bool comparedStdin = false;
    bool sameAsStdin = false;
    bool comparedStdout = false;
    bool sameAsStdout = false;
    bool comparedStderr = false;
    bool sameAsStderr = false;
};

using CompareObjectHandlesFn = BOOL(WINAPI *)(HANDLE, HANDLE);

CompareObjectHandlesFn compareObjectHandlesFunction()
{
    const HMODULE modules[] = {GetModuleHandleW(L"kernelbase.dll"),
                               GetModuleHandleW(L"kernel32.dll")};
    for (HMODULE module : modules) {
        if (module) {
            const auto function = reinterpret_cast<CompareObjectHandlesFn>(
                GetProcAddress(module, "CompareObjectHandles"));
            if (function)
                return function;
        }
    }
    return nullptr;
}

HandleIdentityResult compareChildHandleIdentity(HANDLE childProcess, quint64 childHandleValue,
                                                 HANDLE parentStdin, HANDLE parentStdout,
                                                 HANDLE parentStderr, CompareObjectHandlesFn compare)
{
    HandleIdentityResult result;
    if (!childProcess || childHandleValue == 0
        || childHandleValue == static_cast<quint64>(reinterpret_cast<quintptr>(INVALID_HANDLE_VALUE))) {
        result.duplicateError = ERROR_INVALID_HANDLE;
        return result;
    }

    HANDLE duplicate = nullptr;
    const HANDLE remoteHandle = reinterpret_cast<HANDLE>(static_cast<quintptr>(childHandleValue));
    if (!DuplicateHandle(childProcess, remoteHandle, GetCurrentProcess(), &duplicate,
                         0, FALSE, DUPLICATE_SAME_ACCESS)) {
        result.duplicateError = GetLastError();
        return result;
    }
    result.duplicateOk = true;
    if (compare) {
        if (parentStdin && parentStdin != INVALID_HANDLE_VALUE) {
            result.sameAsStdin = compare(duplicate, parentStdin) != 0;
            result.comparedStdin = true;
        }
        if (parentStdout && parentStdout != INVALID_HANDLE_VALUE) {
            result.sameAsStdout = compare(duplicate, parentStdout) != 0;
            result.comparedStdout = true;
        }
        if (parentStderr && parentStderr != INVALID_HANDLE_VALUE) {
            result.sameAsStderr = compare(duplicate, parentStderr) != 0;
            result.comparedStderr = true;
        }
    }
    CloseHandle(duplicate);
    return result;
}

ScenarioResult runScenario(const Scenario &scenario, const QString &workingDirectory,
                           const EnvironmentSnapshot &parentEnvironment,
                           const EnvironmentSnapshot &productionEnvironment)
{
    const QString effectiveWorkingDirectory = scenario.workingDirectoryOverride.isEmpty()
        ? workingDirectory : scenario.workingDirectoryOverride;
    auto events = std::make_shared<EventLog>();
    auto capture = std::make_shared<Capture>();
    const ConPtyApi api = conPtyApi();
    HANDLE inputRead = INVALID_HANDLE_VALUE;
    HANDLE inputWrite = INVALID_HANDLE_VALUE;
    HANDLE outputRead = INVALID_HANDLE_VALUE;
    HANDLE outputWrite = INVALID_HANDLE_VALUE;
    HANDLE errorRead = INVALID_HANDLE_VALUE;
    HANDLE errorWrite = INVALID_HANDLE_VALUE;
    HANDLE process = nullptr;
    HANDLE primaryThread = nullptr;
    HANDLE job = nullptr;
    HPCON console = nullptr;
    PPROC_THREAD_ATTRIBUTE_LIST attributes = nullptr;
    std::vector<unsigned char> attributeStorage;
    std::vector<std::thread> outputPumps;
    std::thread closeThread;
    QString sideChannelPath;
    std::unique_ptr<WindowsFileIoEtwCapture> fileIoEtw;
    bool failed = false;
    bool behavioralPrerequisitePassed = true;
    bool behavioralGateEvaluated = false;
    bool behavioralGatePassed = true;
    bool processWasCreated = false;
    bool childHandleIdentityCheckPassed = false;
    bool parentStartupConfigCheckPassed = false;
    bool cmdCanaryWriteAttempted = false;
    bool cmdCanaryWritePassed = false;
    bool cmdCanaryAliveThroughObservation = false;
    bool cmdCanaryInputContainsResult = false;
    bool processExited = false;
    DWORD completedExitCode = STILL_ACTIVE;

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
        if (fileIoEtw) {
            fileIoEtw->finish();
            for (const QString &line : fileIoEtw->report())
                events->add(line);
        }
        for (std::thread &pump : outputPumps) {
            if (!pump.joinable())
                continue;
            if (capture->eof.load(std::memory_order_acquire))
                pump.join();
            else
                pump.detach();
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
        const QByteArray expectedConOutMarker("WT_CONPTY_CONOUT_PROBE");
        const QByteArray expectedCmdCanary("WT_CMD_PERSISTENCE_CANARY");
        const QByteArray expectedStartupCommandMarker("WT_CMD_INITIAL_COMMAND_MARKER");
        const QString decodedOutput = QString::fromLocal8Bit(raw);
        const bool markerFound = raw.contains(expectedMarker);
        const bool conOutMarkerFound = raw.contains(expectedConOutMarker);
        const bool cmdCanaryFound = decodedOutput.contains(
            QString::fromLatin1(expectedCmdCanary.constData(), expectedCmdCanary.size()));
        const bool startupCommandMarkerFound = raw.contains(expectedStartupCommandMarker);
        const QString pathError = QStringLiteral("The system cannot find the path specified.");
        const int startupMarkerOffset = decodedOutput.indexOf(
            QString::fromLatin1(expectedStartupCommandMarker.constData(),
                                expectedStartupCommandMarker.size()), 0, Qt::CaseInsensitive);
        const int pathErrorOffset = decodedOutput.indexOf(pathError, 0, Qt::CaseInsensitive);
        const QString startupMarkerBeforePathError = startupMarkerOffset < 0 || pathErrorOffset < 0
            ? QStringLiteral("not-applicable")
            : (startupMarkerOffset < pathErrorOffset ? QStringLiteral("yes")
                                                     : QStringLiteral("no"));
        QByteArray sideChannelRecord;
        bool sideChannelFileRead = false;
        if (scenario.controlChild && !sideChannelPath.isEmpty()) {
            QFile statusFile(sideChannelPath);
            if (statusFile.open(QIODevice::ReadOnly)) {
                sideChannelRecord = statusFile.readAll();
                sideChannelFileRead = statusFile.error() == QFileDevice::NoError;
                statusFile.close();
            }
            QFile::remove(sideChannelPath);
        }
        const ControlWriteStatus writeStatus = controlWriteStatus(sideChannelRecord);
        const bool childStartupUseStdHandlesObserved = writeStatus.present
            && (writeStatus.fields[StartupFlags] & STARTF_USESTDHANDLES) != 0;
        if (scenario.controlChild) {
            events->add(QStringLiteral("child-startup-use-std-handles-flag-observed=%1 "
                                       "child-reported-hStdInput=%2 child-reported-hStdOutput=%3 "
                                       "child-reported-hStdError=%4")
                .arg(childStartupUseStdHandlesObserved ? 1 : 0)
                .arg(writeStatus.present ? writeStatus.fields[StartupStdInHandle] : 0)
                .arg(writeStatus.present ? writeStatus.fields[StartupStdOutHandle] : 0)
                .arg(writeStatus.present ? writeStatus.fields[StartupStdErrHandle] : 0));
        }
        const bool inputProbePassed = !scenario.inputProbe || (writeStatus.present
            && writeStatus.fields[InputReadAttempted] == 1
            && writeStatus.fields[InputReadCompleted] == 1
            && writeStatus.fields[InputReadOk] == 1
            && writeStatus.fields[InputReadBytes] > 0
            && writeStatus.fields[InputTokenMatch] == 1);
        if (scenario.controlChild) {
            QStringList statusFields;
            if (writeStatus.present) {
                for (size_t index = 0; index < ControlStatusFieldCount; ++index) {
                    statusFields.append(QStringLiteral("%1=%2")
                        .arg(QString::fromLatin1(ControlStatusFieldNames[index]))
                        .arg(writeStatus.fields[index]));
                }
            }
            events->add(QStringLiteral("stdout-token=%1 stdout-token-bytes=%2 conout-token=%3 "
                                       "conout-token-bytes=%4 status-file-read=%5 status-record-valid=%6 "
                                       "child-status-numeric-fields=%7")
                .arg(markerFound ? QStringLiteral("matched") : QStringLiteral("not-matched"))
                .arg(expectedMarker.size())
                .arg(conOutMarkerFound ? QStringLiteral("matched") : QStringLiteral("not-matched"))
                .arg(expectedConOutMarker.size())
                .arg(sideChannelFileRead ? 1 : 0)
                .arg(writeStatus.present ? 1 : 0)
                .arg(statusFields.join(QLatin1Char(' '))));
        }
        if (scenario.cmdInputCanary) {
            events->add(QStringLiteral("cmd-input-canary write-attempted=%1 write-passed=%2 "
                                       "written-marker=%3 marker-bytes=%4 alive-through-observation=%5 "
                                       "input-contains-result-token=%6")
                .arg(cmdCanaryWriteAttempted ? 1 : 0)
                .arg(cmdCanaryWritePassed ? 1 : 0)
                .arg(cmdCanaryFound ? QStringLiteral("matched") : QStringLiteral("not-matched"))
                .arg(expectedCmdCanary.size())
                .arg(cmdCanaryAliveThroughObservation ? 1 : 0)
                .arg(cmdCanaryInputContainsResult ? 1 : 0));
        }
        if (scenario.cmdStartupResultMarker) {
            events->add(QStringLiteral("cmd-startup-result decoded-fixed-marker=%1 marker-bytes=%2 "
                                       "process-exited=%3 exit-code=%4")
                .arg(cmdCanaryFound ? QStringLiteral("matched") : QStringLiteral("not-matched"))
                .arg(expectedCmdCanary.size())
                .arg(processExited ? 1 : 0)
                .arg(completedExitCode));
        }
        if (scenario.cmdStartupCommandMarker) {
            events->add(QStringLiteral("cmd-startup-command-marker seen=%1 before-path-error=%2 "
                                       "marker-bytes=%3 typed-canary=%4")
                .arg(startupCommandMarkerFound ? 1 : 0)
                .arg(startupMarkerBeforePathError)
                .arg(expectedStartupCommandMarker.size())
                .arg(cmdCanaryFound ? QStringLiteral("matched") : QStringLiteral("not-matched")));
        }
        if (scenario.cmdInputCanary || scenario.cmdStartupResultMarker
            || scenario.cmdStartupCommandMarker) {
            const QString failureClass = raw.isEmpty()
                ? QStringLiteral("no-output")
                : (decodedOutput.contains(pathError, Qt::CaseInsensitive)
                       ? QStringLiteral("path-not-found") : QStringLiteral("other-output"));
            events->add(QStringLiteral("cmd-fixed-error-class=%1").arg(failureClass));
        }
        behavioralGateEvaluated = processWasCreated
            && (scenario.controlChild || scenario.cmdStartupResultMarker
                || scenario.cmdStartupCommandMarker || scenario.cmdInputCanary);
        behavioralGatePassed = true;
        if (behavioralGateEvaluated && scenario.controlChild) {
            behavioralGatePassed = markerFound && sideChannelFileRead && writeStatus.present
                && parentStartupConfigCheckPassed && childHandleIdentityCheckPassed
                && writeStatus.fields[StdOutWriteAttempted] == 1
                && writeStatus.fields[StdOutWriteOk] == 1
                && writeStatus.fields[StdOutWritten] == writeStatus.fields[StdOutExpected]
                && writeStatus.fields[StdOutWriteError] == ERROR_SUCCESS
                && conOutMarkerFound && writeStatus.fields[ConOutOpenOk] == 1
                && writeStatus.fields[ConOutWriteAttempted] == 1
                && writeStatus.fields[ConOutWriteOk] == 1
                && writeStatus.fields[ConOutWritten] == writeStatus.fields[ConOutExpected]
                && writeStatus.fields[ConOutWriteError] == ERROR_SUCCESS && inputProbePassed;
        } else if (behavioralGateEvaluated && scenario.cmdStartupResultMarker) {
            behavioralGatePassed = parentStartupConfigCheckPassed && cmdCanaryFound
                && processExited && completedExitCode == 0;
        } else if (behavioralGateEvaluated && scenario.cmdStartupCommandMarker) {
            behavioralGatePassed = parentStartupConfigCheckPassed && startupCommandMarkerFound
                && cmdCanaryWritePassed && cmdCanaryFound && cmdCanaryAliveThroughObservation
                && !cmdCanaryInputContainsResult;
        } else if (behavioralGateEvaluated && scenario.cmdInputCanary) {
            behavioralGatePassed = parentStartupConfigCheckPassed && cmdCanaryWritePassed
                && cmdCanaryFound && cmdCanaryAliveThroughObservation
                && !cmdCanaryInputContainsResult;
        }
        behavioralGatePassed = behavioralGatePassed && behavioralPrerequisitePassed;
        events->add(QStringLiteral("scenario-gates harness=%1 behavioral=%2")
            .arg(failed ? QStringLiteral("failed") : QStringLiteral("passed"))
            .arg(!behavioralGateEvaluated ? QStringLiteral("not-evaluated")
                : (behavioralGatePassed ? QStringLiteral("passed") : QStringLiteral("failed"))));
        std::cout << "\n=== Windows shell launch diagnostic: "
                  << scenario.label.toUtf8().constData() << " ===\n";
        for (const QString &line : events->snapshot())
            std::cout << line.toUtf8().constData() << '\n';
        std::cout << "captured-output-bytes=" << raw.size()
                  << " output-received=" << (raw.isEmpty() ? "no" : "yes")
                  << " fixed-control-marker="
                  << (scenario.controlChild ? (markerFound ? "matched" : "not-matched") : "not-applicable")
                  << " conout-control-marker="
                  << (scenario.controlChild ? (conOutMarkerFound ? "matched" : "not-matched") : "not-applicable")
                  << " input-probe="
                  << (scenario.inputProbe ? (inputProbePassed ? "passed" : "failed-or-incomplete") : "not-applicable")
                  << " cmd-input-canary="
                  << (scenario.cmdInputCanary ? (cmdCanaryFound ? "matched" : "not-matched") : "not-applicable")
                  << " cmd-startup-marker="
                  << (scenario.cmdStartupCommandMarker
                          ? (startupCommandMarkerFound ? "seen" : "not-seen") : "not-applicable")
                  << " cmd-startup-marker-before-path-error="
                  << (scenario.cmdStartupCommandMarker
                          ? startupMarkerBeforePathError.toUtf8().constData() : "not-applicable")
                  << " decoded-cmd-result-marker="
                  << ((scenario.cmdInputCanary || scenario.cmdStartupResultMarker
                       || scenario.cmdStartupCommandMarker)
                          ? (cmdCanaryFound ? "matched" : "not-matched") : "not-applicable")
                  << " process-exited=" << (processExited ? "yes" : "no")
                  << " process-exit-code=" << completedExitCode
                  << " status-file-read=" << (sideChannelFileRead ? "yes" : "no")
                  << "\n"
                  << "=== end diagnostic ===\n" << std::flush;
        return behavioralGatePassed;
    };
    const auto finishScenario = [&] {
        printResult();
        return ScenarioResult{!failed, !behavioralGateEvaluated || behavioralGatePassed};
    };
    const auto cleanupBeforePumps = [&] {
        if (attributes)
            DeleteProcThreadAttributeList(attributes);
        closeHandle(inputRead);
        closeHandle(inputWrite);
        closeHandle(outputRead);
        closeHandle(outputWrite);
        closeHandle(errorRead);
        closeHandle(errorWrite);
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

    if (scenario.controlChild) {
        QTemporaryFile statusFile(QDir(effectiveWorkingDirectory).filePath(
            QStringLiteral("conpty-control-status-XXXXXX.txt")));
        statusFile.setAutoRemove(false);
        if (!statusFile.open()) {
            recordFailure(QStringLiteral("control-status-file-create"), ERROR_CANNOT_MAKE);
            return finishScenario();
        }
        sideChannelPath = statusFile.fileName();
        statusFile.close();
    }

    events->add(QStringLiteral("scenario:start architecture=%1 control=%2 job=%3 "
                               "env=application-compatible-built-block")
        .arg(scenario.stdioPipe ? QStringLiteral("stdio-pipes") : QStringLiteral("conpty"))
        .arg(scenario.controlChild ? 1 : 0).arg(scenario.withJob ? 1 : 0));
    if (!scenario.stdioPipe && (!api.create || !api.close)) {
        recordFailure(QStringLiteral("conpty-api"), ERROR_PROC_NOT_FOUND);
        return finishScenario();
    }
    SECURITY_ATTRIBUTES inheritablePipeSecurity{};
    inheritablePipeSecurity.nLength = sizeof(inheritablePipeSecurity);
    inheritablePipeSecurity.bInheritHandle = TRUE;
    LPSECURITY_ATTRIBUTES pipeSecurity = scenario.stdioPipe ? &inheritablePipeSecurity : nullptr;
    const BOOL inputPipeCreated = CreatePipe(&inputRead, &inputWrite, pipeSecurity, 64 * 1024);
    const BOOL outputPipeCreated = inputPipeCreated
        && CreatePipe(&outputRead, &outputWrite, pipeSecurity, 64 * 1024);
    const BOOL errorPipeCreated = outputPipeCreated && (!scenario.stdioPipe
        || CreatePipe(&errorRead, &errorWrite, pipeSecurity, 64 * 1024));
    if (!inputPipeCreated || !outputPipeCreated || !errorPipeCreated) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("pipe-create"), error);
        cleanupBeforePumps();
        return finishScenario();
    }
    if (scenario.stdioPipe) {
        const bool parentEndsNonInheritable = SetHandleInformation(inputWrite, HANDLE_FLAG_INHERIT, 0)
            && SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0)
            && SetHandleInformation(errorRead, HANDLE_FLAG_INHERIT, 0);
        if (!parentEndsNonInheritable) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("stdio-parent-handle-inheritance"), error);
            cleanupBeforePumps();
            return finishScenario();
        }
        events->add(QStringLiteral("stdio-pipes:create-done inheritable-child-ends=1 "
                                   "noninheritable-parent-ends=1 stdout-stderr=separate"));
    } else {
        events->add(QStringLiteral("conpty-pipes:create-done inheritHandles=0 buffer=65536"));
        COORD size{80, 24};
        const HRESULT createdConsole = api.create(size, inputRead, outputWrite, 0, &console);
        if (FAILED(createdConsole)) {
            recordFailure(QStringLiteral("pseudoconsole-create-hr"), static_cast<DWORD>(createdConsole));
            cleanupBeforePumps();
            return finishScenario();
        }
        events->add(QStringLiteral("pseudoconsole-create:done"));
    }

    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    attributeStorage.resize(attributeBytes);
    attributes = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("attribute-list-init"), error);
        cleanupBeforePumps();
        return finishScenario();
    }
    HANDLE stdioChildHandles[] = {inputRead, outputWrite, errorWrite};
    const bool attributeUpdated = scenario.stdioPipe
        ? UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                    stdioChildHandles, sizeof(stdioChildHandles), nullptr, nullptr) != 0
        : UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    console, sizeof(HPCON), nullptr, nullptr) != 0;
    if (!attributeUpdated) {
        const DWORD error = GetLastError();
        recordFailure(scenario.stdioPipe ? QStringLiteral("attribute-handle-list")
                                         : QStringLiteral("attribute-console"), error);
        cleanupBeforePumps();
        return finishScenario();
    }
    events->add(scenario.stdioPipe
        ? QStringLiteral("startup-attribute:explicit-handle-list=stdin,stdout,stderr")
        : QStringLiteral("startup-attribute:pseudoconsole=done"));

    QStringList arguments = scenario.arguments;
    if (scenario.controlChild) {
        arguments << QStringLiteral("--diagnostic-hold-ms") << QStringLiteral("5000")
                  << QStringLiteral("--diagnostic-status-file") << sideChannelPath;
        if (scenario.inputProbe)
            arguments << QStringLiteral("--diagnostic-input-probe");
    }
    const std::wstring commandLine = scenario.cmdRawCommandTail
        ? makeCmdRawTailCommandLine(scenario.executable,
                                    QStringLiteral(" /K @echo WT_CMD_INITIAL_COMMAND_MARKER"))
        : makeCommandLine(scenario.executable, arguments);
    const std::wstring executablePath = scenario.executable.toStdWString();
    const std::wstring workingDirectoryPath = effectiveWorkingDirectory.toStdWString();
    const QStringList loggedArguments = redactedDiagnosticArguments(arguments);
    const QString loggedExecutable = QStringLiteral("<redacted executable>");
    const QString loggedArgumentsValue = scenario.cmdRawCommandTail
        ? QStringLiteral("<redacted cmd raw tail>")
        : loggedArguments.join(QLatin1Char(' '));
    const QString loggedCommandLine = scenario.cmdRawCommandTail
        ? QStringLiteral("%1 <redacted cmd raw tail>").arg(loggedExecutable)
        : wideString(makeCommandLine(loggedExecutable, loggedArguments));
    const QString loggedWorkingDirectory = QStringLiteral("<redacted cwd>");
    events->add(QStringLiteral("executable=%1").arg(loggedExecutable));
    events->add(QStringLiteral("arguments=%1").arg(loggedArgumentsValue));
    events->add(QStringLiteral("command-line=%1").arg(loggedCommandLine));
    events->add(QStringLiteral("CreateProcessW-application-name=explicit resolved executable"));
    if (scenario.cmdInputCanary) {
        const bool expectedSwitchPresent = scenario.arguments.contains(QStringLiteral("/K"));
        events->add(QStringLiteral("cmd-switch-serialization=product-quoted argv0-quoted=1 "
                                   "expected-/K-present=%1 canary-assertion=required "
                                   "launch-architecture=%2 startup-std-handles-flag=%3 "
                                   "std-handle-layout=%4")
            .arg(expectedSwitchPresent ? 1 : 0)
            .arg(scenario.stdioPipe ? QStringLiteral("stdio-pipes") : QStringLiteral("conpty"))
            .arg(scenario.stdioPipe || scenario.useStartfUseStdHandles ? 1 : 0)
            .arg(scenario.stdioPipe ? QStringLiteral("explicit-inherited-handles")
                                    : QStringLiteral("all-null")));
    }
    if (scenario.cmdRawCommandTail) {
        events->add(QStringLiteral("cmd-command-tail-serialization=raw-cmd-tail ")
                    + QStringLiteral("quoted-executable=1 intended-command-text-matches=1 ")
                    + QStringLiteral("raw-tail-logged=0"));
    }
    events->add(QStringLiteral("cwd=%1").arg(loggedWorkingDirectory));

    const DWORD executableAttributes = GetFileAttributesW(executablePath.c_str());
    const DWORD executableAttributeError = executableAttributes == INVALID_FILE_ATTRIBUTES
        ? GetLastError() : ERROR_SUCCESS;
    const bool executableIsFile = executableAttributes != INVALID_FILE_ATTRIBUTES
        && (executableAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    events->add(QStringLiteral("executable-probe exists=%1 is-file=%2 attributes=%3 winerr=%4")
        .arg(executableAttributes != INVALID_FILE_ATTRIBUTES ? 1 : 0)
        .arg(executableIsFile ? 1 : 0)
        .arg(executableAttributes == INVALID_FILE_ATTRIBUTES
                 ? QStringLiteral("invalid")
                 : QString::number(executableAttributes, 16))
        .arg(executableAttributeError));
    const DWORD workingDirectoryAttributes = GetFileAttributesW(workingDirectoryPath.c_str());
    const DWORD workingDirectoryAttributeError = workingDirectoryAttributes == INVALID_FILE_ATTRIBUTES
        ? GetLastError() : ERROR_SUCCESS;
    const bool workingDirectoryIsDirectory = workingDirectoryAttributes != INVALID_FILE_ATTRIBUTES
        && (workingDirectoryAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    events->add(QStringLiteral("cwd-probe exists=%1 is-directory=%2 attributes=%3 winerr=%4")
        .arg(workingDirectoryAttributes != INVALID_FILE_ATTRIBUTES ? 1 : 0)
        .arg(workingDirectoryIsDirectory ? 1 : 0)
        .arg(workingDirectoryAttributes == INVALID_FILE_ATTRIBUTES
                 ? QStringLiteral("invalid")
                 : QString::number(workingDirectoryAttributes, 16))
        .arg(workingDirectoryAttributeError));
    if (!executableIsFile || !workingDirectoryIsDirectory) {
        recordFailure(!executableIsFile ? QStringLiteral("executable-path-validation")
                                         : QStringLiteral("working-directory-validation"),
                      !executableIsFile ? executableAttributeError : workingDirectoryAttributeError);
        cleanupBeforePumps();
        return finishScenario();
    }

    const EnvironmentSnapshot currentParentEnvironment = captureParentEnvironment();
    const bool parentSnapshotEqual = environmentSnapshotsEqual(parentEnvironment,
                                                               currentParentEnvironment);
    const bool criticalEqual = criticalEnvironmentValuesEqual(parentEnvironment,
                                                               currentParentEnvironment);
    const bool productionMapEqual = environmentSnapshotsEqual(currentParentEnvironment,
                                                              productionEnvironment);
    const bool environmentCheckPassed = parentSnapshotEqual && criticalEqual && productionMapEqual;
    events->add(QStringLiteral("environment-preflight lpEnvironment=production-qprocess-block "
                               "reference-variable-count=%1 current-variable-count=%2 "
                               "parent-map-equal=%3 critical-variable-names=%4 "
                               "critical-values-equal=%5 production-map-equal=%6")
        .arg(parentEnvironment.names.size())
        .arg(currentParentEnvironment.names.size())
        .arg(parentSnapshotEqual ? 1 : 0)
        .arg(criticalEnvironmentNames())
        .arg(criticalEqual ? 1 : 0)
        .arg(productionMapEqual ? 1 : 0));
    if (!environmentCheckPassed) {
        recordFailure(QStringLiteral("environment-equivalence-check"), ERROR_INVALID_DATA);
        cleanupBeforePumps();
        return finishScenario();
    }
    EnvironmentSnapshot launchEnvironment = productionEnvironment;
    if (scenario.minimalCmdEnvironment) {
        QStringList omittedOptionalNames;
        launchEnvironment = minimalCmdEnvironmentSnapshot(productionEnvironment,
                                                          omittedOptionalNames);
        if (scenario.minimalCmdEnvironmentWithDriveD) {
            bool fullHasSingleDriveEntry = false;
            bool minimalHasNoDriveEntry = false;
            bool otherMappingsEqual = false;
            bool copiedValueMatches = false;
            const EnvironmentSnapshot minimalEnvironment = launchEnvironment;
            launchEnvironment = minimalCmdEnvironmentWithDriveD(
                productionEnvironment, minimalEnvironment, fullHasSingleDriveEntry,
                minimalHasNoDriveEntry, otherMappingsEqual, copiedValueMatches);
            events->add(QStringLiteral("scenario-environment mode=minimal-plus-drive-d "
                                       "full-drive-d-count=%1 minimal-drive-d-count=%2 "
                                       "other-mappings-equal=%3 copied-value-matches=%4 "
                                       "variable-count=%5 values-logged=0 "
                                       "block=sorted-UTF16-double-NUL pair-valid=%6")
                .arg(environmentEntryCount(productionEnvironment, QStringLiteral("=D:")))
                .arg(environmentEntryCount(minimalEnvironment, QStringLiteral("=D:")))
                .arg(otherMappingsEqual ? 1 : 0)
                .arg(copiedValueMatches ? 1 : 0)
                .arg(launchEnvironment.names.size())
                .arg(launchEnvironment.valid ? 1 : 0));
        }
        events->add(QStringLiteral("scenario-environment mode=%1 "
                                   "variable-count=%2 required-names=%3 included-names=%4 "
                                   "omitted-optional-names=%5 values-copied-from-production=1 "
                                   "values-logged=0 block=sorted-UTF16-double-NUL selection-error=%6")
            .arg(scenario.minimalCmdEnvironmentWithDriveD
                     ? QStringLiteral("minimal-plus-drive-d-from-production-qprocess-block")
                     : QStringLiteral("minimal-from-production-qprocess-block"))
            .arg(launchEnvironment.names.size())
            .arg(minimalCmdRequiredEnvironmentNames().join(QLatin1Char(',')))
            .arg(launchEnvironment.names.join(QLatin1Char(',')))
            .arg(omittedOptionalNames.join(QLatin1Char(',')))
            .arg(launchEnvironment.error));
        if (!launchEnvironment.valid) {
            recordFailure(QStringLiteral("scenario-minimal-environment-validation"), ERROR_INVALID_DATA);
            cleanupBeforePumps();
            return finishScenario();
        }
    } else {
        events->add(QStringLiteral("scenario-environment mode=production-qprocess-block "
                                   "variable-count=%1 values-logged=0")
            .arg(launchEnvironment.names.size()));
    }
    wchar_t *environmentPointer = launchEnvironment.block.data();
    const HANDLE parentStdinHandle = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE parentStdoutHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE parentStderrHandle = GetStdHandle(STD_ERROR_HANDLE);
    const NativeHandleProbe parentStdin = probeHandle(parentStdinHandle);
    const NativeHandleProbe parentStdout = probeHandle(parentStdoutHandle);
    const NativeHandleProbe parentStderr = probeHandle(parentStderrHandle);
    events->add(QStringLiteral("parent-stdin-handle=%1 null=%2 invalid=%3 file-type=%4 file-type-error=%5")
        .arg(parentStdin.value)
        .arg(parentStdin.isNull ? 1 : 0)
        .arg(parentStdin.isInvalid ? 1 : 0)
        .arg(parentStdin.fileType)
        .arg(parentStdin.fileTypeError));
    events->add(QStringLiteral("parent-stdout-handle=%1 null=%2 invalid=%3 file-type=%4 file-type-error=%5 "
                               "console-mode-ok=%6 console-mode-error=%7")
        .arg(parentStdout.value)
        .arg(parentStdout.isNull ? 1 : 0)
        .arg(parentStdout.isInvalid ? 1 : 0)
        .arg(parentStdout.fileType)
        .arg(parentStdout.fileTypeError)
        .arg(parentStdout.consoleModeOk ? 1 : 0)
        .arg(parentStdout.consoleModeError));
    events->add(QStringLiteral("parent-stderr-handle=%1 null=%2 invalid=%3 file-type=%4 file-type-error=%5")
        .arg(parentStderr.value)
        .arg(parentStderr.isNull ? 1 : 0)
        .arg(parentStderr.isInvalid ? 1 : 0)
        .arg(parentStderr.fileType)
        .arg(parentStderr.fileTypeError));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    if (scenario.stdioPipe) {
        startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = inputRead;
        startup.StartupInfo.hStdOutput = outputWrite;
        startup.StartupInfo.hStdError = errorWrite;
    } else if (scenario.useStartfUseStdHandles) {
        // Preserve the product-style ConPTY setup: the pseudoconsole supplies
        // child console streams and the explicit standard handles are null.
        startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
    }
    startup.lpAttributeList = attributes;
    const bool startupFlagSet = (startup.StartupInfo.dwFlags & STARTF_USESTDHANDLES) != 0;
    const bool stdHandlesNull = startup.StartupInfo.hStdInput == nullptr
        && startup.StartupInfo.hStdOutput == nullptr
        && startup.StartupInfo.hStdError == nullptr;
    const bool stdioHandlesMatch = startup.StartupInfo.hStdInput == inputRead
        && startup.StartupInfo.hStdOutput == outputWrite
        && startup.StartupInfo.hStdError == errorWrite;
    parentStartupConfigCheckPassed = scenario.stdioPipe
        ? startupFlagSet && stdioHandlesMatch
        : startupFlagSet == scenario.useStartfUseStdHandles && stdHandlesNull;
    events->add(QStringLiteral("parent-startup-config use-std-handles=%1 expected-use-std-handles=%2 "
                               "std-handles-null=%3 stdio-handles-match=%4")
        .arg((startup.StartupInfo.dwFlags & STARTF_USESTDHANDLES) != 0 ? 1 : 0)
        .arg(scenario.stdioPipe ? 1 : (scenario.useStartfUseStdHandles ? 1 : 0))
        .arg(stdHandlesNull ? 1 : 0)
        .arg(stdioHandlesMatch ? 1 : 0));
    if (!parentStartupConfigCheckPassed) {
        recordFailure(QStringLiteral("parent-startup-config-check"), ERROR_INVALID_DATA);
        cleanupBeforePumps();
        return finishScenario();
    }
    PROCESS_INFORMATION processInfo{};
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    const BOOL inheritHandles = scenario.stdioPipe ? TRUE : FALSE;
    DWORD creationFlags = EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED
        | CREATE_UNICODE_ENVIRONMENT;
    if (scenario.stdioPipe)
        creationFlags |= CREATE_NO_WINDOW;
    events->add(QStringLiteral("CreateProcessW:start suspended=1 inheritHandles=%1 "
                              "startup-dwFlags=%2 std-handles-null=%3")
        .arg(inheritHandles ? 1 : 0)
        .arg(startup.StartupInfo.dwFlags)
        .arg(stdHandlesNull ? 1 : 0));
    if (scenario.captureFileIoEtw) {
        try {
            fileIoEtw = std::make_unique<WindowsFileIoEtwCapture>();
            const bool traceStarted = fileIoEtw->start();
            events->add(QStringLiteral("file-io-etw:observer-start=%1")
                .arg(traceStarted ? QStringLiteral("ready") : QStringLiteral("unavailable")));
        } catch (...) {
            events->add(QStringLiteral("file-io-etw:observer-start=unavailable"));
        }
    }
    const BOOL processCreated = CreateProcessW(executablePath.c_str(),
        mutableCommand.data(), nullptr, nullptr, inheritHandles, creationFlags,
        environmentPointer,
        workingDirectoryPath.c_str(), &startup.StartupInfo, &processInfo);
    DeleteProcThreadAttributeList(attributes);
    attributes = nullptr;
    if (!processCreated) {
        const DWORD error = GetLastError();
        recordFailure(QStringLiteral("CreateProcessW-result"), error);
        cleanupBeforePumps();
        return finishScenario();
    }
    process = processInfo.hProcess;
    primaryThread = processInfo.hThread;
    processWasCreated = true;
    if (fileIoEtw)
        fileIoEtw->setTargetProcessId(processInfo.dwProcessId);
    events->add(QStringLiteral("CreateProcessW:result=success pid=%1")
        .arg(processInfo.dwProcessId));
    closeHandle(inputRead);
    closeHandle(outputWrite);
    closeHandle(errorWrite);
    events->add(scenario.stdioPipe
        ? QStringLiteral("parent-child-stdio-endpoints:closed")
        : QStringLiteral("parent-conpty-endpoints:closed"));

    if (scenario.withJob) {
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("job-create"), error);
            cleanupBeforePumps();
            return finishScenario();
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                     &limits, sizeof(limits))
            || !AssignProcessToJobObject(job, process)) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("job-assign-or-configure"), error);
            cleanupBeforePumps();
            return finishScenario();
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
        return finishScenario();
    }
    events->add(QStringLiteral("ResumeThread:done previous-count=%1").arg(resumeCount));
    const auto processRunStarted = Clock::now();

    capture->pumpsRemaining.store(scenario.stdioPipe ? 2 : 1, std::memory_order_release);
    const auto startOutputPump = [&](HANDLE &readHandle, const QString &streamName) {
        auto sharedHandle = std::make_shared<HANDLE>(readHandle);
        readHandle = INVALID_HANDLE_VALUE;
        outputPumps.emplace_back([capture, events, sharedHandle, streamName] {
            events->add(QStringLiteral("%1-pump:start").arg(streamName));
            char buffer[4096];
            for (;;) {
                DWORD bytes = 0;
                const BOOL ok = ReadFile(*sharedHandle, buffer, sizeof(buffer), &bytes, nullptr);
                if (ok && bytes > 0) {
                    std::lock_guard<std::mutex> lock(capture->mutex);
                    capture->bytes.append(buffer, static_cast<int>(bytes));
                    continue;
                }
                const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
                capture->readError.store(error, std::memory_order_release);
                events->add(QStringLiteral("%1-pump:read-ended ok=%2 bytes=%3 winerr=%4")
                    .arg(streamName).arg(ok ? 1 : 0).arg(bytes).arg(error));
                break;
            }
            CloseHandle(*sharedHandle);
            *sharedHandle = INVALID_HANDLE_VALUE;
            events->add(QStringLiteral("%1-pump:done").arg(streamName));
            if (capture->pumpsRemaining.fetch_sub(1, std::memory_order_acq_rel) == 1)
                capture->eof.store(true, std::memory_order_release);
        });
    };
    startOutputPump(outputRead, QStringLiteral("stdout"));
    if (scenario.stdioPipe)
        startOutputPump(errorRead, QStringLiteral("stderr"));

    if (scenario.controlChild) {
        const auto statusWaitStarted = Clock::now();
        ControlWriteStatus aliveStatus;
        while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
                   - statusWaitStarted).count() < 1500) {
            aliveStatus = readControlStatusFile(sideChannelPath);
            if (aliveStatus.present && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
                break;
            if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
                break;
            Sleep(10);
        }

        const bool childAliveForComparison = aliveStatus.present
            && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        events->add(QStringLiteral("live-handle-snapshot present=%1 child-alive=%2 elapsed-ms=%3")
            .arg(aliveStatus.present ? 1 : 0)
            .arg(childAliveForComparison ? 1 : 0)
            .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
                - statusWaitStarted).count()));
        if (childAliveForComparison) {
            const CompareObjectHandlesFn compare = compareObjectHandlesFunction();
            const bool parentStdinComparable = parentStdinHandle
                && parentStdinHandle != INVALID_HANDLE_VALUE;
            const bool parentStdoutComparable = parentStdoutHandle
                && parentStdoutHandle != INVALID_HANDLE_VALUE;
            const bool parentStderrComparable = parentStderrHandle
                && parentStderrHandle != INVALID_HANDLE_VALUE;
            bool comparisonsComplete = compare != nullptr
                && (parentStdinComparable || parentStdoutComparable || parentStderrComparable);
            bool aliasesParentHandle = false;
            events->add(QStringLiteral("CompareObjectHandles-available=%1")
                .arg(compare ? 1 : 0));
            const std::array<std::pair<const char *, size_t>, 3> childHandles{{
                {"stdin", StdInHandle}, {"stdout", StdOutHandle}, {"stderr", StdErrHandle}
            }};
            for (const auto &entry : childHandles) {
                const HandleIdentityResult identity = compareChildHandleIdentity(
                    process, aliveStatus.fields[entry.second], parentStdinHandle,
                    parentStdoutHandle, parentStderrHandle, compare);
                comparisonsComplete = comparisonsComplete && identity.duplicateOk
                    && (!parentStdinComparable || identity.comparedStdin)
                    && (!parentStdoutComparable || identity.comparedStdout)
                    && (!parentStderrComparable || identity.comparedStderr);
                aliasesParentHandle = aliasesParentHandle || identity.sameAsStdin
                    || identity.sameAsStdout || identity.sameAsStderr;
                events->add(QStringLiteral("handle-identity child=%1 duplicate-ok=%2 duplicate-error=%3 "
                                           "compared-parent-stdin=%4 same-as-parent-stdin=%5 "
                                           "compared-parent-stdout=%6 same-as-parent-stdout=%7 "
                                           "compared-parent-stderr=%8 same-as-parent-stderr=%9")
                    .arg(QString::fromLatin1(entry.first))
                    .arg(identity.duplicateOk ? 1 : 0)
                    .arg(identity.duplicateError)
                    .arg(identity.comparedStdin ? 1 : 0)
                    .arg(identity.sameAsStdin ? 1 : 0)
                    .arg(identity.comparedStdout ? 1 : 0)
                    .arg(identity.sameAsStdout ? 1 : 0)
                    .arg(identity.comparedStderr ? 1 : 0)
                    .arg(identity.sameAsStderr ? 1 : 0));
            }
            childHandleIdentityCheckPassed = comparisonsComplete && !aliasesParentHandle;
            events->add(QStringLiteral("CONTROL-%1:child-std-handles-%2")
                .arg(childHandleIdentityCheckPassed ? QStringLiteral("PASS")
                                                    : QStringLiteral("FAIL"))
                .arg(aliasesParentHandle ? QStringLiteral("alias-parent-standard-handle")
                                         : (comparisonsComplete
                                             ? QStringLiteral("distinct-from-parent-standard-handles")
                                             : QStringLiteral("identity-comparison-incomplete"))));
            if (!childHandleIdentityCheckPassed)
                behavioralPrerequisitePassed = false;
        } else {
            events->add(QStringLiteral("handle-identity:skipped reason=child-not-confirmed-alive-with-status"));
        }

        if (scenario.inputProbe && childAliveForComparison) {
            constexpr char inputToken[] = "WT_CONPTY_STDIN_PROBE\r\n";
            DWORD inputWritten = 0;
            SetLastError(ERROR_SUCCESS);
            const BOOL inputWriteOk = WriteFile(inputWrite, inputToken,
                sizeof(inputToken) - 1, &inputWritten, nullptr);
            const DWORD inputWriteError = inputWriteOk ? ERROR_SUCCESS : GetLastError();
            events->add(QStringLiteral("pty-input-write ok=%1 written=%2 expected=%3 error=%4")
                .arg(inputWriteOk ? 1 : 0)
                .arg(inputWritten)
                .arg(sizeof(inputToken) - 1)
                .arg(inputWriteError));
            if (!inputWriteOk || inputWritten != sizeof(inputToken) - 1)
                behavioralPrerequisitePassed = false;

            const auto inputWaitStarted = Clock::now();
            ControlWriteStatus inputStatus = aliveStatus;
            while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
                       - inputWaitStarted).count() < 1200) {
                const ControlWriteStatus candidate = readControlStatusFile(sideChannelPath);
                if (candidate.present)
                    inputStatus = candidate;
                if (inputStatus.present && inputStatus.fields[InputReadCompleted] == 1)
                    break;
                if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
                    break;
                Sleep(10);
            }
            events->add(QStringLiteral("stdin-probe-completion=%1 elapsed-ms=%2")
                .arg(inputStatus.present && inputStatus.fields[InputReadCompleted] == 1
                    ? QStringLiteral("complete") : QStringLiteral("pending-or-no-result"))
                .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
                    - inputWaitStarted).count()));
        }
    }

    const auto observeStarted = Clock::now();
    bool reportedAlive = false;
    while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - observeStarted).count()
           < scenario.observeMs) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()
            - observeStarted).count();
        if (scenario.cmdInputCanary && !cmdCanaryWriteAttempted && elapsed >= 300) {
            cmdCanaryWriteAttempted = true;
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                constexpr char command[] = "echo %WT_CONPTY_DIAGNOSTIC_CANARY%\r";
                const QByteArray commandBytes(command, sizeof(command) - 1);
                cmdCanaryInputContainsResult = commandBytes.contains(
                    QByteArrayLiteral("WT_CMD_PERSISTENCE_CANARY"));
                DWORD written = 0;
                SetLastError(ERROR_SUCCESS);
                const BOOL ok = WriteFile(inputWrite, command, sizeof(command) - 1, &written, nullptr);
                const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
                cmdCanaryWritePassed = ok && written == sizeof(command) - 1
                    && !cmdCanaryInputContainsResult;
                events->add(QStringLiteral("cmd-input-write ok=%1 written=%2 expected=%3 error=%4 "
                                           "input-contains-result-token=%5")
                    .arg(ok ? 1 : 0).arg(written).arg(sizeof(command) - 1).arg(error)
                    .arg(cmdCanaryInputContainsResult ? 1 : 0));
            } else {
                events->add(QStringLiteral("cmd-input-write skipped reason=process-exited-before-canary"));
            }
        }
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
            break;
        if (!reportedAlive && elapsed >= 300) {
            events->add(QStringLiteral("process-observation:alive-at-%1ms").arg(elapsed));
            reportedAlive = true;
        }
        Sleep(10);
    }
    const bool exitedBeforeClose = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    cmdCanaryAliveThroughObservation = scenario.cmdInputCanary && !exitedBeforeClose;
    DWORD observedExitCode = STILL_ACTIVE;
    if (exitedBeforeClose) {
        GetExitCodeProcess(process, &observedExitCode);
        processExited = true;
        completedExitCode = observedExitCode;
        events->add(QStringLiteral("process-exit:observed code=%1 elapsed-ms=%2")
            .arg(observedExitCode)
            .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - processRunStarted).count()));
    }
    events->add(QStringLiteral("observation-result=%1 exit-code=%2 elapsed-ms=%3")
        .arg(exitedBeforeClose ? QStringLiteral("exited") : QStringLiteral("alive"))
        .arg(observedExitCode)
        .arg(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - processRunStarted).count()));

    if (scenario.stdioPipe) {
        closeHandle(inputWrite);
        events->add(QStringLiteral("stdio-input:closed-to-signal-eof"));
    } else {
        events->add(QStringLiteral("ClosePseudoConsole:request"));
        closeThread = std::thread([events, api, console] {
            events->add(QStringLiteral("ClosePseudoConsole:start"));
            api.close(console);
            events->add(QStringLiteral("ClosePseudoConsole:return"));
        });
        console = nullptr;
    }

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
        processExited = true;
        completedExitCode = exitCode;
        events->add(QStringLiteral("process-wait:exited code=%1").arg(exitCode));
    } else {
        events->add(QStringLiteral("process-wait:timeout result=%1").arg(processWait));
        failed = true;
    }

    if (closeThread.joinable()) {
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
    }

    const auto eofWaitStarted = Clock::now();
    while (!capture->eof.load(std::memory_order_acquire)
           && std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - eofWaitStarted).count()
                < 6000)
        Sleep(10);
    if (capture->eof.load(std::memory_order_acquire)) {
        for (std::thread &pump : outputPumps) {
            if (pump.joinable())
                pump.join();
        }
        events->add(QStringLiteral("output-pumps:eof-observed count=%1")
            .arg(scenario.stdioPipe ? 2 : 1));
    } else {
        events->add(QStringLiteral("output-pumps:eof-timeout-at-6000ms"));
        for (std::thread &pump : outputPumps) {
            if (pump.joinable())
                pump.detach();
        }
        failed = true;
    }
    closeHandle(primaryThread);
    closeHandle(process);
    closeHandle(job);

    if (scenario.controlChild && !reportedAlive) {
        events->add(QStringLiteral("CONTROL-FAIL:waiting child was not observed alive at 300ms"));
        behavioralPrerequisitePassed = false;
    } else if (scenario.controlChild) {
        events->add(QStringLiteral("CONTROL-PASS:waiting child survived beyond 300ms"));
    }
    return finishScenario();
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
    QCoreApplication app(argc, argv);
    const QStringList applicationArguments = app.arguments();
    if ((applicationArguments.size() == 5 || applicationArguments.size() == 6)
        && applicationArguments.at(1) == QStringLiteral("--diagnostic-hold-ms")
        && applicationArguments.at(3) == QStringLiteral("--diagnostic-status-file")) {
        const int duration = std::max(1, applicationArguments.at(2).toInt());
        const QString statusPath = applicationArguments.at(4);
        const bool inputProbe = applicationArguments.size() == 6
            && applicationArguments.at(5) == QStringLiteral("--diagnostic-input-probe");
        constexpr char stdoutMarker[] = "WT_CONPTY_WAIT_CONTROL_STARTED\r\n";
        constexpr char conOutMarker[] = "WT_CONPTY_CONOUT_PROBE\r\n";
        constexpr char inputToken[] = "WT_CONPTY_STDIN_PROBE";
        STARTUPINFOW startupInfo{};
        GetStartupInfoW(&startupInfo);
        const HANDLE stdinHandle = GetStdHandle(STD_INPUT_HANDLE);
        const HANDLE stdoutHandle = GetStdHandle(STD_OUTPUT_HANDLE);
        const HANDLE stderrHandle = GetStdHandle(STD_ERROR_HANDLE);
        const NativeHandleProbe stdinProbe = probeHandle(stdinHandle);
        const NativeHandleProbe stdoutProbe = probeHandle(stdoutHandle);
        const NativeHandleProbe stderrProbe = probeHandle(stderrHandle);

        SetLastError(ERROR_SUCCESS);
        HANDLE conOutHandle = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        const DWORD conOutOpenError = conOutHandle == INVALID_HANDLE_VALUE
            ? GetLastError() : ERROR_SUCCESS;
        const NativeHandleProbe conOutProbe = probeHandle(conOutHandle);

        std::array<quint64, ControlStatusFieldCount> statusFields{};
        statusFields[StartupFlags] = startupInfo.dwFlags;
        statusFields[StartupStdInHandle] = static_cast<quint64>(
            reinterpret_cast<quintptr>(startupInfo.hStdInput));
        statusFields[StartupStdOutHandle] = static_cast<quint64>(
            reinterpret_cast<quintptr>(startupInfo.hStdOutput));
        statusFields[StartupStdErrHandle] = static_cast<quint64>(
            reinterpret_cast<quintptr>(startupInfo.hStdError));
        const auto saveHandleProbe = [&statusFields](size_t valueIndex, size_t nullIndex,
                                                      const NativeHandleProbe &probe) {
            statusFields[valueIndex] = probe.value;
            statusFields[nullIndex] = probe.isNull ? 1 : 0;
            statusFields[nullIndex + 1] = probe.isInvalid ? 1 : 0;
            statusFields[nullIndex + 2] = probe.fileType;
            statusFields[nullIndex + 3] = probe.fileTypeError;
            statusFields[nullIndex + 4] = probe.consoleModeOk ? 1 : 0;
            statusFields[nullIndex + 5] = probe.consoleModeError;
        };
        saveHandleProbe(StdInHandle, StdInNull, stdinProbe);
        saveHandleProbe(StdOutHandle, StdOutNull, stdoutProbe);
        saveHandleProbe(StdErrHandle, StdErrNull, stderrProbe);
        statusFields[ConOutOpenOk] = conOutOpenError == ERROR_SUCCESS ? 1 : 0;
        statusFields[ConOutOpenError] = conOutOpenError;
        saveHandleProbe(ConOutHandle, ConOutNull, conOutProbe);

        DWORD stdoutWritten = 0;
        SetLastError(ERROR_SUCCESS);
        const BOOL stdoutWriteOk = WriteFile(stdoutHandle, stdoutMarker,
            sizeof(stdoutMarker) - 1, &stdoutWritten, nullptr);
        const DWORD stdoutWriteError = stdoutWriteOk ? ERROR_SUCCESS : GetLastError();
        statusFields[StdOutWriteAttempted] = 1;
        statusFields[StdOutWriteOk] = stdoutWriteOk ? 1 : 0;
        statusFields[StdOutWritten] = stdoutWritten;
        statusFields[StdOutExpected] = sizeof(stdoutMarker) - 1;
        statusFields[StdOutWriteError] = stdoutWriteError;

        DWORD conOutWritten = 0;
        BOOL conOutWriteOk = FALSE;
        DWORD conOutWriteError = ERROR_SUCCESS;
        if (conOutHandle != INVALID_HANDLE_VALUE && conOutHandle != nullptr) {
            statusFields[ConOutWriteAttempted] = 1;
            SetLastError(ERROR_SUCCESS);
            conOutWriteOk = WriteFile(conOutHandle, conOutMarker,
                sizeof(conOutMarker) - 1, &conOutWritten, nullptr);
            conOutWriteError = conOutWriteOk ? ERROR_SUCCESS : GetLastError();
        }
        statusFields[ConOutWriteOk] = conOutWriteOk ? 1 : 0;
        statusFields[ConOutWritten] = conOutWritten;
        statusFields[ConOutExpected] = sizeof(conOutMarker) - 1;
        statusFields[ConOutWriteError] = conOutWriteError;
        statusFields[InputReadAttempted] = inputProbe ? 1 : 0;
        statusFields[InputReadExpected] = inputProbe ? sizeof(inputToken) - 1 : 0;
        if (conOutHandle != INVALID_HANDLE_VALUE && conOutHandle != nullptr)
            CloseHandle(conOutHandle);

        if (!writeControlStatusRecord(statusPath, statusFields)) {
            Sleep(static_cast<DWORD>(duration));
            return 2;
        }

        if (inputProbe) {
            char inputBuffer[128]{};
            DWORD inputBytes = 0;
            SetLastError(ERROR_SUCCESS);
            const BOOL inputReadOk = ReadFile(stdinHandle, inputBuffer,
                sizeof(inputBuffer), &inputBytes, nullptr);
            const DWORD inputReadError = inputReadOk ? ERROR_SUCCESS : GetLastError();
            statusFields[InputReadCompleted] = 1;
            statusFields[InputReadOk] = inputReadOk ? 1 : 0;
            statusFields[InputReadBytes] = inputBytes;
            statusFields[InputReadError] = inputReadError;
            statusFields[InputTokenMatch] = inputReadOk
                && QByteArray(inputBuffer, static_cast<int>(inputBytes)).contains(inputToken) ? 1 : 0;
            if (!writeControlStatusRecord(statusPath, statusFields)) {
                Sleep(static_cast<DWORD>(duration));
                return 3;
            }
        }
        Sleep(static_cast<DWORD>(duration));
        return 0;
    }

    const QString self = currentExecutablePath();
    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    const QString cmd = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    std::cout << "ConPTY launch diagnostic metadata: "
              << "HKLM AutoRun " << registryAutoRunPresence(HKEY_LOCAL_MACHINE, L"HKLM").toUtf8().constData()
              << "; HKCU AutoRun " << registryAutoRunPresence(HKEY_CURRENT_USER, L"HKCU").toUtf8().constData()
              << '\n';
    if (!pwsh.isEmpty())
        std::cout << "PowerShell profile existence only (paths and contents not logged): "
                  << pwshProfileSummary(pwsh).toUtf8().constData() << '\n';
    else
        std::cout << "PowerShell profile paths unavailable: pwsh.exe not found\n";

    QTemporaryDir temp;
    if (!temp.isValid()) {
        std::cerr << "FAIL: could not create diagnostic working directory\n";
        return 1;
    }
    const QString diagnosticCwd = temp.path();
    ScopedDiagnosticEnvironment diagnosticEnvironment;
    if (!diagnosticEnvironment.isValid()) {
        std::cerr << "FAIL: could not prepare fixed diagnostic-only environment values\n";
        return 1;
    }
    const EnvironmentSnapshot parentEnvironment = captureParentEnvironment();
    if (!parentEnvironment.valid) {
        std::cerr << "FAIL: could not snapshot parent environment: "
                  << parentEnvironment.error.toUtf8().constData() << '\n';
        return 1;
    }
    EnvironmentSnapshot productionEnvironment = makeProductionQProcessEnvironmentSnapshot();
    if (!productionEnvironment.valid) {
        std::cerr << "FAIL: could not build production-style environment block: "
                  << productionEnvironment.error.toUtf8().constData() << '\n';
        return 1;
    }
    const bool initialEnvironmentEqual = environmentSnapshotsEqual(parentEnvironment,
                                                                    productionEnvironment)
        && criticalEnvironmentValuesEqual(parentEnvironment, productionEnvironment);
    std::cout << "production-environment-preflight variable-count="
              << productionEnvironment.names.size()
              << " parent-map-equal="
              << (environmentSnapshotsEqual(parentEnvironment, productionEnvironment) ? 1 : 0)
              << " critical-values-equal="
              << (criticalEnvironmentValuesEqual(parentEnvironment, productionEnvironment) ? 1 : 0)
              << "\n";
    if (!initialEnvironmentEqual) {
        std::cerr << "FAIL: production-style environment differs from the parent snapshot\n";
        return 1;
    }
    QStringList omittedOptionalNames;
    const EnvironmentSnapshot minimalEnvironment = minimalCmdEnvironmentSnapshot(
        productionEnvironment, omittedOptionalNames);
    bool fullHasSingleDriveEntry = false;
    bool minimalHasNoDriveEntry = false;
    bool driveEntryOtherMappingsEqual = false;
    bool driveEntryValueMatches = false;
    const EnvironmentSnapshot minimalWithDriveD = minimalCmdEnvironmentWithDriveD(
        productionEnvironment, minimalEnvironment, fullHasSingleDriveEntry,
        minimalHasNoDriveEntry, driveEntryOtherMappingsEqual, driveEntryValueMatches);
    const bool driveDPairReady = minimalEnvironment.valid && minimalWithDriveD.valid
        && fullHasSingleDriveEntry && minimalHasNoDriveEntry
        && driveEntryOtherMappingsEqual && driveEntryValueMatches;
    std::cout << "cmd-drive-d-pair-preflight full-count="
              << environmentEntryCount(productionEnvironment, QStringLiteral("=D:"))
              << " minimal-count="
              << environmentEntryCount(minimalEnvironment, QStringLiteral("=D:"))
              << " full-single=" << (fullHasSingleDriveEntry ? 1 : 0)
              << " minimal-absent=" << (minimalHasNoDriveEntry ? 1 : 0)
              << " other-mappings-equal=" << (driveEntryOtherMappingsEqual ? 1 : 0)
              << " copied-value-matches=" << (driveEntryValueMatches ? 1 : 0)
              << " pair=" << (driveDPairReady ? "enabled" : "skipped") << '\n';
    std::vector<Scenario> scenarios;
    scenarios.push_back({QStringLiteral("control-child/no-job"), self, {}, true, false, 800});
    scenarios.push_back({QStringLiteral("control-child/job"), self, {}, true, true, 800});
    scenarios.push_back({QStringLiteral("control-child/stdin-probe"), self, {}, true, true, 800, true});
    if (!pwsh.isEmpty()) {
        scenarios.push_back({QStringLiteral("pwsh/current/job/built-env"), pwsh,
                             {QStringLiteral("-NoLogo"), QStringLiteral("-NoExit")}, false, true, 1400});
        scenarios.push_back({QStringLiteral("pwsh/no-profile/job/built-env"), pwsh,
                             {QStringLiteral("-NoProfile"), QStringLiteral("-NoLogo"), QStringLiteral("-NoExit")}, false, true, 1400});
    } else {
        std::cout << "SKIP: pwsh.exe not installed; PowerShell scenarios unavailable\n";
    }
    if (!cmd.isEmpty()) {
        Scenario cmdMinimalK{QStringLiteral("cmd/conpty/product-quoted-keep-open/minimal-env/job"),
            cmd, {QStringLiteral("/K")}, false, true, 1400, false, true};
        cmdMinimalK.minimalCmdEnvironment = true;
        cmdMinimalK.captureFileIoEtw = true;
        scenarios.push_back(cmdMinimalK);
        Scenario cmdMinimalKStartupMarker = cmdMinimalK;
        cmdMinimalKStartupMarker.label = QStringLiteral(
            "cmd/conpty/product-quoted-keep-open/minimal-env/initial-command-marker/job");
        cmdMinimalKStartupMarker.arguments = QStringList{
            QStringLiteral("/K"),
            QStringLiteral("@echo WT_CMD_INITIAL_COMMAND_MARKER")};
        cmdMinimalKStartupMarker.cmdStartupCommandMarker = true;
        scenarios.push_back(cmdMinimalKStartupMarker);

        Scenario cmdMinimalKRawTail = cmdMinimalKStartupMarker;
        cmdMinimalKRawTail.label = QStringLiteral(
            "cmd/conpty/raw-command-tail-keep-open/minimal-env/initial-command-marker/job");
        cmdMinimalKRawTail.cmdRawCommandTail = true;
        scenarios.push_back(cmdMinimalKRawTail);

        Scenario cmdCommandMarker{QStringLiteral(
            "cmd/conpty/command-vector-cmd-c-echo-marker/minimal-env/job"),
            cmd, {QStringLiteral("/C"),
                  QStringLiteral("echo %WT_CONPTY_DIAGNOSTIC_CANARY%")}, false, true, 1400};
        cmdCommandMarker.cmdStartupResultMarker = true;
        cmdCommandMarker.minimalCmdEnvironment = true;
        scenarios.push_back(cmdCommandMarker);

        if (driveDPairReady) {
            Scenario cmdCommandMarkerDriveD = cmdCommandMarker;
            cmdCommandMarkerDriveD.label = QStringLiteral(
                "cmd/conpty/command-vector-cmd-c-echo-marker/minimal-plus-drive-d-env/job");
            cmdCommandMarkerDriveD.minimalCmdEnvironmentWithDriveD = true;
            scenarios.push_back(cmdCommandMarkerDriveD);
        }
    } else {
        std::cout << "FAIL: cmd.exe not found\n";
        return 1;
    }

    std::cout << "diagnostic-scenario-count=" << scenarios.size()
              << " cmd-stdio-pipe-repeat=skipped (covered by run #25)\n";

    bool allHarnessRunsPassed = true;
    bool allBehavioralGatesPassed = true;
    for (const Scenario &scenario : scenarios) {
        const ScenarioResult result = runScenario(scenario, diagnosticCwd, parentEnvironment,
                                                  productionEnvironment);
        if (!result.harnessPassed)
            allHarnessRunsPassed = false;
        if (!result.behavioralGatePassed)
            allBehavioralGatesPassed = false;
    }
    if (!diagnosticEnvironment.restore()) {
        std::cerr << "FAIL: could not restore diagnostic-only environment overrides\n";
        allHarnessRunsPassed = false;
    }
    if (!allHarnessRunsPassed) {
        std::cerr << "FAIL: one or more diagnostic harness operations failed (setup/create/drain/close)\n";
    }
    if (!allBehavioralGatesPassed) {
        std::cerr << "FAIL: one or more behavioral gates failed (control probe, prompt/canary, or marker)\n";
    }
    if (!allHarnessRunsPassed || !allBehavioralGatesPassed)
        return 1;
    std::cout << "Diagnostic matrix complete. Shell early-exit outcomes are observational, not pass/fail fixes.\n";
    return 0;
}
