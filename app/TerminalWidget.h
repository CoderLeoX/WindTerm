#pragma once

#include "TerminalModel.h"
#include "TerminalParser.h"
#include "TerminalColorScheme.h"
#include "SessionWorkspacePolicy.h"

#include <QImage>
#include <QWidget>
#include <memory>

class QKeyEvent;
class QPaintEvent;
class QPainter;
class QResizeEvent;
class QWheelEvent;
class QMouseEvent;

class TerminalWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit TerminalWidget(std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> frameBudget,
                            QWidget *parent = nullptr);
    ~TerminalWidget() override;
    QSize sizeHint() const override;
    void feedBytes(const QByteArray &bytes);
    void finishInput();
    void resetSession();
    void clearScreen();
    bool setAutoScrollEnabled(bool enabled);
    void setColorScheme(const TerminalColorScheme &scheme);
    QString colorSchemeId() const { return m_colorScheme.id; }
    void setInputActive(bool enabled) { m_inputActive = enabled; }
    void setMiddleClickPasteEnabled(bool enabled) { m_middleClickPasteEnabled = enabled; }
    void setRightClickPasteEnabled(bool enabled) { m_rightClickPasteEnabled = enabled; }
    void sendPasteText(const QString &text);
    int cellColumns() const { return m_columns; }
    int cellRows() const { return m_rows; }
    int historyOffset() const { return m_model.historyOffset(); }
    bool findText(const QString &query, bool backwards = false);
    bool findNext(bool backwards = false);
    const TerminalParser::Counters &parserCounters() const { return m_parser.counters(); }
    quint64 discardedCombiningMarks() const { return m_model.discardedCombiningMarks(); }

signals:
    void sendRequested(const QByteArray &bytes);
    void responseRequested(const QByteArray &bytes);
    void parserCountersChanged();
    void cellGeometryChanged(int columns, int rows);
    void middleClickPasteRequested(const QString &text);
    void rightClickPasteRequested(const QString &text);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;

private:
    void resizeModelToViewport();
    void sendKeyBytes(const QByteArray &bytes);
    QColor resolveColor(const TerminalColor &color, bool foreground) const;
    void paintTerminalContents(QPainter &painter);
    bool refreshPausedFrame();
    void releasePausedFrame();
    void clearSelection();
    int cellAtPosition(const QPoint &position) const;
    bool sendMouseReport(Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                         const QPoint &position, bool release);
    void sendSgrMouseReport(int code, Qt::KeyboardModifiers modifiers,
                            const QPoint &position, bool release);
    QString selectedText() const;
    bool selectionOverlaps(int row, int column, int width) const;

    TerminalModel m_model;
    TerminalParser m_parser;
    TerminalColorScheme m_colorScheme = TerminalColorScheme::defaultScheme();
    QImage m_pausedFrame;
    std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> m_frameBudget;
    qint64 m_reservedFrameBytes = 0;
    bool m_autoScroll = true;
    bool m_inputActive = true;
    bool m_middleClickPasteEnabled = false;
    bool m_rightClickPasteEnabled = false;
    int m_cellWidth = 8;
    int m_cellHeight = 16;
    int m_columns = 80;
    int m_rows = 24;
    int m_padding = 8;
    int m_wheelAngleRemainder = 0;
    int m_wheelPixelRemainder = 0;
    int m_selectionAnchor = -1;
    int m_selectionEnd = -1;
    QPoint m_selectionPressPosition;
    bool m_selecting = false;
    bool m_hasSelection = false;
    QString m_findQuery;
    int m_findRow = -1;
    int m_findColumn = -1;
};
