#pragma once

#include "SessionProfile.h"
#include "WorkspaceStateStore.h"

#include <QStringList>
#include <QVector>

class WorkspaceStatePolicy final
{
public:
    struct TabSnapshotRef
    {
        QString instanceId;
        QString profileId;
        bool closing = false;
        bool retired = false;
    };

    enum class RestoreDisposition
    {
        Skipped,
        InProgress,
        Completed
    };

    struct RestorePlan
    {
        QVector<SessionProfile> profilesInOrder;
        QStringList missingProfileIds;
        int selectedIndex = -1;
    };

    static WorkspaceState capture(const QStringList &orderedOpenProfileIds,
                                  int selectedIndex, QString *error);
    static WorkspaceState captureLiveTabs(const QVector<TabSnapshotRef> &tabs,
                                          const QString &selectedInstanceId,
                                          QString *error);
    static RestorePlan resolve(const WorkspaceState &state,
                               const QVector<SessionProfile> &catalogProfiles);
    static bool shouldRestoreLastSessions(const QString &startupSessionsPreference);
    static bool shouldArmOnSelectionChange(RestoreDisposition disposition);
    static bool mayPersistSnapshot(RestoreDisposition disposition, bool explicitWorkspaceChange);
};

// Shared by MainWindow's periodic/debounced/close save paths and policy vectors.
// A blocked save is a successful no-op so the last complete snapshot is preserved.
class WorkspaceStateWriteCoordinator final
{
public:
    using RestoreDisposition = WorkspaceStatePolicy::RestoreDisposition;

    void beginRestore();
    void completeRestore();
    void interruptRestore();
    bool noteSelectionChange();
    void noteExplicitTabChange();
    bool mayPersist() const;
    bool saveIfAllowed(WorkspaceStateStore &store, const WorkspaceState &snapshot,
                       QString *error) const;
    RestoreDisposition disposition() const { return m_disposition; }
    bool hasExplicitTabChange() const { return m_explicitTabChange; }

private:
    RestoreDisposition m_disposition = RestoreDisposition::Skipped;
    bool m_explicitTabChange = false;
};
