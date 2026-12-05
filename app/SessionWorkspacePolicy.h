#pragma once

#include "SessionProfile.h"

#include <QByteArray>
#include <QHash>
#include <QVector>
#include <algorithm>

// Deterministic workspace policy kept separate from widgets so the fairness,
// capacity and profile-retention rules can be covered by project vectors.
class SessionWorkspacePolicy final
{
public:
    static constexpr int MaxTabs = 8;
    static constexpr int PerTabRxBytes = 64 * 1024;
    static constexpr int WorkspaceRxBytes = 512 * 1024;
    static constexpr int TickMilliseconds = 16;
    static constexpr int SoftBudgetMilliseconds = 4;
    static constexpr qint64 MaxPausedFrameBytesPerTab = 8ll * 1024ll * 1024ll;
    static constexpr qint64 MaxPausedFrameBytesWorkspace = 32ll * 1024ll * 1024ll;

    struct FacadePlan {
        bool serial = false;
        bool rawTcp = false;
        bool telnet = false;
        bool ssh = false;
        bool localShell = false;
        bool sftpCapable = false;
        int primaryCount() const
        {
            return int(serial) + int(rawTcp) + int(telnet) + int(ssh) + int(localShell);
        }
    };

    static FacadePlan facadePlan(SessionTransport transport)
    {
        FacadePlan plan;
        switch (transport) {
        case SessionTransport::Serial: plan.serial = true; break;
        case SessionTransport::RawTcp: plan.rawTcp = true; break;
        case SessionTransport::Telnet: plan.telnet = true; break;
        case SessionTransport::Ssh: plan.ssh = true; plan.sftpCapable = true; break;
        case SessionTransport::LocalShell: plan.localShell = true; break;
        }
        return plan;
    }

    class PausedFrameBudget final
    {
    public:
        bool reserve(const void *owner, qint64 bytes)
        {
            if (!owner || bytes < 0 || bytes > MaxPausedFrameBytesPerTab)
                return false;
            const qint64 previous = m_reservations.value(owner, 0);
            if (bytes == 0) {
                m_reservations.remove(owner);
                m_totalBytes -= previous;
                return true;
            }
            const qint64 nextTotal = m_totalBytes - previous + bytes;
            if (nextTotal > MaxPausedFrameBytesWorkspace)
                return false;
            m_reservations.insert(owner, bytes);
            m_totalBytes = nextTotal;
            return true;
        }

        qint64 totalBytes() const { return m_totalBytes; }
        qint64 bytesFor(const void *owner) const { return m_reservations.value(owner, 0); }

    private:
        QHash<const void *, qint64> m_reservations;
        qint64 m_totalBytes = 0;
    };

    static bool canOpenTab(int currentCount, bool closeWaveActive = false)
    {
        return !closeWaveActive && currentCount >= 0 && currentCount < MaxTabs;
    }

    static bool acceptsUserInput(const QString &tabId, const QString &activeTabId,
                                 bool closing)
    {
        return !closing && !tabId.isEmpty() && tabId == activeTabId;
    }

    static bool acceptsResize(const QString &tabId, const QString &activeTabId,
                              bool closing)
    {
        return acceptsUserInput(tabId, activeTabId, closing);
    }

    static bool acceptsResize(bool active, bool closing) { return active && !closing; }

    static bool mayFinishInput(bool sealed, int queuedBytes, bool alreadyFinished)
    {
        return sealed && queuedBytes == 0 && !alreadyFinished;
    }

    static bool mayRetire(bool finishInputCalled, int pendingWorkers)
    {
        return finishInputCalled && pendingWorkers == 0;
    }

    template <typename Send>
    static bool routeParserResponse(bool closing, bool hasSession,
                                    const QByteArray &bytes, Send send)
    {
        if (closing || !hasSession || bytes.isEmpty()) return false;
        send(bytes);
        return true;
    }

    template <typename Send>
    static bool routeUserInput(bool active, bool closing, bool hasSession,
                               const QByteArray &bytes, Send send)
    {
        if (!active || closing || !hasSession || bytes.isEmpty()) return false;
        send(bytes);
        return true;
    }

    static bool profileCanBeDeleted(const QVector<QString> &profileIds,
                                    const QVector<bool> &retired,
                                    const QString &candidate)
    {
        return !profileInUse(profileIds, retired, candidate);
    }

    struct DrainSlice { int tabIndex = -1; int bytes = 0; };

    static QVector<DrainSlice> planRxDrain(const QVector<int> &queuedBytes,
                                           int startIndex,
                                           int elapsedMilliseconds = 0)
    {
        QVector<DrainSlice> plan;
        if (queuedBytes.isEmpty() || elapsedMilliseconds >= SoftBudgetMilliseconds)
            return plan;
        const int count = std::min(MaxTabs, queuedBytes.size());
        int remaining = WorkspaceRxBytes;
        const int start = ((startIndex % count) + count) % count;
        for (int offset = 0; offset < count && remaining > 0; ++offset) {
            const int index = (start + offset) % count;
            const int amount = std::min({std::max(0, queuedBytes.at(index)),
                                         PerTabRxBytes, remaining});
            if (amount > 0) {
                plan.push_back({index, amount});
                remaining -= amount;
            }
        }
        return plan;
    }

    static int nextStartIndex(int startIndex, int tabCount)
    {
        return tabCount <= 0 ? 0 : (startIndex + 1) % tabCount;
    }

    static bool profileInUse(const QVector<QString> &profileIds,
                             const QVector<bool> &retired,
                             const QString &candidate)
    {
        const int count = std::min(profileIds.size(), retired.size());
        for (int i = 0; i < count; ++i) {
            if (!retired.at(i) && profileIds.at(i) == candidate)
                return true;
        }
        return false;
    }
};
