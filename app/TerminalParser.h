#pragma once

#include "TerminalModel.h"

#include <QByteArray>
#include <functional>

class TerminalParser final
{
public:
    struct Counters {
        quint64 invalidUtf8 = 0;
        quint64 ignoredControl = 0;
        quint64 parserAbort = 0;
        quint64 overlongCsi = 0;
        quint64 overlongCsiParameters = 0;
        quint64 overlongEscape = 0;
        quint64 overlongString = 0;
    };

    using SendCallback = std::function<void(const QByteArray &)>;

    explicit TerminalParser(TerminalModel *model = nullptr, SendCallback send = {});
    void setModel(TerminalModel *model) { m_model = model; }
    void setSendCallback(SendCallback send) { m_send = std::move(send); }
    void feed(const QByteArray &bytes);
    void finish();
    void reset();
    const Counters &counters() const { return m_counters; }

private:
    enum class State { Ground, Escape, EscapeIntermediate, EscapeDiscard, Csi, String };
    enum class StringKind { Osc, Dcs, Sos, Pm, Apc };

    void processGroundByte(uchar byte);
    void processEscapeByte(uchar byte);
    void processEscapeDiscardByte(uchar byte);
    void processCsiByte(uchar byte);
    void processStringByte(uchar byte);
    void processC0(uchar byte);
    void feedUtf8Byte(uchar byte);
    void flushIncompleteUtf8();
    void startString(StringKind kind);
    void appendStringPayload(uchar byte, bool ignoredControl);
    void settlePendingStringEsc();
    void abortParser();
    void finishCsi();
    void sendDsr(const QByteArray &body, uchar finalByte);
    static bool isC0(uchar byte);
    static bool isFinal(uchar byte);
    static bool isEscapeFinal(uchar byte);

    TerminalModel *m_model = nullptr;
    SendCallback m_send;
    State m_state = State::Ground;
    StringKind m_stringKind = StringKind::Osc;
    bool m_csiDiscard = false;
    int m_csiLength = 0;
    int m_csiParameterCount = 1;
    QByteArray m_csiBytes;
    int m_escapeLength = 0;
    bool m_stringDiscard = false;
    bool m_pendingStringEsc = false;
    quint64 m_stringPayloadBytes = 0;
    QByteArray m_utf8Pending;
    int m_utf8Expected = 0;
    Counters m_counters;
};
