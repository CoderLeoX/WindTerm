#pragma once

#include <QByteArray>
#include <QString>
#include <array>
#include <functional>

class TelnetCodec final
{
public:
    struct Counters {
        quint64 incompleteFrames = 0;
        quint64 incompleteSubnegotiations = 0;
        quint64 overlongSubnegotiations = 0;
        quint64 discardLimitCloses = 0;
        quint64 malformedSubnegotiations = 0;
        quint64 malformedCr = 0;
        quint64 nonNvtOctets = 0;
        quint64 refusedNegotiations = 0;
    };

    using ControlSender = std::function<bool(const QByteArray &)>;

    void resetConnection();
    bool begin(const ControlSender &sendControl, int columns, int rows, QString *error);
    bool feed(const QByteArray &wireBytes, QByteArray *applicationBytes, QString *error);
    void finish(QByteArray *applicationBytes);
    bool encodeUserData(const QByteArray &applicationBytes, QByteArray *wireBytes,
                        QString *error) const;
    bool setWindowSize(int columns, int rows, QString *error);

    bool outgoingBinaryEnabled() const;
    const Counters &counters() const { return m_counters; }

private:
    enum class ParseState {
        Data, Iac, VerbOption, SubOption, SubData, SubIac, DiscardSubData, DiscardSubIac
    };
    enum class QState { No, Yes, WantNo, WantYes };
    struct OptionSide {
        QState state = QState::No;
        bool opposite = false;
    };

    bool sendFrame(const QByteArray &frame, QString *error);
    bool sendOption(unsigned char verb, unsigned char option, QString *error);
    bool sendNaws(QString *error);
    bool appendSubnegotiationByte(unsigned char byte, int wireByteCount, QString *error);
    bool countDiscardedSubnegotiationByte(int count, QString *error);
    bool receiveWill(unsigned char option, QByteArray *applicationBytes, QString *error);
    bool receiveWont(unsigned char option, QByteArray *applicationBytes, QString *error);
    bool receiveDo(unsigned char option, QByteArray *applicationBytes, QString *error);
    bool receiveDont(unsigned char option, QByteArray *applicationBytes, QString *error);
    bool requestUs(unsigned char option, bool enable, QString *error);
    bool requestHim(unsigned char option, bool enable, QString *error);
    bool setUsState(unsigned char option, QState state, bool opposite, QString *error,
                    bool sendNawsOnEnable = true);
    bool setHimState(unsigned char option, QState state, bool opposite,
                     QByteArray *applicationBytes, QString *error);
    bool allowUs(unsigned char option) const;
    bool allowHim(unsigned char option) const;
    bool emitApplicationByte(unsigned char byte, QByteArray *applicationBytes);
    void resetParser();

    ControlSender m_sendControl;
    std::array<OptionSide, 256> m_us{};
    std::array<OptionSide, 256> m_him{};
    ParseState m_parseState = ParseState::Data;
    unsigned char m_verb = 0;
    unsigned char m_subOption = 0;
    QByteArray m_subPayload;
    int m_subDiscardBytes = 0;
    bool m_pendingCr = false;
    int m_columns = 80;
    int m_rows = 24;
    Counters m_counters;
    static constexpr int MaxSubnegotiationBytes = 1024;
    static constexpr int MaxDiscardedSubnegotiationBytes = 64 * 1024;
    static constexpr unsigned char Iac = 255;
    static constexpr unsigned char Se = 240;
    static constexpr unsigned char Sb = 250;
    static constexpr unsigned char Will = 251;
    static constexpr unsigned char Wont = 252;
    static constexpr unsigned char Do = 253;
    static constexpr unsigned char Dont = 254;
    static constexpr unsigned char Binary = 0;
    static constexpr unsigned char Echo = 1;
    static constexpr unsigned char SuppressGoAhead = 3;
    static constexpr unsigned char TerminalType = 24;
    static constexpr unsigned char Naws = 31;
};
