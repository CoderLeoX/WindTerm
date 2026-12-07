#include "WorkspaceTabCloseController.h"

WorkspaceTabCloseController::WorkspaceTabCloseController(QObject *parent)
    : QObject(parent)
{
}

bool WorkspaceTabCloseController::closeToRight(
    const QString &anchorInstanceId,
    const QVector<WorkspaceTabCloseEntry> &tabs,
    bool closeWaveActive,
    CloseRequest request)
{
    if (closeWaveActive || m_busy || anchorInstanceId.isEmpty() || !request)
        return false;

    int anchorIndex = -1;
    for (int i = 0; i < tabs.size(); ++i) {
        if (tabs.at(i).instanceId == anchorInstanceId
            && !tabs.at(i).closing && !tabs.at(i).retired) {
            anchorIndex = i;
            break;
        }
    }
    if (anchorIndex < 0)
        return false;

    QVector<QString> targets;
    for (int i = anchorIndex + 1; i < tabs.size(); ++i) {
        const WorkspaceTabCloseEntry &tab = tabs.at(i);
        if (!tab.instanceId.isEmpty() && !tab.closing && !tab.retired)
            targets.append(tab.instanceId);
    }
    if (targets.isEmpty())
        return false;

    m_pendingIds = std::move(targets);
    m_request = std::move(request);
    m_busy = true;
    m_cancelPending = false;
    dispatchNext();
    return true;
}

void WorkspaceTabCloseController::tabRetired(const QString &instanceId)
{
    if (!m_busy || m_waitingId.isEmpty() || m_waitingId != instanceId)
        return;
    m_waitingId.clear();
    dispatchNext();
}

void WorkspaceTabCloseController::cancelPending()
{
    if (!m_busy)
        return;
    m_cancelPending = true;
    m_pendingIds.clear();
    if (m_waitingId.isEmpty()) {
        m_busy = false;
        m_request = {};
        emit batchFinished();
    }
}

void WorkspaceTabCloseController::dispatchNext()
{
    if (m_waitingId.isEmpty() && !m_cancelPending) {
        while (!m_pendingIds.isEmpty()) {
            const QString id = m_pendingIds.takeFirst();
            // Set the wait key before invoking the callback so a synchronous
            // retirement notification is also safe.
            m_waitingId = id;
            const CloseRequest request = m_request;
            if (request && request(id))
                return;
            m_waitingId.clear();
        }
    }
    if (!m_waitingId.isEmpty())
        return;
    m_busy = false;
    m_cancelPending = false;
    m_request = {};
    emit batchFinished();
}
