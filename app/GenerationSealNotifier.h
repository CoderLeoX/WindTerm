#pragma once

#include <QtGlobal>

// Workers may seal a cancelled request and then receive a newer close request
// for the same byte stream. The facade needs one seal notification per request
// generation, even if the receive queue was already sealed by the prior ID.
class GenerationSealNotifier final
{
public:
    bool shouldNotify(quint64 requestId, bool incomplete)
    {
        if (requestId != m_requestId) {
            m_requestId = requestId;
            m_incomplete = incomplete;
            return requestId != 0;
        }
        if (incomplete && !m_incomplete) {
            m_incomplete = true;
            return true;
        }
        return false;
    }

private:
    quint64 m_requestId = 0;
    bool m_incomplete = false;
};
