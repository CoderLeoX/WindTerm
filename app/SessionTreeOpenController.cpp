#include "SessionTreeOpenController.h"

#include "SessionTreeWidget.h"

#include <utility>

void SessionTreeOpenController::bind(SessionTreeWidget *tree, SessionTreeOpenActions actions)
{
    m_actions = std::move(actions);
    if (!tree)
        return;
    connect(tree, &SessionTreeWidget::openProfileRequested,
            this, &SessionTreeOpenController::openProfile);
}

bool SessionTreeOpenController::openProfile(const QString &profileId)
{
    if (profileId.isEmpty() || !m_actions.findProfile
        || (m_actions.canOpen && !m_actions.canOpen()))
        return false;

    const SessionProfile *profile = m_actions.findProfile(profileId);
    if (!profile)
        return false;
    if (m_actions.prepareSelection && !m_actions.prepareSelection(profileId))
        return false;

    // Selection can save edited fields, so resolve the stable ID again after
    // preparation instead of using a potentially stale pointer/snapshot.
    profile = m_actions.findProfile(profileId);
    if (!profile)
        return false;
    QString error;
    if (!validateSessionProfile(*profile, &error, true)) {
        if (m_actions.reportValidationError)
            m_actions.reportValidationError(error);
        return false;
    }
    if (!m_actions.createWorkspaceTab)
        return false;
    m_actions.createWorkspaceTab(*profile);
    return true;
}
