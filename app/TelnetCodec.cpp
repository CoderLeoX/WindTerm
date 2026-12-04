#include "TelnetCodec.h"

#include <QtGlobal>

void TelnetCodec::resetConnection()
{
    for (OptionSide &side : m_us)
        side = OptionSide{};
    for (OptionSide &side : m_him)
        side = OptionSide{};
    m_sendControl = {};
    m_columns = 80;
    m_rows = 24;
    resetParser();
}

bool TelnetCodec::begin(const ControlSender &sendControl, int columns, int rows, QString *error)
{
    m_sendControl = sendControl;
    m_columns = qBound(1, columns, 65535);
    m_rows = qBound(1, rows, 65535);
    // RFC 1143 Q method: each direction of each option has its own state.
    return requestUs(Binary, true, error)
        && requestHim(Binary, true, error)
        && requestUs(SuppressGoAhead, true, error)
        && requestHim(SuppressGoAhead, true, error)
        && requestUs(Naws, true, error);
}

bool TelnetCodec::feed(const QByteArray &wireBytes, QByteArray *applicationBytes, QString *error)
{
    for (const char raw : wireBytes) {
        const auto byte = static_cast<unsigned char>(raw);
        switch (m_parseState) {
        case ParseState::Data:
            if (byte == Iac)
                m_parseState = ParseState::Iac;
            else if (!emitApplicationByte(byte, applicationBytes))
                return false;
            break;
        case ParseState::Iac:
            if (byte == Iac) {
                if (!emitApplicationByte(Iac, applicationBytes))
                    return false;
                m_parseState = ParseState::Data;
            } else if (byte == Will || byte == Wont || byte == Do || byte == Dont) {
                m_verb = byte;
                m_parseState = ParseState::VerbOption;
            } else if (byte == Sb) {
                m_parseState = ParseState::SubOption;
            } else {
                // Other Telnet command frames are consumed, not terminal data.
                m_parseState = ParseState::Data;
            }
            break;
        case ParseState::VerbOption: {
            bool ok = true;
            if (m_verb == Will)
                ok = receiveWill(byte, applicationBytes, error);
            else if (m_verb == Wont)
                ok = receiveWont(byte, applicationBytes, error);
            else if (m_verb == Do)
                ok = receiveDo(byte, applicationBytes, error);
            else
                ok = receiveDont(byte, applicationBytes, error);
            m_parseState = ParseState::Data;
            if (!ok)
                return false;
            break;
        }
        case ParseState::SubOption:
            m_subOption = byte;
            m_subPayload.clear();
            m_subDiscardBytes = 0;
            m_parseState = ParseState::SubData;
            break;
        case ParseState::SubData:
            if (byte == Iac) {
                m_parseState = ParseState::SubIac;
            } else if (!appendSubnegotiationByte(byte, 1, error)) {
                return false;
            }
            break;
        case ParseState::SubIac:
            if (byte == Iac) {
                if (!appendSubnegotiationByte(Iac, 2, error))
                    return false;
                m_parseState = ParseState::SubData;
            } else if (byte == Se) {
                m_subPayload.clear();
                m_subDiscardBytes = 0;
                m_parseState = ParseState::Data;
            } else {
                ++m_counters.malformedSubnegotiations;
                m_subPayload.clear();
                m_subDiscardBytes = 2;
                m_parseState = ParseState::DiscardSubData;
                if (!countDiscardedSubnegotiationByte(0, error))
                    return false;
            }
            break;
        case ParseState::DiscardSubData:
            if (byte == Iac)
                m_parseState = ParseState::DiscardSubIac;
            else if (!countDiscardedSubnegotiationByte(1, error))
                return false;
            break;
        case ParseState::DiscardSubIac:
            if (byte == Se) {
                m_subDiscardBytes = 0;
                m_parseState = ParseState::Data;
            } else if (byte == Iac) {
                m_parseState = ParseState::DiscardSubData;
                if (!countDiscardedSubnegotiationByte(2, error))
                    return false;
            } else {
                m_parseState = ParseState::DiscardSubData;
                if (!countDiscardedSubnegotiationByte(2, error))
                    return false;
            }
            break;
        }
    }
    return true;
}

void TelnetCodec::finish(QByteArray *applicationBytes)
{
    if (m_parseState != ParseState::Data) {
        ++m_counters.incompleteFrames;
        if (m_parseState == ParseState::SubOption || m_parseState == ParseState::SubData
            || m_parseState == ParseState::SubIac || m_parseState == ParseState::DiscardSubData
            || m_parseState == ParseState::DiscardSubIac)
            ++m_counters.incompleteSubnegotiations;
    }
    resetParser();
    if (m_pendingCr) {
        applicationBytes->append('\r');
        m_pendingCr = false;
    }
}

bool TelnetCodec::encodeUserData(const QByteArray &applicationBytes, QByteArray *wireBytes,
                                 QString *error) const
{
    const bool binary = outgoingBinaryEnabled();
    if (!binary) {
        for (const char raw : applicationBytes) {
            if (static_cast<unsigned char>(raw) > 0x7f) {
                if (error)
                    *error = QStringLiteral("This Telnet peer has not accepted outgoing BINARY. Non-ASCII input was rejected; request BINARY or use ASCII.");
                return false;
            }
        }
    }

    wireBytes->clear();
    wireBytes->reserve(applicationBytes.size() * 2);
    for (const char raw : applicationBytes) {
        const auto byte = static_cast<unsigned char>(raw);
        if (!binary && byte == '\r') {
            wireBytes->append('\r');
            wireBytes->append('\n');
        } else {
            wireBytes->append(raw);
            if (byte == Iac)
                wireBytes->append(raw);
        }
    }
    return true;
}

bool TelnetCodec::setWindowSize(int columns, int rows, QString *error)
{
    m_columns = qBound(1, columns, 65535);
    m_rows = qBound(1, rows, 65535);
    if (m_us[Naws].state == QState::Yes)
        return sendNaws(error);
    return true;
}

bool TelnetCodec::outgoingBinaryEnabled() const
{
    return m_us[Binary].state == QState::Yes;
}

bool TelnetCodec::sendFrame(const QByteArray &frame, QString *error)
{
    if (m_sendControl && m_sendControl(frame))
        return true;
    if (error)
        *error = QStringLiteral("Telnet control bytes could not enter the reserved TCP queue. The connection will close to avoid a stuck negotiation.");
    return false;
}

bool TelnetCodec::sendOption(unsigned char verb, unsigned char option, QString *error)
{
    QByteArray frame;
    frame.append(static_cast<char>(Iac));
    frame.append(static_cast<char>(verb));
    frame.append(static_cast<char>(option));
    return sendFrame(frame, error);
}

bool TelnetCodec::sendNaws(QString *error)
{
    QByteArray frame;
    frame.reserve(9);
    frame.append(static_cast<char>(Iac));
    frame.append(static_cast<char>(Sb));
    frame.append(static_cast<char>(Naws));
    const auto appendEscaped = [&frame](unsigned char byte) {
        frame.append(static_cast<char>(byte));
        if (byte == 255)
            frame.append(static_cast<char>(byte));
    };
    appendEscaped(static_cast<unsigned char>((m_columns >> 8) & 0xff));
    appendEscaped(static_cast<unsigned char>(m_columns & 0xff));
    appendEscaped(static_cast<unsigned char>((m_rows >> 8) & 0xff));
    appendEscaped(static_cast<unsigned char>(m_rows & 0xff));
    frame.append(static_cast<char>(Iac));
    frame.append(static_cast<char>(Se));
    return sendFrame(frame, error);
}

bool TelnetCodec::appendSubnegotiationByte(unsigned char byte, int wireByteCount, QString *error)
{
    if (m_subPayload.size() < MaxSubnegotiationBytes) {
        m_subPayload.append(static_cast<char>(byte));
        return true;
    }
    ++m_counters.overlongSubnegotiations;
    m_subPayload.clear();
    m_subDiscardBytes = wireByteCount;
    m_parseState = ParseState::DiscardSubData;
    return countDiscardedSubnegotiationByte(0, error);
}

bool TelnetCodec::countDiscardedSubnegotiationByte(int count, QString *error)
{
    m_subDiscardBytes += count;
    if (m_subDiscardBytes < MaxDiscardedSubnegotiationBytes)
        return true;
    ++m_counters.discardLimitCloses;
    if (error)
        *error = QStringLiteral("A Telnet subnegotiation did not terminate within 64 KiB of discard data. The connection will close.");
    return false;
}

bool TelnetCodec::receiveWill(unsigned char option, QByteArray *applicationBytes, QString *error)
{
    OptionSide &side = m_him[option];
    switch (side.state) {
    case QState::No:
        if (allowHim(option)) {
            if (!setHimState(option, QState::Yes, false, applicationBytes, error))
                return false;
            return sendOption(Do, option, error);
        }
        ++m_counters.refusedNegotiations;
        return sendOption(Dont, option, error);
    case QState::Yes:
        return true;
    case QState::WantNo:
        if (!side.opposite)
            return setHimState(option, QState::No, false, applicationBytes, error);
        return setHimState(option, QState::Yes, false, applicationBytes, error);
    case QState::WantYes:
        if (!side.opposite)
            return setHimState(option, QState::Yes, false, applicationBytes, error);
        if (!setHimState(option, QState::WantNo, false, applicationBytes, error))
            return false;
        return sendOption(Dont, option, error);
    }
    return true;
}

bool TelnetCodec::receiveWont(unsigned char option, QByteArray *applicationBytes, QString *error)
{
    OptionSide &side = m_him[option];
    switch (side.state) {
    case QState::No:
        return true;
    case QState::Yes:
        return setHimState(option, QState::No, false, applicationBytes, error);
    case QState::WantNo:
        if (!side.opposite)
            return setHimState(option, QState::No, false, applicationBytes, error);
        if (!setHimState(option, QState::WantYes, false, applicationBytes, error))
            return false;
        return sendOption(Do, option, error);
    case QState::WantYes:
        return setHimState(option, QState::No, false, applicationBytes, error);
    }
    return true;
}

bool TelnetCodec::receiveDo(unsigned char option, QByteArray *applicationBytes, QString *error)
{
    OptionSide &side = m_us[option];
    switch (side.state) {
    case QState::No:
        if (allowUs(option)) {
            if (!setUsState(option, QState::Yes, false, error, false))
                return false;
            if (!sendOption(Will, option, error))
                return false;
            if (option == Naws)
                return sendNaws(error);
            return true;
        }
        ++m_counters.refusedNegotiations;
        return sendOption(Wont, option, error);
    case QState::Yes:
        return true;
    case QState::WantNo:
        if (!side.opposite)
            return setUsState(option, QState::No, false, error);
        return setUsState(option, QState::Yes, false, error);
    case QState::WantYes:
        if (!side.opposite) {
            return setUsState(option, QState::Yes, false, error);
        }
        if (!setUsState(option, QState::WantNo, false, error))
            return false;
        return sendOption(Wont, option, error);
    }
    return true;
}

bool TelnetCodec::receiveDont(unsigned char option, QByteArray *applicationBytes, QString *error)
{
    OptionSide &side = m_us[option];
    switch (side.state) {
    case QState::No:
        return true;
    case QState::Yes:
        return setUsState(option, QState::No, false, error);
    case QState::WantNo:
        if (!side.opposite)
            return setUsState(option, QState::No, false, error);
        if (!setUsState(option, QState::WantYes, false, error))
            return false;
        return sendOption(Will, option, error);
    case QState::WantYes:
        return setUsState(option, QState::No, false, error);
    }
    Q_UNUSED(applicationBytes);
    return true;
}

bool TelnetCodec::requestUs(unsigned char option, bool enable, QString *error)
{
    OptionSide &side = m_us[option];
    if (enable) {
        switch (side.state) {
        case QState::No:
            if (!setUsState(option, QState::WantYes, false, error))
                return false;
            return sendOption(Will, option, error);
        case QState::WantNo:
            if (!side.opposite)
                return setUsState(option, QState::WantNo, true, error);
            return true;
        case QState::WantYes:
            if (side.opposite)
                return setUsState(option, QState::WantYes, false, error);
            return true;
        case QState::Yes:
            return true;
        }
    } else {
        switch (side.state) {
        case QState::Yes:
            if (!setUsState(option, QState::WantNo, false, error))
                return false;
            return sendOption(Wont, option, error);
        case QState::WantNo:
            if (side.opposite)
                return setUsState(option, QState::WantNo, false, error);
            return true;
        case QState::WantYes:
            if (!side.opposite)
                return setUsState(option, QState::WantYes, true, error);
            return true;
        case QState::No:
            return true;
        }
    }
    return true;
}

bool TelnetCodec::requestHim(unsigned char option, bool enable, QString *error)
{
    OptionSide &side = m_him[option];
    if (enable) {
        switch (side.state) {
        case QState::No:
            if (!setHimState(option, QState::WantYes, false, nullptr, error))
                return false;
            return sendOption(Do, option, error);
        case QState::WantNo:
            if (!side.opposite)
                return setHimState(option, QState::WantNo, true, nullptr, error);
            return true;
        case QState::WantYes:
            if (side.opposite)
                return setHimState(option, QState::WantYes, false, nullptr, error);
            return true;
        case QState::Yes:
            return true;
        }
    } else {
        switch (side.state) {
        case QState::Yes:
            if (!setHimState(option, QState::WantNo, false, nullptr, error))
                return false;
            return sendOption(Dont, option, error);
        case QState::WantNo:
            if (side.opposite)
                return setHimState(option, QState::WantNo, false, nullptr, error);
            return true;
        case QState::WantYes:
            if (!side.opposite)
                return setHimState(option, QState::WantYes, true, nullptr, error);
            return true;
        case QState::No:
            return true;
        }
    }
    return true;
}

bool TelnetCodec::setUsState(unsigned char option, QState state, bool opposite, QString *error,
                             bool sendNawsOnEnable)
{
    const bool wasEnabled = m_us[option].state == QState::Yes;
    m_us[option].state = state;
    m_us[option].opposite = opposite;
    const bool enabled = state == QState::Yes;
    if (sendNawsOnEnable && !wasEnabled && enabled && option == Naws)
        return sendNaws(error);
    return true;
}

bool TelnetCodec::setHimState(unsigned char option, QState state, bool opposite,
                              QByteArray *applicationBytes, QString *error)
{
    const bool wasEnabled = m_him[option].state == QState::Yes;
    const bool willEnable = state == QState::Yes;
    if (option == Binary && !wasEnabled && willEnable && m_pendingCr && applicationBytes) {
        applicationBytes->append('\r');
        m_pendingCr = false;
    }
    m_him[option].state = state;
    m_him[option].opposite = opposite;
    Q_UNUSED(error);
    return true;
}

bool TelnetCodec::allowUs(unsigned char option) const
{
    return option == Binary || option == SuppressGoAhead || option == Naws;
}

bool TelnetCodec::allowHim(unsigned char option) const
{
    return option == Binary || option == SuppressGoAhead || option == Echo;
}

bool TelnetCodec::emitApplicationByte(unsigned char byte, QByteArray *applicationBytes)
{
    if (m_him[Binary].state == QState::Yes) {
        applicationBytes->append(static_cast<char>(byte));
        return true;
    }
    if (m_pendingCr) {
        applicationBytes->append('\r');
        m_pendingCr = false;
        if (byte == 0)
            return true;
        if (byte == '\n') {
            applicationBytes->append('\n');
            return true;
        }
        ++m_counters.malformedCr;
    }
    if (byte == '\r') {
        m_pendingCr = true;
        return true;
    }
    if (byte >= 0x80)
        ++m_counters.nonNvtOctets;
    applicationBytes->append(static_cast<char>(byte));
    return true;
}

void TelnetCodec::resetParser()
{
    m_parseState = ParseState::Data;
    m_verb = 0;
    m_subOption = 0;
    m_subPayload.clear();
    m_subDiscardBytes = 0;
    m_pendingCr = false;
}
