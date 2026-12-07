#include "WorkspaceStateStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QUuid>

WorkspaceStateStore::WorkspaceStateStore(CommitFunction commit)
    : m_commit(std::move(commit))
{
}

bool WorkspaceStateStore::open(const QString &protectedConfigDirectory, QString *error)
{
    if (m_open) {
        if (error) *error = QStringLiteral("Workspace state store is already open.");
        return false;
    }
    const QFileInfo directoryInfo(protectedConfigDirectory);
    if (!directoryInfo.exists() || !directoryInfo.isDir() || directoryInfo.isSymLink()) {
        if (error) *error = QStringLiteral("The protected application config directory is unavailable.");
        return false;
    }
    const QString directory = QDir::cleanPath(protectedConfigDirectory);
    m_path = QDir(directory).filePath(QStringLiteral("workspace-state.json"));
    m_lock = std::make_unique<QLockFile>(QDir(directory).filePath(QStringLiteral("workspace-state.lock")));
    m_lock->setStaleLockTime(30000);
    m_writable = m_lock->tryLock(0);

    const QFileInfo stateInfo(m_path);
    if (!stateInfo.exists()) {
        if (!m_writable) {
            if (error) *error = QStringLiteral("Another application instance owns workspace state; no state file is available to restore.");
            m_lock.reset();
            return false;
        }
        m_state = {};
        m_open = true;
        if (error) error->clear();
        return true;
    }
    if (!stateInfo.isFile() || stateInfo.isSymLink() || stateInfo.size() < 0
        || stateInfo.size() > MaximumFileBytes) {
        if (error) *error = QStringLiteral("Workspace state is not a regular file or exceeds 4 KiB; it was left unchanged.");
        m_lock.reset();
        m_writable = false;
        return false;
    }
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not read workspace state: %1").arg(file.errorString());
        m_lock.reset();
        m_writable = false;
        return false;
    }
    const QByteArray bytes = file.read(MaximumFileBytes + 1);
    const auto readError = file.error();
    const QString readErrorText = file.errorString();
    file.close();
    if (readError != QFileDevice::NoError || bytes.size() > MaximumFileBytes) {
        if (error) *error = readError != QFileDevice::NoError
            ? QStringLiteral("Could not read workspace state: %1").arg(readErrorText)
            : QStringLiteral("Workspace state exceeds 4 KiB; it was left unchanged.");
        m_lock.reset();
        m_writable = false;
        return false;
    }
    if (!decode(bytes, &m_state, error)) {
        m_lock.reset();
        m_writable = false;
        return false;
    }
    m_open = true;
    if (error) error->clear();
    return true;
}

bool WorkspaceStateStore::save(const WorkspaceState &state, QString *error)
{
    if (!m_open || !m_writable || !m_lock) {
        if (error) *error = QStringLiteral("Workspace state is read-only or unavailable.");
        return false;
    }
    const QFileInfo stateInfo(m_path);
    if (stateInfo.exists() && (!stateInfo.isFile() || stateInfo.isSymLink())) {
        if (error) *error = QStringLiteral("Workspace state path is not a regular file; existing data was left unchanged.");
        return false;
    }
    const QByteArray bytes = encode(state, error);
    if (bytes.isEmpty() || bytes.size() > MaximumFileBytes) {
        if (error && error->isEmpty()) *error = QStringLiteral("Encoded workspace state exceeds 4 KiB.");
        return false;
    }
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("Could not open workspace state for atomic replacement: %1").arg(file.errorString());
        return false;
    }
#ifndef Q_OS_WIN
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        if (error) *error = QStringLiteral("Could not restrict workspace state to the current user.");
        return false;
    }
#endif
    if (file.write(bytes) != bytes.size()) {
        if (error) *error = QStringLiteral("Could not write workspace state atomically: %1").arg(file.errorString());
        return false;
    }
    const bool committed = m_commit ? m_commit(file, error) : file.commit();
    if (!committed) {
        if (error && error->isEmpty())
            *error = QStringLiteral("Atomic workspace state replacement failed: %1").arg(file.errorString());
        return false;
    }
    m_state = state;
    if (error) error->clear();
    return true;
}

bool WorkspaceStateStore::validate(const WorkspaceState &state, QString *error)
{
    if (state.openProfileIds.size() > MaximumTabs) {
        if (error) *error = QStringLiteral("Workspace state may contain at most 8 tabs.");
        return false;
    }
    for (const QString &id : state.openProfileIds) {
        const QUuid parsed(id);
        if (parsed.isNull() || parsed.toString(QUuid::WithoutBraces).compare(id, Qt::CaseInsensitive) != 0) {
            if (error) *error = QStringLiteral("Workspace state contains an invalid profile ID.");
            return false;
        }
    }
    if ((state.openProfileIds.isEmpty() && state.selectedIndex != -1)
        || (!state.openProfileIds.isEmpty()
            && (state.selectedIndex < 0 || state.selectedIndex >= state.openProfileIds.size()))) {
        if (error) *error = QStringLiteral("Selected tab index must refer to an open tab.");
        return false;
    }
    if (error) error->clear();
    return true;
}

QByteArray WorkspaceStateStore::encode(const WorkspaceState &state, QString *error)
{
    if (!validate(state, error)) return {};
    QJsonArray ids;
    for (const QString &id : state.openProfileIds) ids.append(id);
    const QByteArray bytes = QJsonDocument(QJsonObject{
        {QStringLiteral("schemaVersion"), SchemaVersion},
        {QStringLiteral("openProfileIds"), ids},
        {QStringLiteral("selectedIndex"), state.selectedIndex}})
        .toJson(QJsonDocument::Compact);
    if (bytes.size() > MaximumFileBytes) {
        if (error) *error = QStringLiteral("Workspace state exceeds 4 KiB.");
        return {};
    }
    if (error) error->clear();
    return bytes;
}

bool WorkspaceStateStore::decode(const QByteArray &bytes, WorkspaceState *state, QString *error)
{
    if (!state || bytes.isEmpty() || bytes.size() > MaximumFileBytes) {
        if (error) *error = QStringLiteral("Workspace state is empty, oversized, or has no output buffer.");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Workspace state JSON is truncated or malformed; the file was left unchanged.");
        return false;
    }
    const QJsonObject root = document.object();
    if (root.size() != 3 || !root.contains(QStringLiteral("schemaVersion"))
        || !root.contains(QStringLiteral("openProfileIds"))
        || !root.contains(QStringLiteral("selectedIndex"))
        || !root.value(QStringLiteral("schemaVersion")).isDouble()
        || root.value(QStringLiteral("schemaVersion")).toInt(-1) != SchemaVersion
        || !root.value(QStringLiteral("openProfileIds")).isArray()
        || !root.value(QStringLiteral("selectedIndex")).isDouble()) {
        if (error) *error = QStringLiteral("Workspace state schema is unknown or invalid; the file was left unchanged.");
        return false;
    }
    WorkspaceState decoded;
    const QJsonArray ids = root.value(QStringLiteral("openProfileIds")).toArray();
    if (ids.size() > MaximumTabs) {
        if (error) *error = QStringLiteral("Workspace state exceeds the 8-tab limit; the file was left unchanged.");
        return false;
    }
    for (const QJsonValue &value : ids) {
        if (!value.isString()) {
            if (error) *error = QStringLiteral("Workspace state contains a non-string profile ID; the file was left unchanged.");
            return false;
        }
        decoded.openProfileIds.append(value.toString());
    }
    decoded.selectedIndex = root.value(QStringLiteral("selectedIndex")).toInt(-2);
    if (!validate(decoded, error)) {
        if (error) *error += QStringLiteral(" The file was left unchanged.");
        return false;
    }
    *state = decoded;
    if (error) error->clear();
    return true;
}
