#pragma once

#include <QSet>
#include <QString>
#include <QVector>
#include <QByteArray>

struct TerminalColor
{
    enum Kind { Default, Indexed, Rgb } kind = Default;
    int index = 0;
    int red = 0;
    int green = 0;
    int blue = 0;
};

struct TerminalRendition
{
    TerminalColor foreground;
    TerminalColor background;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
};

struct TerminalCell
{
    QString text;
    TerminalRendition rendition;
    quint8 width = 1; // 0 marks the continuation half of a wide cell.
};

class TerminalModel final
{
public:
    TerminalModel();

    int columns() const { return m_columns; }
    int rows() const { return m_rows; }
    int cursorColumn() const { return screen().cursorColumn; }
    int cursorRow() const { return screen().cursorRow; }
    bool cursorVisible() const { return m_cursorVisible; }
    bool applicationCursorKeys() const { return m_applicationCursorKeys; }
    bool bracketedPaste() const { return m_bracketedPaste; }
    bool normalMouseTracking() const { return m_normalMouseTracking; }
    bool sgrMouseEncoding() const { return m_sgrMouseEncoding; }
    bool sgrMouseReporting() const { return m_normalMouseTracking && m_sgrMouseEncoding; }
    bool alternateScreen() const { return m_alternate; }
    quint64 screenEpoch() const { return m_screenEpoch; }
    bool originMode() const { return m_originMode; }
    int marginTop() const { return screen().marginTop; }
    int marginBottom() const { return screen().marginBottom; }
    quint64 discardedCombiningMarks() const { return m_discardedCombiningMarks; }
    const QVector<TerminalCell> &cells() const;
    int historyRows() const { return m_history.size(); }
    int historyOffset() const { return m_alternate ? 0 : m_historyOffset; }
    void scrollHistory(int lines);
    TerminalCell displayCell(int column, int row) const;
    int searchableRows() const { return (m_alternate ? 0 : m_history.size()) + m_rows; }
    int searchableStoredColumns(int absoluteRow) const;
    TerminalCell searchableCell(int column, int absoluteRow) const;
    int revealSearchRow(int absoluteRow);
    const TerminalRendition &rendition() const { return m_rendition; }

    void resize(int columns, int rows);
    void putScalar(uint scalar);
    void executeC0(uchar byte);
    void executeEscape(uchar finalByte);
    void executeCsi(const QByteArray &sequenceBytes);
    void clear();
    void reset();
    void setCursorVisible(bool visible);

private:
    struct SavedCursor {
        int column = 0;
        int row = 0;
        TerminalRendition rendition;
        bool valid = false;
    };
    struct Screen {
        QVector<TerminalCell> cells;
        int cursorColumn = 0;
        int cursorRow = 0;
        int marginTop = 0;
        int marginBottom = 23;
        SavedCursor saved;
    };

    int index(int column, int row) const;
    Screen &screen();
    const Screen &screen() const;
    void setCell(int column, int row, const QString &text, int width,
                 const TerminalRendition &style);
    TerminalCell erasedBlankCell() const;
    void clearCell(int column, int row);
    void clearWidePair(int column, int row);
    void normalizeWideCells(int row);
    void scrollUp(int top, int bottom, int count);
    void rememberMainRow(int row);
    void scrollDown(int top, int bottom, int count);
    void lineFeed();
    void reverseIndex();
    void moveCursor(int column, int row, bool originRelative = false,
                    bool constrainVerticalToOriginRegion = false);
    void saveCursor();
    void restoreCursor();
    void setMargins(int top, int bottom);
    void eraseDisplay(int mode);
    void eraseLine(int mode);
    void eraseCharacters(int count);
    void insertCharacters(int count);
    void deleteCharacters(int count);
    void insertLines(int count);
    void deleteLines(int count);
    void setRendition(const QVector<int> &parameters);
    void setPrivateMode(int mode, bool enabled);
    void setAlternateScreen(bool enabled);
    void clampCursor();
    static bool isCombining(uint scalar);
    static int scalarWidth(uint scalar);
    static TerminalColor indexedColor(int index);

    int m_columns = 80;
    int m_rows = 24;
    Screen m_main;
    Screen m_alternateScreen;
    QVector<QVector<TerminalCell>> m_history;
    int m_historyOffset = 0;
    int m_historyCells = 0;
    bool m_mainHasOutput = false;
    bool m_alternate = false;
    quint64 m_screenEpoch = 0;
    bool m_originMode = false;
    bool m_autoWrap = true;
    bool m_cursorVisible = true;
    bool m_applicationCursorKeys = false;
    bool m_bracketedPaste = false;
    bool m_normalMouseTracking = false;
    bool m_sgrMouseEncoding = false;
    bool m_pendingWrap = false;
    TerminalRendition m_rendition;
    QSet<int> m_tabStops;
    quint64 m_discardedCombiningMarks = 0;
};
