#include "TerminalWidget.h"
#include "TerminalMiddleClickPaste.h"
#include "TerminalRightClickPaste.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QInputMethodEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QToolTip>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <utility>

TerminalWidget::TerminalWidget(std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> frameBudget,
                               QWidget *parent)
    : QWidget(parent), m_parser(&m_model, [this](const QByteArray &bytes) {
        emit responseRequested(bytes);
    }), m_frameBudget(std::move(frameBudget))
{
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(tr("Drag to select; Ctrl+Shift+C copies. Ctrl+Shift+F finds; Ctrl+Shift+G/H finds next/previous."));
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setAutoFillBackground(true);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    QFontMetrics metrics(font());
    m_cellWidth = qMax(1, metrics.horizontalAdvance(QLatin1Char('M')));
    m_cellHeight = qMax(1, metrics.height());
    setMinimumSize(m_cellWidth + 2 * m_padding, m_cellHeight + 2 * m_padding);
}

TerminalWidget::~TerminalWidget()
{
    releasePausedFrame();
}

QSize TerminalWidget::sizeHint() const
{
    return QSize(m_cellWidth * 80 + 2 * m_padding, m_cellHeight * 24 + 2 * m_padding);
}

void TerminalWidget::feedBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    clearSelection();
    const quint64 previousScreenEpoch = m_model.screenEpoch();
    m_parser.feed(bytes);
    if (previousScreenEpoch != m_model.screenEpoch()) {
        m_wheelAngleRemainder = 0;
        m_wheelPixelRemainder = 0;
    }
    update();
    emit parserCountersChanged();
}

void TerminalWidget::finishInput()
{
    clearSelection();
    m_parser.finish();
    update();
    emit parserCountersChanged();
}

void TerminalWidget::resetSession()
{
    clearSelection();
    m_findQuery.clear();
    m_model.reset();
    m_wheelAngleRemainder = 0;
    m_wheelPixelRemainder = 0;
    m_parser.reset();
    releasePausedFrame();
    update();
    emit parserCountersChanged();
}

void TerminalWidget::clearScreen()
{
    clearSelection();
    m_model.clear();
    releasePausedFrame();
    update();
}

bool TerminalWidget::setAutoScrollEnabled(bool enabled)
{
    if (m_autoScroll == enabled)
        return true;
    if (!enabled)
    {
        if (!m_frameBudget)
            return false;
        constexpr qint64 bytesPerPixel = 4;
        const qint64 maxPixels = SessionWorkspacePolicy::MaxPausedFrameBytesPerTab / bytesPerPixel;
        const int sourceWidth = qMax(1, width());
        const int sourceHeight = qMax(1, height());
        const qint64 sourcePixels = static_cast<qint64>(sourceWidth) * sourceHeight;
        qreal scale = 1.0;
        if (sourcePixels > maxPixels)
            scale = qSqrt(static_cast<qreal>(maxPixels) / static_cast<qreal>(sourcePixels));
        const QSize imageSize(qMax(1, static_cast<int>(sourceWidth * scale)),
                              qMax(1, static_cast<int>(sourceHeight * scale)));
        const qint64 expectedBytes = static_cast<qint64>(imageSize.width())
            * imageSize.height() * bytesPerPixel;
        if (!m_frameBudget->reserve(this, expectedBytes))
            return false;
        clearSelection();
        QImage snapshot(imageSize, QImage::Format_ARGB32_Premultiplied);
        if (snapshot.isNull()) {
            m_frameBudget->reserve(this, 0);
            return false;
        }
        snapshot.fill(m_colorScheme.defaultBackground);
        QPainter painter(&snapshot);
        painter.scale(static_cast<qreal>(imageSize.width()) / sourceWidth,
                      static_cast<qreal>(imageSize.height()) / sourceHeight);
        paintTerminalContents(painter);
        painter.end();
        const qint64 actualBytes = snapshot.sizeInBytes();
        if (actualBytes <= 0 || actualBytes > SessionWorkspacePolicy::MaxPausedFrameBytesPerTab
            || !m_frameBudget->reserve(this, actualBytes)) {
            m_frameBudget->reserve(this, 0);
            return false;
        }
        m_reservedFrameBytes = actualBytes;
        m_pausedFrame = std::move(snapshot);
    } else {
        releasePausedFrame();
    }
    m_autoScroll = enabled;
    clearSelection();
    m_wheelAngleRemainder = 0;
    m_wheelPixelRemainder = 0;
    update();
    return true;
}

void TerminalWidget::releasePausedFrame()
{
    m_pausedFrame = QImage{};
    if (m_frameBudget && m_reservedFrameBytes > 0)
        m_frameBudget->reserve(this, 0);
    m_reservedFrameBytes = 0;
}

void TerminalWidget::setColorScheme(const TerminalColorScheme &scheme)
{
    if (!TerminalColorScheme::containsId(scheme.id))
        return;
    const TerminalColorScheme &validated = TerminalColorScheme::byId(scheme.id);
    if (m_colorScheme.id == validated.id)
        return;
    const TerminalColorScheme previous = m_colorScheme;
    m_colorScheme = validated;
    if (!m_autoScroll && !refreshPausedFrame())
        m_colorScheme = previous;
    update();
}

bool TerminalWidget::refreshPausedFrame()
{
    if (m_autoScroll || !m_frameBudget || m_pausedFrame.isNull())
        return true;
    QPainter painter(&m_pausedFrame);
    if (!painter.isActive())
        return false;
    painter.scale(static_cast<qreal>(m_pausedFrame.width()) / qMax(1, width()),
                  static_cast<qreal>(m_pausedFrame.height()) / qMax(1, height()));
    paintTerminalContents(painter);
    painter.end();
    const qint64 bytes = m_pausedFrame.sizeInBytes();
    if (bytes <= 0 || bytes > SessionWorkspacePolicy::MaxPausedFrameBytesPerTab
        || !m_frameBudget->reserve(this, bytes))
        return false;
    m_reservedFrameBytes = bytes;
    return true;
}

void TerminalWidget::resizeModelToViewport()
{
    QFontMetrics metrics(font());
    const int newCellWidth = qMax(1, metrics.horizontalAdvance(QLatin1Char('M')));
    const int newCellHeight = qMax(1, metrics.height());
    if (newCellWidth != m_cellWidth || newCellHeight != m_cellHeight) {
        m_cellWidth = newCellWidth;
        m_cellHeight = newCellHeight;
    }
    const int columns = qBound(1, (width() - 2 * m_padding) / m_cellWidth, 500);
    const int rows = qBound(1, (height() - 2 * m_padding) / m_cellHeight, 200);
    const bool changed = columns != m_columns || rows != m_rows;
    m_columns = columns;
    m_rows = rows;
    m_model.resize(columns, rows);
    if (changed)
        emit cellGeometryChanged(columns, rows);
}

QColor TerminalWidget::resolveColor(const TerminalColor &color, bool foreground) const
{
    return m_colorScheme.resolve(color, foreground);
}

void TerminalWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    if (!m_autoScroll && !m_pausedFrame.isNull()) {
        painter.drawImage(rect(), m_pausedFrame);
        return;
    }
    paintTerminalContents(painter);
}

void TerminalWidget::paintTerminalContents(QPainter &painter)
{
    const QColor defaultBackground = m_colorScheme.defaultBackground;
    painter.fillRect(rect(), defaultBackground);
    painter.setFont(font());
    QFont styledFonts[8];
    for (int flags = 0; flags < 8; ++flags) {
        styledFonts[flags] = font();
        styledFonts[flags].setBold(flags & 1);
        styledFonts[flags].setItalic(flags & 2);
        styledFonts[flags].setUnderline(flags & 4);
    }
    for (int row = 0; row < m_model.rows(); ++row) {
        for (int column = 0; column < m_model.columns(); ++column) {
            const TerminalCell cell = m_model.displayCell(column, row);
            if (cell.width == 0)
                continue;
            QColor foreground = resolveColor(cell.rendition.foreground, true);
            QColor background = resolveColor(cell.rendition.background, false);
            if (cell.rendition.inverse)
                std::swap(foreground, background);
            if (selectionOverlaps(row, column, cell.width)) {
                foreground = palette().color(QPalette::HighlightedText);
                background = palette().color(QPalette::Highlight);
            }
            const int x = m_padding + column * m_cellWidth;
            const int y = m_padding + row * m_cellHeight;
            const int cellWidth = m_cellWidth * (cell.width == 2 ? 2 : 1);
            painter.fillRect(QRect(x, y, cellWidth, m_cellHeight), background);
            const int styleFlags = (cell.rendition.bold ? 1 : 0)
                | (cell.rendition.italic ? 2 : 0) | (cell.rendition.underline ? 4 : 0);
            painter.setFont(styledFonts[styleFlags]);
            painter.setPen(foreground);
            painter.drawText(QRect(x, y, cellWidth, m_cellHeight),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             cell.text.isEmpty() ? QStringLiteral(" ") : cell.text);
        }
    }
    if (m_model.cursorVisible() && m_model.historyOffset() == 0) {
        const int x = m_padding + m_model.cursorColumn() * m_cellWidth;
        const int y = m_padding + m_model.cursorRow() * m_cellHeight;
        painter.setPen(palette().color(QPalette::Highlight));
        painter.drawRect(QRect(x, y, m_cellWidth - 1, m_cellHeight - 1));
    }
}

void TerminalWidget::clearSelection()
{
    m_selectionAnchor = -1;
    m_selectionEnd = -1;
    m_selecting = false;
    m_hasSelection = false;
    m_findRow = -1;
    m_findColumn = -1;
}

bool TerminalWidget::findText(const QString &query, bool backwards)
{
    clearSelection();
    m_findQuery = query;
    if (query.trimmed().isEmpty() || query.size() > 256 || query.contains(QLatin1Char('\n'))
        || query.contains(QLatin1Char('\r'))) {
        m_findQuery.clear();
        update();
        return false;
    }
    return findNext(backwards);
}

bool TerminalWidget::findNext(bool backwards)
{
    if (!m_autoScroll || m_findQuery.isEmpty()) return false;
    struct Match { int row = -1; int first = -1; int last = -1; };
    Match nearest, wrapped;
    const auto earlier = [](const Match &a, const Match &b) {
        return a.row < b.row || (a.row == b.row && a.first < b.first);
    };
    const Match current{m_findRow, m_findColumn, m_findColumn};
    for (int row = 0; row < m_model.searchableRows(); ++row) {
        QString text;
        QVector<int> columns;
        const int storedColumns = m_model.searchableStoredColumns(row);
        int searchableColumns = storedColumns;
        // A non-whitespace query can start only within stored cells. A suffix
        // of query-length minus one covers any match in virtual padding.
        if (m_findQuery.endsWith(QLatin1Char(' ')))
            searchableColumns = qMin(m_columns, searchableColumns + m_findQuery.size() - 1);
        for (int col = 0; col < storedColumns; ++col) {
            const TerminalCell cell = m_model.searchableCell(col, row);
            if (cell.width == 0) continue;
            const QString value = cell.text.isEmpty() ? QStringLiteral(" ") : cell.text;
            text += value;
            for (int i = 0; i < value.size(); ++i) columns.append(col);
        }
        const int padding = searchableColumns - storedColumns;
        if (padding > 0) {
            text.append(QString(padding, QLatin1Char(' ')));
            columns.reserve(columns.size() + padding);
            for (int col = storedColumns; col < searchableColumns; ++col)
                columns.append(col);
        }
        int position = 0;
        while ((position = text.indexOf(m_findQuery, position, Qt::CaseInsensitive)) >= 0) {
            Match candidate{row, columns.at(position), columns.at(position + m_findQuery.size() - 1)};
            // With no current match all candidates are eligible; choosing
            // the maximum for backwards starts from the newest match.
            const bool after = m_findRow < 0 ? true
                : (backwards ? earlier(candidate, current) : earlier(current, candidate));
            Match &target = after ? nearest : wrapped;
            if (target.row < 0 || (backwards ? earlier(target, candidate) : earlier(candidate, target)))
                target = candidate;
            ++position;
        }
    }
    const Match match = nearest.row >= 0 ? nearest : wrapped;
    if (match.row < 0) {
        clearSelection();
        update();
        return false;
    }
    const int visibleRow = m_model.revealSearchRow(match.row);
    clearSelection();
    m_selectionAnchor = visibleRow * m_columns + match.first;
    m_selectionEnd = visibleRow * m_columns + match.last;
    m_hasSelection = true;
    m_findRow = match.row;
    m_findColumn = match.first;
    update();
    return true;
}

int TerminalWidget::cellAtPosition(const QPoint &position) const
{
    const int column = qBound(0, (position.x() - m_padding) / m_cellWidth, m_columns - 1);
    const int row = qBound(0, (position.y() - m_padding) / m_cellHeight, m_rows - 1);
    return row * m_columns + column;
}

bool TerminalWidget::selectionOverlaps(int row, int column, int width) const
{
    if (!m_hasSelection)
        return false;
    const int first = qMin(m_selectionAnchor, m_selectionEnd);
    const int last = qMax(m_selectionAnchor, m_selectionEnd);
    const int start = row * m_columns + column;
    return start <= last && start + qMax(1, width) - 1 >= first;
}

QString TerminalWidget::selectedText() const
{
    if (!m_hasSelection)
        return {};
    const int first = qMin(m_selectionAnchor, m_selectionEnd);
    const int last = qMax(m_selectionAnchor, m_selectionEnd);
    QString result;
    for (int row = first / m_columns; row <= last / m_columns; ++row) {
        if (row != first / m_columns)
            result += QLatin1Char('\n');
        int start = row == first / m_columns ? first % m_columns : 0;
        const int end = row == last / m_columns ? last % m_columns : m_columns - 1;
        if (start > 0 && m_model.displayCell(start, row).width == 0)
            --start;
        for (int column = start; column <= end; ++column) {
            const TerminalCell cell = m_model.displayCell(column, row);
            if (cell.width != 0)
                result += cell.text.isEmpty() ? QStringLiteral(" ") : cell.text;
        }
    }
    return result;
}

void TerminalWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && (event->modifiers() & Qt::AltModifier)) {
        // Alt+left remains a local selection gesture even while mouse reporting is active.
        if (!m_autoScroll) {
            event->ignore();
            return;
        }
    } else if (sendMouseReport(event->button(), event->modifiers(), event->pos(), false)) {
        event->accept();
        return;
    } else if (event->button() == Qt::MiddleButton && m_middleClickPasteEnabled && m_inputActive) {
        const QString clipboardText = QApplication::clipboard()->text();
        if (TerminalMiddleClickPaste::shouldRequest(m_middleClickPasteEnabled, m_inputActive,
                                                    false, clipboardText.isEmpty()))
            emit middleClickPasteRequested(clipboardText);
        event->accept();
        return;
    } else if (event->button() == Qt::RightButton && m_rightClickPasteEnabled && m_inputActive) {
        const QString clipboardText = QApplication::clipboard()->text();
        if (TerminalRightClickPaste::shouldRequest(m_rightClickPasteEnabled, m_inputActive,
                                                   false, clipboardText.isEmpty()))
            emit rightClickPasteRequested(clipboardText);
        event->accept();
        return;
    } else if (event->button() != Qt::LeftButton || !m_autoScroll) {
        event->ignore();
        return;
    }
    clearSelection();
    m_selectionAnchor = m_selectionEnd = cellAtPosition(event->pos());
    m_selectionPressPosition = event->pos();
    m_selecting = true;
    update();
    event->accept();
}

void TerminalWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_selecting || !(event->buttons() & Qt::LeftButton)) {
        event->ignore();
        return;
    }
    m_selectionEnd = cellAtPosition(event->pos());
    if ((event->pos() - m_selectionPressPosition).manhattanLength() >= QApplication::startDragDistance())
        m_hasSelection = true;
    update();
    event->accept();
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (!(event->button() == Qt::LeftButton && m_selecting)
        && sendMouseReport(event->button(), event->modifiers(), event->pos(), true)) {
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton || !m_selecting) {
        event->ignore();
        return;
    }
    m_selectionEnd = cellAtPosition(event->pos());
    if ((event->pos() - m_selectionPressPosition).manhattanLength() >= QApplication::startDragDistance())
        m_hasSelection = true;
    m_selecting = false;
    update();
    event->accept();
}

bool TerminalWidget::sendMouseReport(Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                                    const QPoint &position, bool release)
{
    if (!m_model.sgrMouseReporting())
        return false;
    int code = -1;
    switch (button) {
    case Qt::LeftButton: code = 0; break;
    case Qt::MiddleButton: code = 1; break;
    case Qt::RightButton: code = 2; break;
    default: return false;
    }
    sendSgrMouseReport(code, modifiers, position, release);
    return true;
}

void TerminalWidget::sendSgrMouseReport(int code, Qt::KeyboardModifiers modifiers,
                                        const QPoint &position, bool release)
{
    if (modifiers & Qt::ShiftModifier) code += 4;
    if (modifiers & Qt::AltModifier) code += 8;
    if (modifiers & Qt::ControlModifier) code += 16;
    const int cell = cellAtPosition(position);
    const int column = cell % m_columns + 1;
    const int row = cell / m_columns + 1;
    const QByteArray report = QByteArrayLiteral("\x1b[<") + QByteArray::number(code) + ';'
        + QByteArray::number(column) + ';' + QByteArray::number(row)
        + (release ? 'm' : 'M');
    sendKeyBytes(report);
}

void TerminalWidget::wheelEvent(QWheelEvent *event)
{
    if (m_model.sgrMouseReporting()) {
        int notches = 0;
        int direction = 0;
        if (event->pixelDelta().y() != 0) {
            m_wheelAngleRemainder = 0;
            m_wheelPixelRemainder += event->pixelDelta().y();
            notches = m_wheelPixelRemainder / m_cellHeight;
            m_wheelPixelRemainder %= m_cellHeight;
            direction = event->pixelDelta().y() > 0 ? 1 : -1;
        } else {
            m_wheelPixelRemainder = 0;
            m_wheelAngleRemainder += event->angleDelta().y();
            notches = m_wheelAngleRemainder / 120;
            m_wheelAngleRemainder %= 120;
            direction = event->angleDelta().y() > 0 ? 1 : -1;
        }
        const int code = direction > 0 ? 64 : 65;
        for (int i = 0; i < qAbs(notches); ++i)
            sendSgrMouseReport(code, event->modifiers(), event->position().toPoint(), false);
        event->accept();
        return;
    }
    if (!m_autoScroll || m_model.alternateScreen()) {
        m_wheelAngleRemainder = 0;
        m_wheelPixelRemainder = 0;
        event->ignore();
        return;
    }
    int lines = 0;
    if (event->pixelDelta().y() != 0) {
        m_wheelAngleRemainder = 0;
        m_wheelPixelRemainder += event->pixelDelta().y();
        lines = m_wheelPixelRemainder / m_cellHeight;
        m_wheelPixelRemainder %= m_cellHeight;
    } else {
        m_wheelPixelRemainder = 0;
        m_wheelAngleRemainder += event->angleDelta().y();
        lines = (m_wheelAngleRemainder / 120) * 3;
        m_wheelAngleRemainder %= 120;
    }
    if (lines != 0) {
        clearSelection();
        m_model.scrollHistory(lines);
        update();
    }
    event->accept();
}

void TerminalWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    clearSelection();
    resizeModelToViewport();
    update();
}

void TerminalWidget::sendKeyBytes(const QByteArray &bytes)
{
    if (m_inputActive && !bytes.isEmpty())
        emit sendRequested(bytes);
}

void TerminalWidget::sendPasteText(const QString &text)
{
    const QByteArray utf8 = text.toUtf8();
    QByteArray normalized;
    normalized.reserve(utf8.size());
    for (int i = 0; i < utf8.size(); ++i) {
        const char byte = utf8.at(i);
        if (byte == '\r') {
            normalized.append('\r');
            if (i + 1 < utf8.size() && utf8.at(i + 1) == '\n')
                ++i;
        } else if (byte == '\n') {
            normalized.append('\r');
        } else {
            normalized.append(byte);
        }
    }
    if (m_model.bracketedPaste())
        normalized.prepend(QByteArray("\x1b[200~", 6)).append(QByteArray("\x1b[201~", 6));
    sendKeyBytes(normalized);
}

void TerminalWidget::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
        && (event->key() == Qt::Key_F || event->key() == Qt::Key_G || event->key() == Qt::Key_H)) {
        bool found = false;
        if (event->key() == Qt::Key_F) {
            if (!m_autoScroll) {
                QToolTip::showText(mapToGlobal(rect().center()), tr("Resume display before searching."), this);
                event->accept();
                return;
            }
            bool accepted = false;
            const QString query = QInputDialog::getText(this, tr("Find in terminal"), tr("Text (up to 256 UTF-16 code units):"),
                                                       QLineEdit::Normal, m_findQuery, &accepted);
            if (!accepted) { event->accept(); return; }
            found = findText(query);
        } else {
            found = findNext(event->key() == Qt::Key_H);
        }
        if (!found)
            QToolTip::showText(mapToGlobal(rect().center()), tr("No match or invalid search text."), this);
        event->accept();
        return;
    }
    if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && event->key() == Qt::Key_C) {
        if (m_hasSelection)
            QApplication::clipboard()->setText(selectedText());
        event->accept();
        return;
    }
    if (modifiers & Qt::KeypadModifier) {
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        sendPasteText(QApplication::clipboard()->text());
        event->accept();
        return;
    }
    if (modifiers == Qt::ControlModifier && event->key() >= Qt::Key_A && event->key() <= Qt::Key_Z) {
        sendKeyBytes(QByteArray(1, static_cast<char>(event->key() - Qt::Key_A + 1)));
        event->accept();
        return;
    }
    if (modifiers == Qt::ControlModifier && event->key() == Qt::Key_Space) {
        sendKeyBytes(QByteArray(1, '\0'));
        event->accept();
        return;
    }
    const Qt::KeyboardModifiers controlAtModifiers = Qt::ControlModifier | Qt::ShiftModifier;
    if ((modifiers == Qt::ControlModifier || modifiers == controlAtModifiers)
        && (event->key() == Qt::Key_At || event->text() == QStringLiteral("@"))) {
        sendKeyBytes(QByteArray(1, '\0'));
        event->accept();
        return;
    }

    const bool altOnly = (modifiers & Qt::AltModifier)
        && !(modifiers & (Qt::ControlModifier | Qt::MetaModifier | Qt::KeypadModifier));
    if (altOnly && !event->text().isEmpty()) {
        sendKeyBytes(event->text().toUtf8());
        event->accept();
        return;
    }

    const bool noModifiers = !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier | Qt::KeypadModifier));
    if (!noModifiers && !(modifiers == Qt::ShiftModifier)) {
        event->accept();
        return;
    }

    QByteArray bytes;
    switch (event->key()) {
    case Qt::Key_Return: case Qt::Key_Enter: bytes = QByteArray(1, '\r'); break;
    case Qt::Key_Backspace: bytes = QByteArray(1, '\x7f'); break;
    case Qt::Key_Tab: bytes = QByteArray(1, '\t'); break;
    case Qt::Key_Escape: bytes = QByteArray(1, '\x1b'); break;
    case Qt::Key_Up: bytes = m_model.applicationCursorKeys() ? "\x1bOA" : "\x1b[A"; break;
    case Qt::Key_Down: bytes = m_model.applicationCursorKeys() ? "\x1bOB" : "\x1b[B"; break;
    case Qt::Key_Right: bytes = m_model.applicationCursorKeys() ? "\x1bOC" : "\x1b[C"; break;
    case Qt::Key_Left: bytes = m_model.applicationCursorKeys() ? "\x1bOD" : "\x1b[D"; break;
    case Qt::Key_Home: bytes = "\x1b[H"; break;
    case Qt::Key_End: bytes = "\x1b[F"; break;
    case Qt::Key_Insert: bytes = "\x1b[2~"; break;
    case Qt::Key_Delete: bytes = "\x1b[3~"; break;
    case Qt::Key_PageUp: bytes = "\x1b[5~"; break;
    case Qt::Key_PageDown: bytes = "\x1b[6~"; break;
    default: break;
    }
    if (event->key() >= Qt::Key_F1 && event->key() <= Qt::Key_F4)
        bytes = QByteArray("\x1bO") + static_cast<char>('P' + event->key() - Qt::Key_F1);
    else if (event->key() >= Qt::Key_F5 && event->key() <= Qt::Key_F12) {
        static const int functionNumbers[] = {15, 17, 18, 19, 20, 21, 23, 24};
        bytes = QByteArray("\x1b[") + QByteArray::number(functionNumbers[event->key() - Qt::Key_F5]) + '~';
    }
    if ((modifiers & Qt::ShiftModifier) && !bytes.isEmpty()) {
        event->accept();
        return;
    }
    if (bytes.isEmpty() && !event->text().isEmpty()) {
        const QVector<uint> scalars = event->text().toUcs4();
        if (!scalars.isEmpty() && scalars.first() >= 0x20 && scalars.first() != 0x7f)
            bytes = event->text().toUtf8();
    }
    sendKeyBytes(bytes);
    event->accept();
}

void TerminalWidget::inputMethodEvent(QInputMethodEvent *event)
{
    if (!event->commitString().isEmpty())
        sendKeyBytes(event->commitString().toUtf8());
    event->accept();
}
