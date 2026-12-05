#include "TerminalParser.h"

#include <QtGlobal>

namespace {
constexpr int MaxCsiBytes = 256;
constexpr int MaxCsiParameters = 32;
constexpr int MaxEscapeBytes = 32;
constexpr int MaxStringPayloadBytes = 8 * 1024;
}

TerminalParser::TerminalParser(TerminalModel *model, SendCallback send)
    : m_model(model), m_send(std::move(send))
{
}

void TerminalParser::reset()
{
    m_state = State::Ground;
    m_stringKind = StringKind::Osc;
    m_csiDiscard = false;
    m_csiLength = 0;
    m_csiParameterCount = 1;
    m_csiBytes.clear();
    m_escapeLength = 0;
    m_stringDiscard = false;
    m_pendingStringEsc = false;
    m_stringPayloadBytes = 0;
    m_utf8Pending.clear();
    m_utf8Expected = 0;
    m_counters = Counters{};
}

bool TerminalParser::isC0(uchar byte)
{
    return byte < 0x20;
}

bool TerminalParser::isFinal(uchar byte)
{
    return byte >= 0x40 && byte <= 0x7e;
}

bool TerminalParser::isEscapeFinal(uchar byte)
{
    return byte >= 0x30 && byte <= 0x7e;
}

void TerminalParser::feed(const QByteArray &bytes)
{
    for (const char raw : bytes) {
        const uchar byte = static_cast<uchar>(raw);
        switch (m_state) {
        case State::Ground: processGroundByte(byte); break;
        case State::Escape: processEscapeByte(byte); break;
        case State::EscapeIntermediate:
            processEscapeByte(byte);
            break;
        case State::EscapeDiscard: processEscapeDiscardByte(byte); break;
        case State::Csi: processCsiByte(byte); break;
        case State::String: processStringByte(byte); break;
        }
    }
}

void TerminalParser::processGroundByte(uchar byte)
{
    if (byte == 0x1b || isC0(byte) || byte == 0x7f) {
        flushIncompleteUtf8();
        if (byte == 0x1b) {
            m_state = State::Escape;
            m_escapeLength = 1;
        } else if (byte == 0x18 || byte == 0x1a) {
            ++m_counters.ignoredControl;
        } else if (isC0(byte)) {
            processC0(byte);
        } else {
            ++m_counters.ignoredControl;
        }
        return;
    }
    feedUtf8Byte(byte);
}

void TerminalParser::processEscapeByte(uchar byte)
{
    if (byte == 0x18 || byte == 0x1a) {
        ++m_counters.parserAbort;
        m_state = State::Ground;
        m_escapeLength = 0;
        return;
    }
    if (byte == 0x1b) {
        ++m_counters.parserAbort;
        m_state = State::Escape;
        m_escapeLength = 1;
        return;
    }
    if (isC0(byte)) {
        processC0(byte);
    } else if (byte == 0x7f) {
        ++m_counters.ignoredControl;
    }
    ++m_escapeLength;
    if (m_escapeLength > MaxEscapeBytes) {
        ++m_counters.overlongEscape;
        m_state = isEscapeFinal(byte) ? State::Ground : State::EscapeDiscard;
        if (m_state == State::Ground)
            m_escapeLength = 0;
        return;
    }
    const bool intermediate = m_state == State::EscapeIntermediate;
    if (!intermediate && byte == '[') {
        m_state = State::Csi;
        m_csiLength = 2; // ESC [ introducer is part of the 256-byte CSI limit.
        m_csiParameterCount = 1;
        m_csiDiscard = false;
        m_csiBytes.clear();
        m_escapeLength = 0;
        return;
    }
    if (!intermediate && byte == ']') { startString(StringKind::Osc); m_escapeLength = 0; return; }
    if (!intermediate && byte == 'P') { startString(StringKind::Dcs); m_escapeLength = 0; return; }
    if (!intermediate && byte == 'X') { startString(StringKind::Sos); m_escapeLength = 0; return; }
    if (!intermediate && byte == '^') { startString(StringKind::Pm); m_escapeLength = 0; return; }
    if (!intermediate && byte == '_') { startString(StringKind::Apc); m_escapeLength = 0; return; }
    if (byte >= 0x20 && byte <= 0x2f) {
        m_state = State::EscapeIntermediate;
        return;
    }
    if (isEscapeFinal(byte) && !intermediate && m_model)
        m_model->executeEscape(byte);
    if (isEscapeFinal(byte)) {
        m_state = State::Ground;
        m_escapeLength = 0;
    }
}

void TerminalParser::processEscapeDiscardByte(uchar byte)
{
    if (byte == 0x18 || byte == 0x1a) {
        ++m_counters.parserAbort;
        m_state = State::Ground;
        m_escapeLength = 0;
    } else if (byte == 0x1b) {
        ++m_counters.parserAbort;
        m_state = State::Escape;
        m_escapeLength = 1;
    } else if (isC0(byte)) {
        processC0(byte);
    } else if (byte == 0x7f) {
        ++m_counters.ignoredControl;
    } else if (isEscapeFinal(byte)) {
        m_state = State::Ground;
        m_escapeLength = 0;
    }
}

void TerminalParser::processC0(uchar byte)
{
    switch (byte) {
    case 0x07: case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d:
        if (m_model)
            m_model->executeC0(byte);
        break;
    default:
        ++m_counters.ignoredControl;
        break;
    }
}

void TerminalParser::processCsiByte(uchar byte)
{
    if (byte == 0x18 || byte == 0x1a) {
        ++m_counters.parserAbort;
        m_state = State::Ground;
        m_csiBytes.clear();
        m_csiDiscard = false;
        return;
    }
    if (byte == 0x1b) {
        ++m_counters.parserAbort;
        m_state = State::Escape;
        m_escapeLength = 1;
        m_csiBytes.clear();
        m_csiDiscard = false;
        return;
    }

    if (isC0(byte) || byte == 0x7f) {
        if (byte == 0x7f)
            ++m_counters.ignoredControl;
        else
            processC0(byte);
        if (m_csiDiscard)
            return;
        ++m_csiLength;
        if (m_csiLength > MaxCsiBytes) {
            ++m_counters.overlongCsi;
            m_csiDiscard = true;
            m_csiBytes.clear();
        }
        return;
    }

    if (m_csiDiscard) {
        if (isFinal(byte)) {
            m_state = State::Ground;
            m_csiDiscard = false;
            m_csiBytes.clear();
        }
        return;
    }

    const bool addsParameter = byte == ';';
    if (addsParameter && m_csiParameterCount >= MaxCsiParameters) {
        ++m_counters.overlongCsiParameters;
        m_csiDiscard = true;
        m_csiBytes.clear();
    } else if (addsParameter) {
        ++m_csiParameterCount;
    }

    ++m_csiLength;
    if (m_csiLength > MaxCsiBytes) {
        ++m_counters.overlongCsi;
        m_csiDiscard = true;
        m_csiBytes.clear();
        if (isFinal(byte)) {
            m_state = State::Ground;
            m_csiDiscard = false;
        }
        return;
    }

    if (m_csiDiscard) {
        if (isFinal(byte)) {
            m_state = State::Ground;
            m_csiDiscard = false;
        }
        return;
    }

    m_csiBytes.append(static_cast<char>(byte));
    if (isFinal(byte))
        finishCsi();
}

void TerminalParser::startString(StringKind kind)
{
    m_state = State::String;
    m_stringKind = kind;
    m_stringDiscard = false;
    m_pendingStringEsc = false;
    m_stringPayloadBytes = 0;
}

void TerminalParser::appendStringPayload(uchar byte, bool ignoredControl)
{
    Q_UNUSED(byte)
    if (ignoredControl)
        ++m_counters.ignoredControl;
    if (m_stringDiscard)
        return;
    ++m_stringPayloadBytes;
    if (m_stringPayloadBytes > MaxStringPayloadBytes) {
        ++m_counters.overlongString;
        m_stringDiscard = true;
        m_stringPayloadBytes = MaxStringPayloadBytes + 1;
    }
}

void TerminalParser::settlePendingStringEsc()
{
    if (!m_pendingStringEsc)
        return;
    m_pendingStringEsc = false;
    appendStringPayload(0x1b, true);
}

void TerminalParser::processStringByte(uchar byte)
{
    if (m_pendingStringEsc) {
        m_pendingStringEsc = false;
        if (byte == '\\') {
            m_state = State::Ground;
            m_stringDiscard = false;
            m_stringPayloadBytes = 0;
            return;
        }
        appendStringPayload(0x1b, true);
        processStringByte(byte);
        return;
    }

    if (byte == 0x18 || byte == 0x1a) {
        ++m_counters.parserAbort;
        m_state = State::Ground;
        m_stringDiscard = false;
        m_stringPayloadBytes = 0;
        return;
    }
    if (m_stringKind == StringKind::Osc && byte == 0x07) {
        m_state = State::Ground;
        m_stringDiscard = false;
        m_stringPayloadBytes = 0;
        return;
    }
    if (byte == 0x1b) {
        m_pendingStringEsc = true;
        return;
    }
    appendStringPayload(byte, isC0(byte) || byte == 0x7f);
}

void TerminalParser::feedUtf8Byte(uchar byte)
{
    if (m_utf8Pending.isEmpty()) {
        if (byte < 0x80) {
            if (m_model)
                m_model->putScalar(byte);
            return;
        }
        if (byte >= 0xc2 && byte <= 0xdf) m_utf8Expected = 2;
        else if (byte >= 0xe0 && byte <= 0xef) m_utf8Expected = 3;
        else if (byte >= 0xf0 && byte <= 0xf4) m_utf8Expected = 4;
        else {
            ++m_counters.invalidUtf8;
            if (m_model) m_model->putScalar(0xfffd);
            return;
        }
        m_utf8Pending.append(static_cast<char>(byte));
        return;
    }

    const uchar first = static_cast<uchar>(m_utf8Pending.at(0));
    const bool continuation = (byte & 0xc0) == 0x80;
    bool validSecond = true;
    if (m_utf8Pending.size() == 1 && continuation) {
        if (first == 0xe0) validSecond = byte >= 0xa0;
        else if (first == 0xed) validSecond = byte <= 0x9f;
        else if (first == 0xf0) validSecond = byte >= 0x90;
        else if (first == 0xf4) validSecond = byte <= 0x8f;
    }
    if (!continuation || !validSecond) {
        flushIncompleteUtf8();
        feedUtf8Byte(byte);
        return;
    }
    m_utf8Pending.append(static_cast<char>(byte));
    if (m_utf8Pending.size() != m_utf8Expected)
        return;

    uint scalar = first & (m_utf8Expected == 2 ? 0x1f : m_utf8Expected == 3 ? 0x0f : 0x07);
    for (int i = 1; i < m_utf8Pending.size(); ++i)
        scalar = (scalar << 6) | (static_cast<uchar>(m_utf8Pending.at(i)) & 0x3f);
    m_utf8Pending.clear();
    m_utf8Expected = 0;
    if (m_model)
        m_model->putScalar(scalar);
}

void TerminalParser::flushIncompleteUtf8()
{
    if (m_utf8Pending.isEmpty())
        return;
    m_utf8Pending.clear();
    m_utf8Expected = 0;
    ++m_counters.invalidUtf8;
    if (m_model)
        m_model->putScalar(0xfffd);
}

void TerminalParser::sendDsr(const QByteArray &body, uchar finalByte)
{
    if (finalByte != 'n' || !m_send || body.isEmpty())
        return;
    for (const char byte : body)
        if (byte < '0' || byte > '9')
            return;
    bool ok = false;
    const int query = body.toInt(&ok);
    if (!ok)
        return;
    if (query == 5) {
        m_send(QByteArray("\x1b[0n", 4));
    } else if (query == 6 && m_model) {
        const int rowMaximum = m_model->originMode()
            ? m_model->marginBottom() - m_model->marginTop() + 1 : m_model->rows();
        const int row = qBound(1, m_model->originMode()
                                   ? m_model->cursorRow() - m_model->marginTop() + 1
                                   : m_model->cursorRow() + 1,
                               qMax(1, rowMaximum));
        const int column = qBound(1, m_model->cursorColumn() + 1, m_model->columns());
        m_send(QByteArray("\x1b[", 2) + QByteArray::number(row) + ';'
               + QByteArray::number(column) + 'R');
    }
}

void TerminalParser::finishCsi()
{
    const uchar finalByte = static_cast<uchar>(m_csiBytes.back());
    const QByteArray body = m_csiBytes.left(m_csiBytes.size() - 1);
    sendDsr(body, finalByte);
    if (m_model)
        m_model->executeCsi(m_csiBytes);
    m_csiBytes.clear();
    m_state = State::Ground;
}

void TerminalParser::abortParser()
{
    if (m_state != State::Ground)
        ++m_counters.parserAbort;
    m_state = State::Ground;
    m_csiBytes.clear();
    m_csiDiscard = false;
    m_csiLength = 0;
    m_csiParameterCount = 1;
    m_escapeLength = 0;
    m_stringDiscard = false;
    m_pendingStringEsc = false;
    m_stringPayloadBytes = 0;
}

void TerminalParser::finish()
{
    flushIncompleteUtf8();
    if (m_state != State::Ground) {
        if (m_state == State::String)
            settlePendingStringEsc();
        abortParser();
    }
}
