#include "../TerminalModel.h"
#include "../TerminalParser.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QString>
#include <cstdio>
#include <initializer_list>

namespace {
int failures = 0;

void expect(bool condition, const char *description)
{
    if (condition)
        return;
    std::fprintf(stderr, "FAIL: %s\n", description);
    ++failures;
}

QByteArray bytes(std::initializer_list<unsigned char> values)
{
    QByteArray result;
    for (unsigned char value : values)
        result.append(static_cast<char>(value));
    return result;
}

QString firstCells(const TerminalModel &model, int count)
{
    QString result;
    const auto &cells = model.cells();
    for (int i = 0; i < count; ++i)
        result += cells.at(i).text;
    return result;
}

void testMaximalSubpartVectors()
{
    const QString replacement(QChar(0xfffd));
    struct Vector {
        QByteArray input;
        QString output;
        quint64 invalidCount;
        int visibleCells;
    } vectors[] = {
        {bytes({0xe0, 0x80, 0x41}), replacement + replacement + QLatin1Char('A'), 2, 3},
        {bytes({0xed, 0xa0, 0x80}), replacement + replacement + replacement, 3, 3},
        {bytes({0xf0, 0x80, 0x80, 0x41}), replacement + replacement + replacement + QLatin1Char('A'), 3, 4},
        {bytes({0xf4, 0x90, 0x80, 0x80}), replacement + replacement + replacement + replacement, 4, 4},
    };
    for (const auto &vector : vectors) {
        TerminalModel model;
        TerminalParser parser(&model);
        for (char byte : vector.input)
            parser.feed(QByteArray(&byte, 1));
        parser.finish();
        expect(firstCells(model, vector.visibleCells) == vector.output, "Unicode 13 D93b replacement output");
        expect(parser.counters().invalidUtf8 == vector.invalidCount, "Unicode 13 D93b invalid counter");
    }

    TerminalModel model;
    TerminalParser parser(&model);
    parser.feed(bytes({0xe2, 0x82}));
    parser.finish();
    expect(firstCells(model, 1) == replacement, "truncated valid prefix flushes one replacement");
    expect(parser.counters().invalidUtf8 == 1, "truncated valid prefix counts once");
}

void testEscapeFinalsAndLimits()
{
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, 0x30, 'X'}));
        expect(firstCells(model, 1) == QStringLiteral("X"), "ESC 0x30 final returns to Ground");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, 0x3f, 'V'}));
        expect(firstCells(model, 1) == QStringLiteral("V"), "ordinary ESC 0x3f final returns to Ground");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, 0x20, 0x3f, 'Y'}));
        expect(firstCells(model, 1) == QStringLiteral("Y"), "EscapeIntermediate final 0x3f returns to Ground");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        QByteArray sequence("\x1b", 1);
        sequence.append(QByteArray(31, ' ')); // ESC plus 31 intermediates: 32 bytes.
        sequence.append('0'); // 33rd byte is an ESC final.
        sequence.append('A');
        parser.feed(sequence);
        expect(parser.counters().overlongEscape == 1, "33rd Escape byte increments overlong counter");
        expect(parser.counters().parserAbort == 0, "overlong Escape final is not an abort");
        expect(firstCells(model, 1) == QStringLiteral("A"), "overlong Escape final 0x30 ends discard");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        QByteArray sequence("\x1b", 1);
        sequence.append(QByteArray(31, ' '));
        sequence.append(static_cast<char>(0x80)); // 33rd byte is not a final.
        sequence.append(static_cast<char>(0x18)); // CAN aborts the discard.
        sequence.append('B');
        parser.feed(sequence);
        expect(parser.counters().overlongEscape == 1, "non-final Escape overflow counted once");
        expect(parser.counters().parserAbort == 1, "CAN aborts overlong Escape discard once");
        expect(firstCells(model, 1) == QStringLiteral("B"), "Escape discard recovers after CAN");
    }
}

void testCsiLimits()
{
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("A\r", 2));
        QByteArray sequence("\x1b[", 2);
        sequence.append(QByteArray(253, '0'));
        sequence.append('J'); // Total sequence length is 256 bytes, including final.
        parser.feed(sequence);
        expect(model.cells().at(0).text == QStringLiteral(" "), "256-byte CSI is dispatched");
        expect(parser.counters().overlongCsi == 0, "256-byte CSI is within limit");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("A\r", 2));
        QByteArray sequence("\x1b[", 2);
        sequence.append(QByteArray(254, '0'));
        sequence.append('J'); // The final is byte 257 and must not execute.
        parser.feed(sequence);
        expect(model.cells().at(0).text == QStringLiteral("A"), "257th CSI final is not dispatched");
        expect(parser.counters().overlongCsi == 1, "257th CSI byte increments length counter once");
        expect(parser.counters().parserAbort == 0, "overlong final does not count parser abort");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("abc", 3));
        QByteArray sequence("\x1b[", 2);
        for (int value = 1; value <= 32; ++value) {
            if (value > 1)
                sequence.append(';');
            sequence.append(QByteArray::number(value));
        }
        sequence.append('H');
        parser.feed(sequence);
        expect(model.cursorRow() == 0 && model.cursorColumn() == 1, "32 CSI parameters are accepted");
        expect(parser.counters().overlongCsiParameters == 0, "32 CSI parameters do not overflow");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("abc", 3));
        QByteArray sequence("\x1b[", 2);
        for (int value = 0; value < 33; ++value) {
            if (value)
                sequence.append(';');
            sequence.append('1');
        }
        sequence.append('H');
        parser.feed(sequence);
        expect(model.cursorRow() == 0 && model.cursorColumn() == 3, "33 parameter CSI is discarded without execution");
        expect(parser.counters().overlongCsiParameters == 1, "33rd CSI parameter counted immediately once");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("abc", 3));
        parser.feed(QByteArray("\x1b[H\x1b[;5H\x1b[0;0f"));
        expect(model.cursorRow() == 0 && model.cursorColumn() == 0,
               "CSI H and CSI 0;0f default zero coordinates to one");
        parser.feed(QByteArray("\x1b[;5H"));
        expect(model.cursorRow() == 0 && model.cursorColumn() == 4,
               "CSI ;5H defaults empty row and applies column five");
    }
}

void testSgrRecovery()
{
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("\x1b[35m\x1b[38;2;1;2m"));
        const auto &rendition = model.rendition();
        expect(rendition.foreground.kind == TerminalColor::Indexed && rendition.foreground.index == 5,
               "RGB group missing a component leaves the existing foreground unchanged");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("\x1b[35m\x1b[31;38;2;1;;4m"));
        const auto &rendition = model.rendition();
        expect(rendition.foreground.kind == TerminalColor::Default,
               "empty field after malformed RGB group acts as independent SGR reset");
        expect(rendition.underline,
               "parameter after malformed RGB group and empty-field reset remains active");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("\x1b[35m\x1b[38;2;1;;31;4m"));
        const auto &rendition = model.rendition();
        expect(rendition.foreground.kind == TerminalColor::Indexed && rendition.foreground.index == 1,
               "malformed RGB group leaves later independent foreground parameter active");
        expect(rendition.underline, "later independent SGR parameter remains active");
    }
}

void testStringDiscardAndUnicodeCategory()
{
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, ']'}));
        parser.feed(QByteArray(8192, 'x'));
        parser.feed(bytes({0x07, 'Z'}));
        expect(parser.counters().overlongString == 0, "8192-byte string payload is within limit");
        expect(firstCells(model, 1) == QStringLiteral("Z"), "OSC payload is not rendered");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, ']'}));
        parser.feed(QByteArray(8193, 'x'));
        parser.feed(bytes({0x07, 'Q'}));
        expect(parser.counters().overlongString == 1, "8193rd string byte overflows exactly once");
        expect(firstCells(model, 1) == QStringLiteral("Q"), "string discard recovers after OSC BEL");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, ']'}));
        parser.feed(QByteArray(8192, 'x'));
        parser.feed(bytes({0x1b}));
        parser.finish();
        expect(parser.counters().overlongString == 1, "pending ESC at EOF can cross string limit once");
        expect(parser.counters().ignoredControl == 1, "pending non-ST ESC at EOF counts ignored control once");
        expect(parser.counters().parserAbort == 1, "unfinished string at EOF counts one parser abort");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(QByteArray("A", 1));
        parser.feed(bytes({0xcc, 0x81})); // Unicode 13 combining acute.
        expect(model.cells().at(0).text == QString::fromUtf8("A\xcc\x81"), "Unicode 13 mark attaches to its base");
        model.reset();
        model.putScalar(0x1e4ec); // A mark assigned after Unicode 13 is not treated as a mark here.
        expect(model.cells().at(0).text == QString::fromUtf8("\xf0\x9e\x93\xac"),
               "post-Unicode-13 mark category does not vary with Qt runtime");
    }
}

void testDiscardAbortCounts()
{
    for (unsigned char cancel : {static_cast<unsigned char>(0x18), static_cast<unsigned char>(0x1a)}) {
        {
            TerminalModel model;
            TerminalParser parser(&model);
            QByteArray sequence("\x1b", 1);
            sequence.append(QByteArray(32, ' '));
            sequence.append(static_cast<char>(cancel));
            sequence.append('E');
            parser.feed(sequence);
            expect(parser.counters().overlongEscape == 1,
                   "Escape discard records one overflow before cancellation");
            expect(parser.counters().parserAbort == 1,
                   "CAN/SUB aborts Escape discard exactly once");
            expect(firstCells(model, 1) == QStringLiteral("E"),
                   "Escape-discard cancellation returns to Ground");
        }
        {
            TerminalModel model;
            TerminalParser parser(&model);
            QByteArray sequence("\x1b[", 2);
            for (int value = 0; value < 33; ++value) {
                if (value)
                    sequence.append(';');
                sequence.append('1');
            }
            sequence.append(static_cast<char>(cancel));
            sequence.append('P');
            parser.feed(sequence);
            expect(parser.counters().overlongCsiParameters == 1,
                   "parameter discard records one overflow before cancellation");
            expect(parser.counters().parserAbort == 1,
                   "CAN/SUB aborts overlong parameter CSI exactly once");
            expect(firstCells(model, 1) == QStringLiteral("P"),
                   "parameter-discard CSI cancellation returns to Ground");
        }
        {
            TerminalModel model;
            TerminalParser parser(&model);
            QByteArray sequence("\x1b[", 2);
            sequence.append(QByteArray(255, '0'));
            sequence.append(static_cast<char>(cancel));
            sequence.append('L');
            parser.feed(sequence);
            expect(parser.counters().overlongCsi == 1,
                   "length discard records one overflow before cancellation");
            expect(parser.counters().parserAbort == 1,
                   "CAN/SUB aborts overlong length CSI exactly once");
            expect(firstCells(model, 1) == QStringLiteral("L"),
                   "length-discard CSI cancellation returns to Ground");
        }
        {
            TerminalModel model;
            TerminalParser parser(&model);
            QByteArray sequence("\x1b]", 2);
            sequence.append(QByteArray(8193, 'x'));
            sequence.append(static_cast<char>(cancel));
            sequence.append('S');
            parser.feed(sequence);
            expect(parser.counters().overlongString == 1,
                   "string discard records one overflow before cancellation");
            expect(parser.counters().parserAbort == 1,
                   "CAN/SUB aborts string discard exactly once");
            expect(firstCells(model, 1) == QStringLiteral("S"),
                   "string-discard cancellation returns to Ground");
        }
    }
}

void testIncompleteParserEof()
{
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b}));
        parser.finish();
        expect(parser.counters().parserAbort == 1, "unfinished Escape at EOF counts one parser abort");
        parser.feed(QByteArray("E", 1));
        expect(firstCells(model, 1) == QStringLiteral("E"), "text after Escape EOF is parsed in Ground");
        expect(parser.counters().parserAbort == 1, "Escape EOF does not count parser abort twice");
    }
    {
        TerminalModel model;
        TerminalParser parser(&model);
        parser.feed(bytes({0x1b, '['}));
        parser.finish();
        expect(parser.counters().parserAbort == 1, "unfinished CSI at EOF counts one parser abort");
        parser.feed(QByteArray("C", 1));
        expect(firstCells(model, 1) == QStringLiteral("C"), "text after CSI EOF is parsed in Ground");
        expect(parser.counters().parserAbort == 1, "CSI EOF does not count parser abort twice");
    }
}

void testResetAndClear()
{
    TerminalModel model;
    TerminalParser parser(&model);
    parser.feed(QByteArray("abc", 3));
    parser.feed(QByteArray("\x1b[?1049h\x1b[3;4H", 14));
    expect(model.alternateScreen(), "alternate screen selected before active-screen clear");
    model.clear();
    expect(model.cursorColumn() == 0 && model.cursorRow() == 0, "clear homes active cursor");
    expect(model.cells().at(0).text == QStringLiteral(" "), "clear blanks active screen");
    parser.feed(QByteArray("\x1b[?1049l", 8));
    expect(!model.alternateScreen(), "return to primary screen after alternate clear");
    expect(model.cursorColumn() == 3 && model.cursorRow() == 0,
           "clearing alternate screen leaves primary cursor unchanged");
    expect(firstCells(model, 3) == QStringLiteral("abc"),
           "clearing alternate screen leaves existing primary contents unchanged");

    parser.feed(bytes({0x1b, '['}));
    parser.reset();
    model.reset();
    parser.feed(QByteArray("Z", 1));
    expect(firstCells(model, 1) == QStringLiteral("Z"), "new session reset clears parser and model state");
    expect(parser.counters().parserAbort == 0 && parser.counters().invalidUtf8 == 0,
           "new session reset clears parser counters");
}

void testMouseModeState()
{
    TerminalModel first;
    TerminalModel second;
    TerminalParser parser(&first);
    parser.feed("\x1b[?1000h");
    expect(first.normalMouseTracking(), "DECSET 1000 enables normal mouse tracking");
    expect(!first.sgrMouseEncoding() && !first.sgrMouseReporting(),
           "1000 without 1006 does not enable unsupported legacy reports");
    parser.feed("\x1b[?1006h");
    expect(first.sgrMouseReporting(), "DECSET 1006 selects SGR encoding with mode 1000");
    expect(!second.normalMouseTracking() && !second.sgrMouseEncoding(),
           "mouse modes are isolated per terminal model");
    parser.feed("\x1b[?1006l");
    expect(!first.sgrMouseReporting() && first.normalMouseTracking(),
           "DECRST 1006 leaves tracking enabled but suppresses reports");
    parser.feed("\x1b[?1006h");
    parser.feed("\x1b" "c");
    expect(!first.normalMouseTracking() && !first.sgrMouseEncoding(),
           "RIS resets both mouse modes");
}

void testScrollback()
{
    TerminalModel model;
    model.resize(4, 2);
    TerminalParser parser(&model);
    parser.feed("A\r\nB\r\nC");
    expect(model.historyRows() == 1 && model.historyOffset() == 0,
           "full-screen scrolling saves history while following output");
    model.scrollHistory(1);
    expect(model.displayCell(0, 0).text == QStringLiteral("A"), "history row displayed");
    parser.feed("\r\nD");
    expect(model.historyOffset() == 2 && model.displayCell(0, 0).text == QStringLiteral("A"),
           "new output keeps historical viewport anchored");
    model.scrollHistory(-100);
    expect(model.historyOffset() == 0 && model.displayCell(0, 1).text == QStringLiteral("D"),
           "scrolling to bottom resumes live output");
    const int beforeAlternate = model.historyRows();
    parser.feed("\x1b[?1049hX\r\nY\r\nZ");
    expect(model.historyRows() == beforeAlternate && model.historyOffset() == 0,
           "alternate screen does not enter history");
    parser.feed("\x1b[3J");
    expect(model.historyRows() == beforeAlternate && model.cells().at(4).text == QStringLiteral("Z"),
           "erase saved lines leaves alternate screen and main history untouched");
    parser.feed("\x1b[?1049l");
    model.scrollHistory(100);
    expect(model.displayCell(0, 0).text == QStringLiteral("A"), "main history survives alternate screen");
    model.resize(3, 1);
    expect(model.displayCell(0, 0).text == QStringLiteral("A"), "resize preserves history anchor");
    model.reset();
    expect(model.historyRows() == 0 && model.historyOffset() == 0, "reset clears history");
    for (int i = 0; i < 11000; ++i)
        parser.feed("x\r\n");
    expect(model.historyRows() <= 10000, "history row bound enforced");
    parser.feed("\x1b[3J");
    expect(model.historyRows() == 0, "erase saved lines clears history");

    model.reset();
    model.resize(500, 2);
    parser.feed(QByteArray::fromHex("e4b8ad") + "\r\nX\r\nY");
    model.scrollHistory(1);
    expect(model.displayCell(0, 0).width == 2 && model.displayCell(1, 0).width == 0,
           "wide cell and continuation survive in history");
    model.resize(1, 2);
    expect(model.displayCell(0, 0).width == 1 && model.displayCell(0, 0).text.isEmpty(),
           "clipped wide history cell is blank");

    model.reset();
    model.resize(500, 2);
    parser.feed("A\r\nB\r\n");
    for (int i = 0; i < 398; ++i)
        parser.feed("x\r\n");
    parser.feed("y\r\n");
    expect(model.historyRows() == 400, "history capacity enforces 200000 cell limit");
    model.scrollHistory(10000);
    expect(model.displayCell(0, 0).text == QStringLiteral("A"), "oldest retained row is A");
    parser.feed("z\r\n");
    expect(model.historyRows() == 400 && model.historyOffset() == 400
           && model.displayCell(0, 0).text == QStringLiteral("B"),
           "oldest A is evicted and viewport clamps to B");

    model.reset();
    model.resize(4, 3);
    parser.feed("\x1b[2;3r\x1b[3;1Hq\r\nr");
    expect(model.historyRows() == 0, "partial scrolling region is excluded from history");
}
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    testMaximalSubpartVectors();
    testEscapeFinalsAndLimits();
    testCsiLimits();
    testSgrRecovery();
    testStringDiscardAndUnicodeCategory();
    testDiscardAbortCounts();
    testIncompleteParserEof();
    testResetAndClear();
    testMouseModeState();
    testScrollback();
    return failures == 0 ? 0 : 1;
}
