#pragma once

#include <QHash>
#include <QString>
#include <limits>

// UI-thread-only admission gate for SFTP work across SSH tabs. One browser may
// hold one token, and no more than two distinct tabs may hold tokens at once.
class SftpWorkspaceOperationGate final
{
public:
    static constexpr int MaxActiveOperations = 2;

    bool tryAcquire(const QString &tabId, quint64 *token)
    {
        if (!token || tabId.isEmpty() || m_active.contains(tabId)
            || m_active.size() >= MaxActiveOperations
            || m_nextToken == std::numeric_limits<quint64>::max())
            return false;
        *token = ++m_nextToken;
        m_active.insert(tabId, *token);
        return true;
    }

    bool release(const QString &tabId, quint64 token)
    {
        const auto it = m_active.find(tabId);
        if (it == m_active.end() || it.value() != token || token == 0)
            return false;
        m_active.erase(it);
        return true;
    }

    int activeCount() const { return m_active.size(); }
    bool owns(const QString &tabId) const { return m_active.contains(tabId); }

private:
    QHash<QString, quint64> m_active;
    quint64 m_nextToken = 0;
};
