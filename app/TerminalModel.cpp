#include "TerminalModel.h"
#include "Unicode13GeneralCategoryMark.h"
#include "Unicode13EastAsianWidth.h"

#include <QByteArray>
#include <QtGlobal>
#include <algorithm>

namespace {
constexpr int MaxColumns = 500;
constexpr int MaxRows = 200;
constexpr int MaxCombiningBytes = 64;

QVector<int> parseParameters(const QByteArray &bytes, int *privatePrefix = nullptr)
{
    QVector<int> result;
    int value = -1;
    if (privatePrefix)
        *privatePrefix = 0;
    for (int i = 0; i < bytes.size(); ++i) {
        const uchar ch = static_cast<uchar>(bytes.at(i));
        if (i == 0 && (ch == '?' || ch == '>' || ch == '!')) {
            if (privatePrefix)
                *privatePrefix = ch;
            else
                return {};
            continue;
        }
        if (ch >= '0' && ch <= '9') {
            if (value < 0)
                value = 0;
            value = qMin(65535, value * 10 + (ch - '0'));
        } else if (ch == ';') {
            result.append(value);
            value = -1;
        } else {
            return {}; // Unsupported prefixes, intermediates, and colon subparameters.
        }
    }
    result.append(value);
    return result;
}

int parameter(const QVector<int> &parameters, int position, int fallback, bool zeroIsFallback = false)
{
    if (position >= parameters.size() || parameters.at(position) < 0)
        return fallback;
    const int value = parameters.at(position);
    return zeroIsFallback && value == 0 ? fallback : value;
}
}

TerminalModel::TerminalModel()
{
    reset();
}

TerminalModel::Screen &TerminalModel::screen()
{
    return m_alternate ? m_alternateScreen : m_main;
}

const TerminalModel::Screen &TerminalModel::screen() const
{
    return m_alternate ? m_alternateScreen : m_main;
}

int TerminalModel::index(int column, int row) const
{
    return row * m_columns + column;
}

const QVector<TerminalCell> &TerminalModel::cells() const
{
    return screen().cells;
}

void TerminalModel::scrollHistory(int lines)
{
    if (!m_alternate)
        m_historyOffset = qBound(0, m_historyOffset + lines, m_history.size());
}

TerminalCell TerminalModel::displayCell(int column, int row) const
{
    if (column < 0 || column >= m_columns || row < 0 || row >= m_rows)
        return TerminalCell{};
    const int absoluteRow = m_history.size() - historyOffset() + row;
    if (!m_alternate && absoluteRow < m_history.size()) {
        const auto &line = m_history.at(absoluteRow);
        if (column >= line.size())
            return TerminalCell{};
        TerminalCell cell = line.at(column);
        if (cell.width == 2 && column + 1 >= m_columns)
            return TerminalCell{};
        return cell;
    }
    const int screenRow = m_alternate ? row : absoluteRow - m_history.size();
    return screen().cells.at(index(column, screenRow));
}

TerminalCell TerminalModel::searchableCell(int column, int absoluteRow) const
{
    if (column < 0 || column >= m_columns || absoluteRow < 0 || absoluteRow >= searchableRows())
        return TerminalCell{};
    const int historySize = m_alternate ? 0 : m_history.size();
    if (absoluteRow < historySize) {
        const auto &line = m_history.at(absoluteRow);
        if (column >= line.size()) return TerminalCell{};
        const TerminalCell cell = line.at(column);
        if (cell.width == 2 && column + 1 >= m_columns) return TerminalCell{};
        return cell;
    }
    return screen().cells.at(index(column, absoluteRow - historySize));
}

int TerminalModel::searchableStoredColumns(int absoluteRow) const
{
    if (absoluteRow < 0 || absoluteRow >= searchableRows()) return 0;
    if (!m_alternate && absoluteRow < m_history.size())
        return qMin(m_columns, m_history.at(absoluteRow).size());
    return m_columns;
}

int TerminalModel::revealSearchRow(int absoluteRow)
{
    if (absoluteRow < 0 || absoluteRow >= searchableRows()) return -1;
    const int historySize = m_alternate ? 0 : m_history.size();
    if (!m_alternate)
        m_historyOffset = qMax(0, historySize - absoluteRow);
    return absoluteRow - (historySize - historyOffset());
}

void TerminalModel::rememberMainRow(int row)
{
    constexpr int MaxHistoryRows = 10000;
    constexpr int MaxHistoryCells = 200000;
    QVector<TerminalCell> line;
    line.reserve(m_columns);
    for (int col = 0; col < m_columns; ++col)
        line.append(m_main.cells.at(index(col, row)));
    m_historyCells += line.size();
    m_history.append(std::move(line));
    if (m_historyOffset > 0)
        ++m_historyOffset;
    while (m_history.size() > MaxHistoryRows || m_historyCells > MaxHistoryCells) {
        m_historyCells -= m_history.first().size();
        m_history.removeFirst();
    }
    m_historyOffset = qMin(m_historyOffset, m_history.size());
}

void TerminalModel::reset()
{
    m_history.clear();
    m_historyCells = 0;
    m_historyOffset = 0;
    m_mainHasOutput = false;
    m_main = Screen{};
    m_alternateScreen = Screen{};
    m_main.marginBottom = m_rows - 1;
    m_alternateScreen.marginBottom = m_rows - 1;
    m_main.cells.resize(m_columns * m_rows);
    m_alternateScreen.cells.resize(m_columns * m_rows);
    m_alternate = false;
    m_originMode = false;
    m_autoWrap = true;
    m_cursorVisible = true;
    m_applicationCursorKeys = false;
    m_bracketedPaste = false;
    m_normalMouseTracking = false;
    m_sgrMouseEncoding = false;
    m_pendingWrap = false;
    m_rendition = TerminalRendition{};
    m_discardedCombiningMarks = 0;
    m_tabStops.clear();
    for (int column = 8; column < m_columns; column += 8)
        m_tabStops.insert(column);
}

void TerminalModel::resize(int columns, int rows)
{
    columns = qBound(1, columns, MaxColumns);
    rows = qBound(1, rows, MaxRows);
    if (columns == m_columns && rows == m_rows)
        return;

    if (rows < m_rows && m_mainHasOutput) {
        for (int row = 0; row < m_rows - rows; ++row)
            rememberMainRow(row);
    }

    auto resizeScreen = [this, columns, rows](Screen &target) {
        QVector<TerminalCell> old = target.cells;
        const int oldColumns = m_columns;
        const int oldRows = m_rows;
        QVector<TerminalCell> next(columns * rows);
        const int copyRows = qMin(oldRows, rows);
        const int sourceRow = oldRows - copyRows;
        const int destinationRow = 0;
        const int copyColumns = qMin(oldColumns, columns);
        for (int row = 0; row < copyRows; ++row) {
            for (int column = 0; column < copyColumns; ++column)
                next[(destinationRow + row) * columns + column] = old[(sourceRow + row) * oldColumns + column];
            for (int column = 0; column < columns; ++column) {
                TerminalCell &cell = next[(destinationRow + row) * columns + column];
                if (cell.width == 0 && (column == 0 || next[(destinationRow + row) * columns + column - 1].width != 2))
                    cell = TerminalCell{};
                else if (cell.width == 2 && (column + 1 >= columns
                         || next[(destinationRow + row) * columns + column + 1].width != 0))
                    cell = TerminalCell{};
            }
        }
        target.cells = std::move(next);
        target.cursorColumn = qBound(0, target.cursorColumn, columns - 1);
        target.cursorRow = qBound(0, target.cursorRow - sourceRow, rows - 1);
        target.marginTop = 0;
        target.marginBottom = rows - 1;
        if (target.saved.valid) {
            target.saved.column = qBound(0, target.saved.column, columns - 1);
            target.saved.row = qBound(0, target.saved.row - sourceRow, rows - 1);
        }
    };
    resizeScreen(m_main);
    resizeScreen(m_alternateScreen);
    m_columns = columns;
    m_rows = rows;
    m_pendingWrap = false;
    for (int column = 8; column < m_columns; column += 8)
        if (!m_tabStops.contains(column))
            m_tabStops.insert(column);
    for (auto it = m_tabStops.begin(); it != m_tabStops.end();) {
        if (*it >= m_columns)
            it = m_tabStops.erase(it);
        else
            ++it;
    }
    clampCursor();
}

void TerminalModel::clearWidePair(int column, int row)
{
    if (column < 0 || column >= m_columns || row < 0 || row >= m_rows)
        return;
    auto &grid = screen().cells;
    TerminalCell &cell = grid[index(column, row)];
    if (cell.width == 0 && column > 0)
        grid[index(column - 1, row)] = erasedBlankCell();
    if (cell.width == 2 && column + 1 < m_columns)
        grid[index(column + 1, row)] = erasedBlankCell();
}

TerminalCell TerminalModel::erasedBlankCell() const
{
    TerminalCell blank;
    blank.text = QStringLiteral(" ");
    blank.rendition.background = m_rendition.background;
    blank.width = 1;
    return blank;
}

void TerminalModel::normalizeWideCells(int row)
{
    if (row < 0 || row >= m_rows)
        return;
    auto &grid = screen().cells;
    for (int column = 0; column < m_columns; ++column) {
        TerminalCell &cell = grid[index(column, row)];
        if (cell.width == 0 && (column == 0 || grid[index(column - 1, row)].width != 2))
            cell = erasedBlankCell();
        else if (cell.width == 2 && (column + 1 >= m_columns || grid[index(column + 1, row)].width != 0))
            cell = erasedBlankCell();
    }
}

void TerminalModel::setCell(int column, int row, const QString &text, int width,
                            const TerminalRendition &style)
{
    if (column < 0 || column >= m_columns || row < 0 || row >= m_rows)
        return;
    clearWidePair(column, row);
    TerminalCell cell;
    cell.text = text;
    cell.rendition = style;
    cell.width = static_cast<quint8>(width);
    screen().cells[index(column, row)] = cell;
    if (width == 2 && column + 1 < m_columns) {
        clearWidePair(column + 1, row);
        TerminalCell continuation;
        continuation.text.clear();
        continuation.rendition = style;
        continuation.width = 0;
        screen().cells[index(column + 1, row)] = continuation;
    }
}

void TerminalModel::clearCell(int column, int row)
{
    TerminalRendition erased;
    erased.background = m_rendition.background;
    setCell(column, row, QStringLiteral(" "), 1, erased);
}

void TerminalModel::clear()
{
    for (int row = 0; row < m_rows; ++row)
        for (int column = 0; column < m_columns; ++column)
            clearCell(column, row);
    screen().cursorColumn = 0;
    screen().cursorRow = 0;
    m_pendingWrap = false;
}

bool TerminalModel::isCombining(uint scalar)
{
    const auto begin = Unicode13GeneralCategory::MarkRanges.begin();
    const auto end = Unicode13GeneralCategory::MarkRanges.end();
    const auto range = std::lower_bound(begin, end, scalar,
        [](const Unicode13GeneralCategory::Range &candidate, uint value) {
            return candidate.last < value;
        });
    return range != end && range->first <= scalar;
}

int TerminalModel::scalarWidth(uint scalar)
{
    if (isCombining(scalar) || scalar == 0x200d || scalar < 0x20 || (scalar >= 0x7f && scalar < 0xa0))
        return 0;
    const auto *begin = std::begin(Unicode13EastAsianWidth::WideFullRanges);
    const auto *end = begin + Unicode13EastAsianWidth::WideFullRangeCount;
    const auto *range = std::lower_bound(begin, end, scalar,
        [](const Unicode13EastAsianWidth::Range &candidate, uint value) {
            return candidate.last < value;
        });
    if (range != end && range->first <= scalar)
        return 2;
    return 1;
}

void TerminalModel::putScalar(uint scalar)
{
    if (!m_alternate)
        m_mainHasOutput = true;
    if (scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff))
        scalar = 0xfffd;
    const QString text = QString::fromUcs4(&scalar, 1);
    if (isCombining(scalar)) {
        int column = m_pendingWrap ? m_columns - 1 : screen().cursorColumn - 1;
        const int row = screen().cursorRow;
        if (column >= 0 && screen().cells.at(index(column, row)).width == 0)
            --column;
        if (column >= 0) {
            TerminalCell &base = screen().cells[index(column, row)];
            const QVector<uint> baseScalars = base.text.toUcs4();
            const bool hasSpacingBase = base.width != 0 && !baseScalars.isEmpty()
                && !isCombining(baseScalars.first());
            if (hasSpacingBase) {
                if (base.text.toUtf8().size() + text.toUtf8().size() <= MaxCombiningBytes) {
                    base.text.append(text);
                    return;
                }
                ++m_discardedCombiningMarks;
                return;
            }
        }
        const uint dottedCircle = 0x25cc;
        const QString dotted = QString::fromUcs4(&dottedCircle, 1) + text;
        if (m_pendingWrap && m_autoWrap) {
            screen().cursorColumn = 0;
            lineFeed();
            m_pendingWrap = false;
        }
        const int targetColumn = screen().cursorColumn;
        const int targetRow = screen().cursorRow;
        setCell(targetColumn, targetRow, dotted, 1, m_rendition);
        if (targetColumn == m_columns - 1) {
            if (m_autoWrap)
                m_pendingWrap = true;
        } else {
            ++screen().cursorColumn;
        }
        return;
    }

    int width = scalarWidth(scalar);
    if (width == 0)
        return;
    if (m_pendingWrap) {
        if (m_autoWrap) {
            screen().cursorColumn = 0;
            lineFeed();
        }
        m_pendingWrap = false;
    }
    if (width == 2 && m_columns == 1) {
        const uint replacement = 0xfffd;
        setCell(screen().cursorColumn, screen().cursorRow,
                QString::fromUcs4(&replacement, 1), 1, m_rendition);
        m_pendingWrap = m_autoWrap;
        return;
    }
    if (width == 2 && screen().cursorColumn == m_columns - 1) {
        if (m_autoWrap) {
            screen().cursorColumn = 0;
            lineFeed();
        } else {
            const uint replacement = 0xfffd;
            setCell(screen().cursorColumn, screen().cursorRow,
                    QString::fromUcs4(&replacement, 1), 1, m_rendition);
            m_pendingWrap = false;
            return;
        }
    }
    const int column = screen().cursorColumn;
    const int row = screen().cursorRow;
    setCell(column, row, text, width, m_rendition);
    if (column + width >= m_columns) {
        screen().cursorColumn = m_columns - 1;
        m_pendingWrap = true;
    } else {
        screen().cursorColumn += width;
    }
}

void TerminalModel::lineFeed()
{
    if (!m_alternate)
        m_mainHasOutput = true;
    m_pendingWrap = false;
    if (screen().cursorRow == screen().marginBottom)
        scrollUp(screen().marginTop, screen().marginBottom, 1);
    else
        screen().cursorRow = qMin(m_rows - 1, screen().cursorRow + 1);
}

void TerminalModel::reverseIndex()
{
    m_pendingWrap = false;
    if (screen().cursorRow == screen().marginTop)
        scrollDown(screen().marginTop, screen().marginBottom, 1);
    else
        screen().cursorRow = qMax(0, screen().cursorRow - 1);
}

void TerminalModel::executeC0(uchar byte)
{
    switch (byte) {
    case 0x07: break;
    case 0x08: m_pendingWrap = false; screen().cursorColumn = qMax(0, screen().cursorColumn - 1); break;
    case 0x09: {
        int next = m_columns - 1;
        for (int stop : m_tabStops)
            if (stop > screen().cursorColumn)
                next = qMin(next, stop);
        screen().cursorColumn = next;
        m_pendingWrap = false;
        break;
    }
    case 0x0a: case 0x0b: case 0x0c: lineFeed(); break;
    case 0x0d: screen().cursorColumn = 0; m_pendingWrap = false; break;
    default: break;
    }
}

void TerminalModel::executeEscape(uchar finalByte)
{
    switch (finalByte) {
    case 'D': lineFeed(); break;
    case 'E': lineFeed(); screen().cursorColumn = 0; break;
    case 'H': m_tabStops.insert(screen().cursorColumn); break;
    case 'M': reverseIndex(); break;
    case '7': saveCursor(); break;
    case '8': restoreCursor(); break;
    case 'c': reset(); break;
    default: break;
    }
}

void TerminalModel::scrollUp(int top, int bottom, int count)
{
    top = qBound(0, top, m_rows - 1);
    bottom = qBound(top, bottom, m_rows - 1);
    count = qBound(1, count, bottom - top + 1);
    auto &grid = screen().cells;
    if (!m_alternate && top == 0 && bottom == m_rows - 1)
        for (int row = 0; row < count; ++row)
            rememberMainRow(row);
    for (int row = top; row <= bottom - count; ++row)
        for (int col = 0; col < m_columns; ++col)
            grid[index(col, row)] = grid[index(col, row + count)];
    for (int row = bottom - count + 1; row <= bottom; ++row)
        for (int col = 0; col < m_columns; ++col)
            clearCell(col, row);
}

void TerminalModel::scrollDown(int top, int bottom, int count)
{
    top = qBound(0, top, m_rows - 1);
    bottom = qBound(top, bottom, m_rows - 1);
    count = qBound(1, count, bottom - top + 1);
    auto &grid = screen().cells;
    for (int row = bottom; row >= top + count; --row)
        for (int col = 0; col < m_columns; ++col)
            grid[index(col, row)] = grid[index(col, row - count)];
    for (int row = top; row < top + count; ++row)
        for (int col = 0; col < m_columns; ++col)
            clearCell(col, row);
}

void TerminalModel::moveCursor(int column, int row, bool originRelative,
                               bool constrainVerticalToOriginRegion)
{
    if (originRelative && m_originMode)
        row += screen().marginTop;
    const bool constrainToRegion = m_originMode
        && (originRelative || constrainVerticalToOriginRegion);
    const int minRow = constrainToRegion ? screen().marginTop : 0;
    const int maxRow = constrainToRegion ? screen().marginBottom : m_rows - 1;
    screen().cursorColumn = qBound(0, column, m_columns - 1);
    screen().cursorRow = qBound(minRow, row, maxRow);
    m_pendingWrap = false;
}

void TerminalModel::saveCursor()
{
    screen().saved.column = screen().cursorColumn;
    screen().saved.row = screen().cursorRow;
    screen().saved.rendition = m_rendition;
    screen().saved.valid = true;
}

void TerminalModel::restoreCursor()
{
    if (!screen().saved.valid)
        return;
    m_rendition = screen().saved.rendition;
    moveCursor(screen().saved.column, screen().saved.row, false, true);
}

void TerminalModel::setMargins(int top, int bottom)
{
    if (top < 0 || bottom >= m_rows || top >= bottom)
        return;
    screen().marginTop = top;
    screen().marginBottom = bottom;
    moveCursor(0, m_originMode ? top : 0);
}

void TerminalModel::eraseDisplay(int mode)
{
    if (mode == 3) {
        if (!m_alternate) {
            m_history.clear();
            m_historyCells = 0;
            m_historyOffset = 0;
        }
        return;
    }
    const int cursorIndex = index(screen().cursorColumn, screen().cursorRow);
    if (mode == 0) {
        for (int i = cursorIndex; i < screen().cells.size(); ++i)
            clearCell(i % m_columns, i / m_columns);
    } else if (mode == 1) {
        for (int i = 0; i <= cursorIndex; ++i)
            clearCell(i % m_columns, i / m_columns);
    } else if (mode == 2) {
        for (int row = 0; row < m_rows; ++row)
            for (int column = 0; column < m_columns; ++column)
                clearCell(column, row);
    }
}

void TerminalModel::eraseLine(int mode)
{
    const int row = screen().cursorRow;
    if (mode == 0) {
        for (int column = screen().cursorColumn; column < m_columns; ++column)
            clearCell(column, row);
    } else if (mode == 1) {
        for (int column = 0; column <= screen().cursorColumn; ++column)
            clearCell(column, row);
    } else if (mode == 2) {
        for (int column = 0; column < m_columns; ++column)
            clearCell(column, row);
    }
}

void TerminalModel::eraseCharacters(int count)
{
    const int end = qMin(m_columns, screen().cursorColumn + qMax(1, count));
    for (int column = screen().cursorColumn; column < end; ++column)
        clearCell(column, screen().cursorRow);
}

void TerminalModel::insertCharacters(int count)
{
    count = qBound(1, count, m_columns - screen().cursorColumn);
    const int row = screen().cursorRow;
    auto &grid = screen().cells;
    for (int column = m_columns - 1; column >= screen().cursorColumn + count; --column)
        grid[index(column, row)] = grid[index(column - count, row)];
    for (int column = screen().cursorColumn; column < screen().cursorColumn + count; ++column)
        clearCell(column, row);
    normalizeWideCells(row);
}

void TerminalModel::deleteCharacters(int count)
{
    count = qBound(1, count, m_columns - screen().cursorColumn);
    const int row = screen().cursorRow;
    auto &grid = screen().cells;
    for (int column = screen().cursorColumn; column < m_columns - count; ++column)
        grid[index(column, row)] = grid[index(column + count, row)];
    for (int column = m_columns - count; column < m_columns; ++column)
        clearCell(column, row);
    normalizeWideCells(row);
}

void TerminalModel::insertLines(int count)
{
    if (screen().cursorRow < screen().marginTop || screen().cursorRow > screen().marginBottom)
        return;
    const int bottom = screen().marginBottom;
    count = qBound(1, count, bottom - screen().cursorRow + 1);
    auto &grid = screen().cells;
    for (int row = bottom; row >= screen().cursorRow + count; --row)
        for (int column = 0; column < m_columns; ++column)
            grid[index(column, row)] = grid[index(column, row - count)];
    for (int row = screen().cursorRow; row < screen().cursorRow + count; ++row)
        for (int column = 0; column < m_columns; ++column)
            clearCell(column, row);
}

void TerminalModel::deleteLines(int count)
{
    if (screen().cursorRow < screen().marginTop || screen().cursorRow > screen().marginBottom)
        return;
    const int bottom = screen().marginBottom;
    count = qBound(1, count, bottom - screen().cursorRow + 1);
    auto &grid = screen().cells;
    for (int row = screen().cursorRow; row <= bottom - count; ++row)
        for (int column = 0; column < m_columns; ++column)
            grid[index(column, row)] = grid[index(column, row + count)];
    for (int row = bottom - count + 1; row <= bottom; ++row)
        for (int column = 0; column < m_columns; ++column)
            clearCell(column, row);
}

TerminalColor TerminalModel::indexedColor(int index)
{
    TerminalColor color;
    color.kind = TerminalColor::Indexed;
    color.index = qBound(0, index, 255);
    return color;
}

void TerminalModel::setRendition(const QVector<int> &parameters)
{
    auto p = [&parameters](int i) { return i < parameters.size() ? parameters.at(i) : -1; };
    int i = 0;
    if (parameters.isEmpty()) {
        m_rendition = TerminalRendition{};
        return;
    }
    while (i < parameters.size()) {
        const int value = p(i) < 0 ? 0 : p(i);
        if (value == 38 || value == 48) {
            const bool foreground = value == 38;
            if (i + 1 >= parameters.size()) { ++i; continue; }
            const int selector = p(i + 1);
            int required = selector == 5 ? 1 : selector == 2 ? 3 : 0;
            if (selector < 0) {
                // Keep an empty selector available to the normal SGR path (0/reset).
                ++i;
                continue;
            }
            if (required == 0) { i += 2; continue; }

            int componentIndex = i + 2;
            int componentsRead = 0;
            while (componentsRead < required && componentIndex < parameters.size()
                   && p(componentIndex) >= 0) {
                ++componentsRead;
                ++componentIndex;
            }
            if (componentsRead != required) {
                // Ignore this color group atomically. Reparse an empty/bad field as
                // an independent SGR parameter so it and later values are retained.
                i = componentIndex;
                continue;
            }

            TerminalColor color;
            if (selector == 5) {
                color = indexedColor(qBound(0, p(i + 2), 255));
            } else {
                color.kind = TerminalColor::Rgb;
                color.red = qBound(0, p(i + 2), 255);
                color.green = qBound(0, p(i + 3), 255);
                color.blue = qBound(0, p(i + 4), 255);
            }
            if (foreground) m_rendition.foreground = color;
            else m_rendition.background = color;
            i += 2 + required;
            continue;
        }
        if (value == 0) m_rendition = TerminalRendition{};
        else if (value == 1) m_rendition.bold = true;
        else if (value == 3) m_rendition.italic = true;
        else if (value == 4) m_rendition.underline = true;
        else if (value == 7) m_rendition.inverse = true;
        else if (value == 22) m_rendition.bold = false;
        else if (value == 23) m_rendition.italic = false;
        else if (value == 24) m_rendition.underline = false;
        else if (value == 27) m_rendition.inverse = false;
        else if (value == 39) m_rendition.foreground = TerminalColor{};
        else if (value == 49) m_rendition.background = TerminalColor{};
        else if (value >= 30 && value <= 37) m_rendition.foreground = indexedColor(value - 30);
        else if (value >= 90 && value <= 97) m_rendition.foreground = indexedColor(value - 90 + 8);
        else if (value >= 40 && value <= 47) m_rendition.background = indexedColor(value - 40);
        else if (value >= 100 && value <= 107) m_rendition.background = indexedColor(value - 100 + 8);
        ++i;
    }
}

void TerminalModel::setAlternateScreen(bool enabled)
{
    if (m_alternate == enabled)
        return;
    ++m_screenEpoch;
    if (enabled) {
        saveCursor();
        m_alternate = true;
        m_alternateScreen = Screen{};
        m_alternateScreen.marginBottom = m_rows - 1;
        m_alternateScreen.cells.resize(m_columns * m_rows);
        m_rendition = TerminalRendition{};
    } else {
        m_alternate = false;
        restoreCursor();
    }
    m_pendingWrap = false;
}

void TerminalModel::setPrivateMode(int mode, bool enabled)
{
    switch (mode) {
    case 1: m_applicationCursorKeys = enabled; break;
    case 6:
        m_originMode = enabled;
        moveCursor(0, enabled ? screen().marginTop : 0);
        break;
    case 7: m_autoWrap = enabled; if (!enabled) m_pendingWrap = false; break;
    case 25: m_cursorVisible = enabled; break;
    case 1000: m_normalMouseTracking = enabled; break;
    case 1006: m_sgrMouseEncoding = enabled; break;
    case 1049: setAlternateScreen(enabled); break;
    case 2004: m_bracketedPaste = enabled; break;
    default: break;
    }
}

void TerminalModel::executeCsi(const QByteArray &sequenceBytes)
{
    if (sequenceBytes.isEmpty()) return;
    const uchar finalByte = static_cast<uchar>(sequenceBytes.back());
    QByteArray body = sequenceBytes.left(sequenceBytes.size() - 1);
    for (const uchar byte : body)
        if (byte >= 0x20 && byte <= 0x2f)
            return;
    int privatePrefix = 0;
    QVector<int> params = parseParameters(body, &privatePrefix);
    if (params.isEmpty())
        return;
    if (privatePrefix == '>' || privatePrefix == '!' || privatePrefix == 0 && body.contains('?'))
        return;
    if (privatePrefix == '?' && finalByte != 'h' && finalByte != 'l')
        return;
    const int first = parameter(params, 0, 1, true);
    switch (finalByte) {
    case 'A': moveCursor(screen().cursorColumn, screen().cursorRow - first, false, true); break;
    case 'B': moveCursor(screen().cursorColumn, screen().cursorRow + first, false, true); break;
    case 'C': moveCursor(screen().cursorColumn + first, screen().cursorRow); break;
    case 'D': moveCursor(screen().cursorColumn - first, screen().cursorRow); break;
    case 'E': moveCursor(0, screen().cursorRow + first, false, true); break;
    case 'F': moveCursor(0, screen().cursorRow - first, false, true); break;
    case 'G': moveCursor(parameter(params, 0, 1, true) - 1, screen().cursorRow); break;
    case 'H': case 'f': moveCursor(parameter(params, 1, 1, true) - 1,
                                     parameter(params, 0, 1, true) - 1, true); break;
    case 'J': eraseDisplay(parameter(params, 0, 0)); break;
    case 'K': eraseLine(parameter(params, 0, 0)); break;
    case 'm': setRendition(params); break;
    case 'r': setMargins(parameter(params, 0, 1, true) - 1,
                         parameter(params, 1, m_rows, true) - 1); break;
    case 's': saveCursor(); break;
    case 'u': restoreCursor(); break;
    case 'S': scrollUp(screen().marginTop, screen().marginBottom, first); break;
    case 'T': scrollDown(screen().marginTop, screen().marginBottom, first); break;
    case '@': insertCharacters(first); break;
    case 'P': deleteCharacters(first); break;
    case 'X': eraseCharacters(first); break;
    case 'L': insertLines(first); break;
    case 'M': deleteLines(first); break;
    case 'n': break; // DSR is answered by the parser after model state is queried.
    case 'h': case 'l':
        if (privatePrefix == '?')
            for (int mode : params)
                if (mode >= 0)
                    setPrivateMode(mode, finalByte == 'h');
        break;
    default: break;
    }
    if (privatePrefix == '?')
        return;
}

void TerminalModel::clampCursor()
{
    screen().cursorColumn = qBound(0, screen().cursorColumn, m_columns - 1);
    screen().cursorRow = qBound(0, screen().cursorRow, m_rows - 1);
}

void TerminalModel::setCursorVisible(bool visible)
{
    m_cursorVisible = visible;
}
