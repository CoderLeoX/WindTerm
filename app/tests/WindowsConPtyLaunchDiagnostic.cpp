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

bool isDriveDCurrentDirectoryVariableName(const QString &name)
{
    return name.compare(QStringLiteral("=D:"), Qt::CaseInsensitive) == 0;
}

EnvironmentSnapshot withoutDriveDCurrentDirectoryEntry(const EnvironmentSnapshot &source,
                                                        QStringList &removedNames)
{
    EnvironmentSnapshot snapshot = source;
    if (!source.valid) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Production environment snapshot is invalid");
        return snapshot;
    }

    snapshot.names.clear();
    for (const QString &name : source.names) {
        if (isDriveDCurrentDirectoryVariableName(name)) {
            removedNames.append(name);
            snapshot.variables.remove(name.toUpper());
        } else {
            snapshot.names.append(name);
        }
    }
    removedNames = sortedEnvironmentVariableNames(removedNames);
    snapshot.names = sortedEnvironmentVariableNames(snapshot.names);
    if (!rebuildEnvironmentBlock(snapshot))
        return snapshot;
    return snapshot;
}

bool isDriveCCurrentDirectoryVariableName(const QString &name)
{
    return name.compare(QStringLiteral("=C:"), Qt::CaseInsensitive) == 0;
}

bool sameWindowsPath(const QString &left, const QString &right);

bool isAbsoluteCPath(const QString &path)
{
    return path.size() >= 3 && path.at(0).toUpper() == QLatin1Char('C')
        && path.at(1) == QLatin1Char(':')
        && (path.at(2) == QLatin1Char('\\') || path.at(2) == QLatin1Char('/'));
}

EnvironmentSnapshot withDriveCCurrentDirectory(const EnvironmentSnapshot &source,
                                                const QString &workingDirectory,
                                                bool &presentBefore,
                                                bool &matchesWorkingDirectoryBefore,
                                                bool &matchesWorkingDirectoryAfter)
{
    EnvironmentSnapshot snapshot = source;
    presentBefore = false;
    matchesWorkingDirectoryBefore = false;
    matchesWorkingDirectoryAfter = false;
    if (!source.valid || !isAbsoluteCPath(workingDirectory)) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Diagnostic cwd is not an absolute C: path");
        return snapshot;
    }

    QStringList driveCNames;
    for (const QString &name : source.names) {
        if (isDriveCCurrentDirectoryVariableName(name))
            driveCNames.append(name);
    }
    if (driveCNames.size() > 1) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Production environment has duplicate =C: entries");
        return snapshot;
    }

    const QString key = QStringLiteral("=C:");
    const QString normalizedName = key.toUpper();
    presentBefore = driveCNames.size() == 1;
    if (presentBefore) {
        const auto value = source.variables.constFind(normalizedName);
        if (value == source.variables.cend()) {
            snapshot.valid = false;
            snapshot.error = QStringLiteral("Production environment =C: entry has no parsed value");
            return snapshot;
        }
        matchesWorkingDirectoryBefore = sameWindowsPath(value.value(), workingDirectory);
    }

    if (!presentBefore) {
        snapshot.names.append(key);
    } else {
        for (QString &name : snapshot.names) {
            if (isDriveCCurrentDirectoryVariableName(name)) {
                name = key;
                break;
            }
        }
    }
    snapshot.variables.insert(normalizedName, workingDirectory);
    snapshot.names = sortedEnvironmentVariableNames(snapshot.names);
    if (!rebuildEnvironmentBlock(snapshot))
        return snapshot;
    matchesWorkingDirectoryAfter = sameWindowsPath(
        snapshot.variables.value(normalizedName), workingDirectory);
    return snapshot;
}

EnvironmentSnapshot environmentSnapshotWithOverride(const EnvironmentSnapshot &source,
                                                     const QString &name,
                                                     const QString &value)
{
    EnvironmentSnapshot snapshot = source;
    if (!snapshot.valid || name.isEmpty() || name.contains(QLatin1Char('='))) {
        snapshot.valid = false;
        snapshot.error = QStringLiteral("Invalid environment override request");
        return snapshot;
    }

    const QString normalizedName = name.toUpper();
    QString storedName;
    for (const QString &existingName : snapshot.names) {
        if (existingName.compare(name, Qt::CaseInsensitive) == 0) {
            storedName = existingName;
            break;
        }
    }
    if (storedName.isEmpty()) {
        storedName = name;
        snapshot.names.append(storedName);
    }
    snapshot.variables.insert(normalizedName, value);
    snapshot.names = sortedEnvironmentVariableNames(snapshot.names);
    rebuildEnvironmentBlock(snapshot);
    return snapshot;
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

bool environmentSnapshotsEqualExceptNames(const EnvironmentSnapshot &left,
                                          const EnvironmentSnapshot &right,
                                          const QStringList &excludedNames)
{
    if (!left.valid || !right.valid)
        return false;
    QMap<QString, QString> leftValues = left.variables;
    QMap<QString, QString> rightValues = right.variables;
    for (const QString &name : excludedNames) {
        const QString normalizedName = name.toUpper();
        leftValues.remove(normalizedName);
        rightValues.remove(normalizedName);
    }
    return leftValues == rightValues;
}

QString normalizedWindowsPath(QString path)
{
    path = path.trimmed();
    if (path.size() >= 2 && path.front() == QLatin1Char('"')
        && path.back() == QLatin1Char('"'))
        path = path.mid(1, path.size() - 2);
    QFileInfo info(path);
    QString normalized = info.canonicalFilePath();
    if (normalized.isEmpty())
        normalized = info.absoluteFilePath();
    return QDir::cleanPath(normalized);
}

bool sameWindowsPath(const QString &left, const QString &right)
{
    const QString normalizedLeft = normalizedWindowsPath(left);
    const QString normalizedRight = normalizedWindowsPath(right);
    return !normalizedLeft.isEmpty() && !normalizedRight.isEmpty()
        && normalizedLeft.compare(normalizedRight, Qt::CaseInsensitive) == 0;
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
    QString environmentOverrideName;
    QString environmentOverrideValue;
    bool cmdStartupResultMarker = false;
    bool minimalCmdEnvironment = false;
    QString environmentEntryToRemove;
    bool matchDriveCCurrentDirectory = false;
    bool redactLaunchPaths = false;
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

bool runScenario(const Scenario &scenario, const QString &workingDirectory,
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
    bool failed = false;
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
        const QString decodedOutput = QString::fromLocal8Bit(raw);
        const bool markerFound = raw.contains(expectedMarker);
        const bool conOutMarkerFound = raw.contains(expectedConOutMarker);
        const bool cmdCanaryFound = decodedOutput.contains(
            QString::fromLatin1(expectedCmdCanary.constData(), expectedCmdCanary.size()));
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
                  << " decoded-cmd-result-marker="
                  << ((scenario.cmdInputCanary || scenario.cmdStartupResultMarker)
                          ? (cmdCanaryFound ? "matched" : "not-matched") : "not-applicable")
                  << " process-exited=" << (processExited ? "yes" : "no")
                  << " process-exit-code=" << completedExitCode
                  << " status-file-read=" << (sideChannelFileRead ? "yes" : "no")
                  << "\n"
                  << "=== end diagnostic ===\n" << std::flush;
        if (scenario.controlChild)
            return markerFound && sideChannelFileRead && writeStatus.present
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
        if (scenario.cmdStartupResultMarker)
            return parentStartupConfigCheckPassed && cmdCanaryFound
                && processExited && completedExitCode == 0;
        if (scenario.cmdInputCanary)
            return parentStartupConfigCheckPassed && cmdCanaryWritePassed
                && cmdCanaryFound && cmdCanaryAliveThroughObservation
                && !cmdCanaryInputContainsResult;
        return true;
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
            printResult();
            return false;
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
        printResult();
        return false;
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
        printResult();
        return false;
    }
    if (scenario.stdioPipe) {
        const bool parentEndsNonInheritable = SetHandleInformation(inputWrite, HANDLE_FLAG_INHERIT, 0)
            && SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0)
            && SetHandleInformation(errorRead, HANDLE_FLAG_INHERIT, 0);
        if (!parentEndsNonInheritable) {
            const DWORD error = GetLastError();
            recordFailure(QStringLiteral("stdio-parent-handle-inheritance"), error);
            cleanupBeforePumps();
            printResult();
            return false;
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
            printResult();
            return false;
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
        printResult();
        return false;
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
        printResult();
        return false;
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
    const std::wstring commandLine = makeCommandLine(scenario.executable, arguments);
    const std::wstring executablePath = scenario.executable.toStdWString();
    const std::wstring workingDirectoryPath = effectiveWorkingDirectory.toStdWString();
    const QString loggedExecutable = scenario.redactLaunchPaths
        ? QStringLiteral("<redacted>")
        : QDir::toNativeSeparators(scenario.executable);
    const QString loggedCommandLine = scenario.redactLaunchPaths
        ? QStringLiteral("<redacted executable> %1").arg(arguments.join(QLatin1Char(' ')))
        : wideString(commandLine);
    const QString loggedWorkingDirectory = scenario.redactLaunchPaths
        ? QStringLiteral("<redacted>")
        : QDir::toNativeSeparators(effectiveWorkingDirectory);
    events->add(QStringLiteral("executable=%1").arg(loggedExecutable));
    events->add(QStringLiteral("arguments=%1")
        .arg(arguments.join(QLatin1Char(' '))));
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
        printResult();
        return false;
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
        printResult();
        return false;
    }
    EnvironmentSnapshot launchEnvironment = productionEnvironment;
    bool launchEnvironmentOverridePassed = true;
    if (scenario.minimalCmdEnvironment) {
        QStringList omittedOptionalNames;
        launchEnvironment = minimalCmdEnvironmentSnapshot(productionEnvironment,
                                                          omittedOptionalNames);
        events->add(QStringLiteral("scenario-environment mode=minimal-from-production-qprocess-block "
                                   "variable-count=%1 required-names=%2 included-names=%3 "
                                   "omitted-optional-names=%4 values-copied-from-production=1 "
                                   "values-logged=0 block=sorted-UTF16-double-NUL selection-error=%5")
            .arg(launchEnvironment.names.size())
            .arg(minimalCmdRequiredEnvironmentNames().join(QLatin1Char(',')))
            .arg(launchEnvironment.names.join(QLatin1Char(',')))
            .arg(omittedOptionalNames.join(QLatin1Char(',')))
            .arg(launchEnvironment.error));
        if (!launchEnvironment.valid) {
            recordFailure(QStringLiteral("scenario-minimal-environment-validation"), ERROR_INVALID_DATA);
            cleanupBeforePumps();
            printResult();
            return false;
        }
    } else if (!scenario.environmentEntryToRemove.isEmpty()) {
        QStringList removedNames;
        const bool targetIsDriveD = isDriveDCurrentDirectoryVariableName(
            scenario.environmentEntryToRemove);
        launchEnvironment = targetIsDriveD
            ? withoutDriveDCurrentDirectoryEntry(productionEnvironment, removedNames)
            : EnvironmentSnapshot{};
        bool removedNamesAbsent = removedNames.size() == 1;
        for (const QString &name : removedNames) {
            if (!isDriveDCurrentDirectoryVariableName(name)
                || launchEnvironment.variables.contains(name.toUpper()))
                removedNamesAbsent = false;
        }
        const bool otherValuesEqual = environmentSnapshotsEqualExceptNames(
            productionEnvironment, launchEnvironment, removedNames);
        launchEnvironmentOverridePassed = launchEnvironment.valid && removedNamesAbsent
            && targetIsDriveD && otherValuesEqual;
        events->add(QStringLiteral("scenario-environment mode=production-block-with-exact-drive-entry-removed "
                                   "target-name=%1 variable-count=%2 removed-count=%3 removed-names=%4 "
                                   "other-values-equal=%5 values-logged=0 block=sorted-UTF16-double-NUL")
            .arg(scenario.environmentEntryToRemove)
            .arg(launchEnvironment.names.size())
            .arg(removedNames.size())
            .arg(removedNames.isEmpty() ? QStringLiteral("(none)")
                                        : removedNames.join(QLatin1Char(',')))
            .arg(otherValuesEqual ? 1 : 0));
        if (!launchEnvironmentOverridePassed) {
            recordFailure(QStringLiteral("scenario-drive-D-environment-validation"),
                          ERROR_INVALID_DATA);
            cleanupBeforePumps();
            printResult();
            return false;
        }
    } else if (scenario.matchDriveCCurrentDirectory) {
        bool presentBefore = false;
        bool matchesCwdBefore = false;
        bool matchesCwdAfter = false;
        launchEnvironment = withDriveCCurrentDirectory(productionEnvironment,
            effectiveWorkingDirectory, presentBefore, matchesCwdBefore, matchesCwdAfter);
        const bool cwdExists = QFileInfo(effectiveWorkingDirectory).isDir();
        const bool otherValuesEqual = environmentSnapshotsEqualExcept(
            productionEnvironment, launchEnvironment, QStringLiteral("=C:"));
        launchEnvironmentOverridePassed = launchEnvironment.valid && cwdExists
            && (!presentBefore || !matchesCwdBefore)
            && matchesCwdAfter && otherValuesEqual;
        events->add(QStringLiteral("scenario-environment mode=production-block-drive-C-entry-matches-cwd "
                                   "drive-entry=C: present-before=%1 matches-cwd-before=%2 "
                                   "cwd-exists=%3 variable-count=%4 matches-cwd-after=%5 "
                                   "other-values-equal=%6 values-logged=0 "
                                   "block=sorted-UTF16-double-NUL")
            .arg(presentBefore ? 1 : 0)
            .arg(matchesCwdBefore ? 1 : 0)
            .arg(cwdExists ? 1 : 0)
            .arg(launchEnvironment.names.size())
            .arg(matchesCwdAfter ? 1 : 0)
            .arg(otherValuesEqual ? 1 : 0));
        if (!launchEnvironmentOverridePassed) {
            recordFailure(QStringLiteral("scenario-drive-C-environment-validation"), ERROR_INVALID_DATA);
            cleanupBeforePumps();
            printResult();
            return false;
        }
    } else if (!scenario.environmentOverrideName.isEmpty()) {
        launchEnvironment = environmentSnapshotWithOverride(productionEnvironment,
            scenario.environmentOverrideName, scenario.environmentOverrideValue);
        const QString targetName = scenario.environmentOverrideName.toUpper();
        const QString actualOverrideValue = launchEnvironment.variables.value(targetName);
        const bool otherVariablesEqual = environmentSnapshotsEqualExcept(
            productionEnvironment, launchEnvironment, scenario.environmentOverrideName);
        const bool overrideValueMatches = actualOverrideValue == scenario.environmentOverrideValue;
        launchEnvironmentOverridePassed = launchEnvironment.valid && otherVariablesEqual
            && overrideValueMatches;
        events->add(QStringLiteral("scenario-environment override-name=%1 variable-count=%2 "
                                   "other-values-equal=%3 override-value-matches=%4")
            .arg(scenario.environmentOverrideName)
            .arg(launchEnvironment.names.size())
            .arg(otherVariablesEqual ? 1 : 0)
            .arg(overrideValueMatches ? 1 : 0));
        if (!launchEnvironmentOverridePassed) {
            recordFailure(QStringLiteral("scenario-environment-override-validation"), ERROR_INVALID_DATA);
            cleanupBeforePumps();
            printResult();
            return false;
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
        printResult();
        return false;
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
        printResult();
        return false;
    }
    process = processInfo.hProcess;
    primaryThread = processInfo.hThread;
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
                failed = true;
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
                failed = true;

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
        Scenario cmdBaseline{QStringLiteral("cmd/conpty/product-quoted-keep-open/job"),
            cmd, {QStringLiteral("/K")}, false, true, 1400, false, true};
        scenarios.push_back(cmdBaseline);

        const bool cwdIsCDrive = isAbsoluteCPath(diagnosticCwd);
        const bool cwdExists = QFileInfo(diagnosticCwd).isDir();
        int driveCEntryCount = 0;
        QString driveCValue;
        for (const QString &name : productionEnvironment.names) {
            if (isDriveCCurrentDirectoryVariableName(name)) {
                ++driveCEntryCount;
                driveCValue = productionEnvironment.variables.value(name.toUpper());
            }
        }
        const bool driveCMatchesCwd = driveCEntryCount == 1
            && sameWindowsPath(driveCValue, diagnosticCwd);
        const bool driveCComparisonUseful = cwdIsCDrive && cwdExists
            && driveCEntryCount <= 1 && !driveCMatchesCwd;
        std::cout << "cmd-drive-C-current-directory-preflight entry-count="
                  << driveCEntryCount
                  << " present=" << (driveCEntryCount == 1 ? 1 : 0)
                  << " matches-cwd=" << (driveCMatchesCwd ? 1 : 0)
                  << " cwd-is-C-drive=" << (cwdIsCDrive ? 1 : 0)
                  << " cwd-exists=" << (cwdExists ? 1 : 0)
                  << " comparison=" << (driveCComparisonUseful ? "added" : "none")
                  << " values-logged=0\n";
        if (driveCComparisonUseful) {
            Scenario cmdDriveCCurrentDirectory = cmdBaseline;
            cmdDriveCCurrentDirectory.label = QStringLiteral(
                "cmd/conpty/product-quoted-keep-open/drive-C-current-directory-matches-cwd/job");
            cmdDriveCCurrentDirectory.matchDriveCCurrentDirectory = true;
            cmdDriveCCurrentDirectory.redactLaunchPaths = true;
            scenarios.push_back(cmdDriveCCurrentDirectory);
        } else {
            std::cout << "SKIP: no useful exact =C: versus cwd comparison; this run provides no causal evidence\n";
        }

        const QString comspec = productionEnvironment.variables.value(QStringLiteral("COMSPEC"));
        const bool comspecMatchesExecutable = !comspec.isEmpty() && sameWindowsPath(comspec, cmd);
        std::cout << "cmd-comspec-preflight present=" << (!comspec.isEmpty() ? 1 : 0)
                  << " matches-resolved-executable=" << (comspecMatchesExecutable ? 1 : 0)
                  << '\n';
        if (!comspecMatchesExecutable) {
            Scenario cmdComspecOverride = cmdBaseline;
            cmdComspecOverride.label = QStringLiteral("cmd/conpty/comspec-overridden-to-resolved-executable/job");
            cmdComspecOverride.environmentOverrideName = QStringLiteral("COMSPEC");
            cmdComspecOverride.environmentOverrideValue = cmd;
            scenarios.push_back(cmdComspecOverride);
        } else {
            std::cout << "SKIP: COMSPEC already matches the resolved cmd.exe path; override case not added\n";
        }

        Scenario cmdCommandMarker{QStringLiteral("cmd/conpty/command-vector-cmd-c-echo-marker/job"),
            cmd, {QStringLiteral("/C"),
                  QStringLiteral("echo %WT_CONPTY_DIAGNOSTIC_CANARY%")}, false, true, 1400};
        cmdCommandMarker.cmdStartupResultMarker = true;
        scenarios.push_back(cmdCommandMarker);

        Scenario cmdCommandMarkerMinimalEnvironment = cmdCommandMarker;
        cmdCommandMarkerMinimalEnvironment.label = QStringLiteral(
            "cmd/conpty/command-vector-cmd-c-echo-marker/minimal-env/job");
        cmdCommandMarkerMinimalEnvironment.minimalCmdEnvironment = true;
        scenarios.push_back(cmdCommandMarkerMinimalEnvironment);

        QStringList driveDNames;
        for (const QString &name : productionEnvironment.names) {
            if (isDriveDCurrentDirectoryVariableName(name))
                driveDNames.append(name);
        }
        const bool oneDriveDEntryPresent = driveDNames.size() == 1;
        std::cout << "cmd-drive-D-current-directory-preflight exact-count="
                  << driveDNames.size()
                  << " present-exactly-once=" << (oneDriveDEntryPresent ? 1 : 0)
                  << " causal-probe=" << (oneDriveDEntryPresent ? "added" : "none")
                  << " values-logged=0\n";
        if (oneDriveDEntryPresent) {
            Scenario cmdWithoutDriveD = cmdBaseline;
            cmdWithoutDriveD.label = QStringLiteral(
                "cmd/conpty/product-quoted-keep-open/no-drive-D-current-directory-env/job");
            cmdWithoutDriveD.environmentEntryToRemove = QStringLiteral("=D:");
            scenarios.push_back(cmdWithoutDriveD);
        } else {
            std::cout << "SKIP: expected exactly one =D: entry; this run provides no causal evidence\n";
        }
    } else {
        std::cout << "FAIL: cmd.exe not found\n";
        return 1;
    }

    std::cout << "diagnostic-scenario-count=" << scenarios.size()
              << " cmd-stdio-pipe-repeat=skipped (covered by run #25)\n";

    bool allControlsPassed = true;
    bool allHarnessRunsPassed = true;
    for (const Scenario &scenario : scenarios) {
        const bool passed = runScenario(scenario, diagnosticCwd, parentEnvironment,
                                        productionEnvironment);
        if (!passed)
            allHarnessRunsPassed = false;
        if (scenario.controlChild && !passed)
            allControlsPassed = false;
    }
    if (!diagnosticEnvironment.restore()) {
        std::cerr << "FAIL: could not restore diagnostic-only environment overrides\n";
        allHarnessRunsPassed = false;
    }
    if (!allHarnessRunsPassed) {
        std::cerr << "FAIL: one or more Windows launch diagnostic scenarios failed to create, drain, or close cleanly\n";
        return 1;
    }
    if (!allControlsPassed) {
        std::cerr << "FAIL: deterministic waiting-child control did not survive in every job mode\n";
        return 1;
    }
    std::cout << "Diagnostic matrix complete. Shell early-exit outcomes are observational, not pass/fail fixes.\n";
    return 0;
}
