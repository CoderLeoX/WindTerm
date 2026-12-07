#include "WorkspaceStatePolicy.h"

#include <QHash>

WorkspaceState WorkspaceStatePolicy::capture(const QStringList &orderedOpenProfileIds,
                                             int selectedIndex,
                                             QString *error)
{
    WorkspaceState state;
    for (const QString &id : orderedOpenProfileIds) {
        if (id.isEmpty()) {
            if (error) *error = QStringLiteral("An open tab has no stable profile ID.");
            return {};
        }
        state.openProfileIds.append(id);
    }
    if (state.openProfileIds.size() > WorkspaceStateStore::MaximumTabs) {
        if (error) *error = QStringLiteral("The open workspace exceeds the 8-tab state limit.");
        return {};
    }
    state.selectedIndex = selectedIndex;
    if ((state.openProfileIds.isEmpty() && selectedIndex != -1)
        || (!state.openProfileIds.isEmpty()
            && (selectedIndex < 0 || selectedIndex >= state.openProfileIds.size()))) {
        if (error) *error = QStringLiteral("Selected tab index is outside the open workspace state.");
        return {};
    }
    if (error) error->clear();
    return state;
}

WorkspaceState WorkspaceStatePolicy::captureLiveTabs(
    const QVector<TabSnapshotRef> &tabs, const QString &selectedInstanceId, QString *error)
{
    QStringList profileIds;
    int selectedIndex = -1;
    for (const TabSnapshotRef &tab : tabs) {
        if (tab.closing || tab.retired)
            continue;
        if (tab.instanceId == selectedInstanceId)
            selectedIndex = profileIds.size();
        profileIds.append(tab.profileId);
    }
    if (selectedIndex < 0 && !profileIds.isEmpty())
        selectedIndex = 0;
    return capture(profileIds, selectedIndex, error);
}

WorkspaceStatePolicy::RestorePlan WorkspaceStatePolicy::resolve(
    const WorkspaceState &state, const QVector<SessionProfile> &catalogProfiles)
{
    RestorePlan plan;
    QHash<QString, SessionProfile> byId;
    for (const SessionProfile &profile : catalogProfiles)
        byId.insert(profile.id.toLower(), profile);

    for (int i = 0; i < state.openProfileIds.size(); ++i) {
        const QString &id = state.openProfileIds.at(i);
        const QString key = id.toLower();
        const auto profile = byId.constFind(key);
        if (profile == byId.cend()) {
            plan.missingProfileIds.append(id);
            continue;
        }
        plan.profilesInOrder.append(profile.value());
        if (i == state.selectedIndex)
            plan.selectedIndex = plan.profilesInOrder.size() - 1;
    }
    if (plan.selectedIndex < 0 && !plan.profilesInOrder.isEmpty())
        plan.selectedIndex = 0;
    return plan;
}

bool WorkspaceStatePolicy::shouldRestoreLastSessions(const QString &startupSessionsPreference)
{
    return startupSessionsPreference.trimmed().compare(QStringLiteral("LastSessions"),
                                                        Qt::CaseInsensitive) == 0;
}

bool WorkspaceStatePolicy::mayPersistSnapshot(RestoreDisposition disposition,
                                              bool explicitWorkspaceChange)
{
    if (disposition == RestoreDisposition::InProgress)
        return false;
    return disposition == RestoreDisposition::Completed || explicitWorkspaceChange;
}

bool WorkspaceStatePolicy::shouldArmOnSelectionChange(RestoreDisposition disposition)
{
    return disposition != RestoreDisposition::InProgress;
}

void WorkspaceStateWriteCoordinator::beginRestore()
{
    m_disposition = RestoreDisposition::InProgress;
    m_explicitTabChange = false;
}

void WorkspaceStateWriteCoordinator::completeRestore()
{
    m_disposition = RestoreDisposition::Completed;
}

void WorkspaceStateWriteCoordinator::interruptRestore()
{
    m_disposition = RestoreDisposition::Skipped;
    m_explicitTabChange = false;
}

bool WorkspaceStateWriteCoordinator::noteSelectionChange()
{
    if (!WorkspaceStatePolicy::shouldArmOnSelectionChange(m_disposition))
        return false;
    m_explicitTabChange = true;
    return true;
}

void WorkspaceStateWriteCoordinator::noteExplicitTabChange()
{
    if (m_disposition != RestoreDisposition::InProgress)
        m_explicitTabChange = true;
}

bool WorkspaceStateWriteCoordinator::mayPersist() const
{
    return WorkspaceStatePolicy::mayPersistSnapshot(m_disposition, m_explicitTabChange);
}

bool WorkspaceStateWriteCoordinator::saveIfAllowed(WorkspaceStateStore &store,
                                                   const WorkspaceState &snapshot,
                                                   QString *error) const
{
    if (!mayPersist()) {
        if (error) error->clear();
        return true;
    }
    return store.save(snapshot, error);
}
