#pragma once

#include <QByteArray>
#include <QLockFile>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>

struct WorkspaceState
{
    QStringList openProfileIds;
    int selectedIndex = -1;
};

class WorkspaceStateStore final
{
public:
    static constexpr int SchemaVersion = 1;
    static constexpr int MaximumTabs = 8;
    static constexpr qsizetype MaximumFileBytes = 4096;
    static constexpr int DefaultAutoSaveIntervalMinutes = 5;
    static constexpr int MinimumAutoSaveIntervalMinutes = 1;
    static constexpr int MaximumAutoSaveIntervalMinutes = 60;
    using CommitFunction = std::function<bool(QSaveFile &, QString *)>;

    explicit WorkspaceStateStore(CommitFunction commit = {});
    ~WorkspaceStateStore() = default;
    WorkspaceStateStore(const WorkspaceStateStore &) = delete;
    WorkspaceStateStore &operator=(const WorkspaceStateStore &) = delete;

    bool open(const QString &protectedConfigDirectory, QString *error);
    bool save(const WorkspaceState &state, QString *error);
    bool isOpen() const { return m_open; }
    bool isWritable() const { return m_writable; }
    const WorkspaceState &state() const { return m_state; }

    static bool validate(const WorkspaceState &state, QString *error);
    static QByteArray encode(const WorkspaceState &state, QString *error);
    static bool decode(const QByteArray &bytes, WorkspaceState *state, QString *error);

private:
    QString m_path;
    std::unique_ptr<QLockFile> m_lock;
    CommitFunction m_commit;
    WorkspaceState m_state;
    bool m_open = false;
    bool m_writable = false;
};
