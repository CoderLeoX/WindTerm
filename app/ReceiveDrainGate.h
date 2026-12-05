#pragma once

#include <QtGlobal>

// UI-thread state gate for the one terminal input finalization point. Worker
// queues remain owned by their transport facades; this helper only prevents a
// temporary empty queue from being mistaken for end-of-input and makes finish
// exactly-once generation-scoped.
class ReceiveDrainGate final
{
public:
    void begin(quint64 generation)
    {
        if (generation <= m_generation)
            return;
        m_generation = generation;
        m_sealed = false;
        m_finished = false;
        m_incomplete = false;
    }

    bool seal(quint64 generation, bool incomplete)
    {
        if (generation != m_generation || m_sealed)
            return false;
        m_sealed = true;
        m_incomplete = incomplete;
        return true;
    }

    bool finish(quint64 generation, int queuedBytes)
    {
        if (generation != m_generation || !m_sealed || queuedBytes != 0 || m_finished)
            return false;
        m_finished = true;
        return true;
    }

    quint64 generation() const { return m_generation; }
    bool isSealed() const { return m_sealed; }
    bool isFinished() const { return m_finished; }
    bool incomplete() const { return m_incomplete; }

private:
    quint64 m_generation = 0;
    bool m_sealed = true;
    bool m_finished = false;
    bool m_incomplete = false;
};
