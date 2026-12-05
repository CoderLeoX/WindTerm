#pragma once

#include "TerminalModel.h"
#include "TerminalParser.h"

#include <QImage>
#include <QWidget>

class QKeyEvent;
class QPaintEvent;
class QResizeEvent;

class TerminalWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    QSize sizeHint() const override;
    void feedBytes(const QByteArray &bytes);
    void finishInput();
    void resetSession();
    void clearScreen();
    void setAutoScrollEnabled(bool enabled);
    int cellColumns() const { return m_columns; }
    int cellRows() const { return m_rows; }
    const TerminalParser::Counters &parserCounters() const { return m_parser.counters(); }
    quint64 discardedCombiningMarks() const { return m_model.discardedCombiningMarks(); }

signals:
    void sendRequested(const QByteArray &bytes);
    void parserCountersChanged();
    void cellGeometryChanged(int columns, int rows);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;

private:
    void resizeModelToViewport();
    void sendKeyBytes(const QByteArray &bytes);
    void sendPasteText(const QString &text);
    QColor resolveColor(const TerminalColor &color, bool foreground) const;

    TerminalModel m_model;
    TerminalParser m_parser;
    QImage m_pausedFrame;
    bool m_autoScroll = true;
    int m_cellWidth = 8;
    int m_cellHeight = 16;
    int m_columns = 80;
    int m_rows = 24;
    int m_padding = 8;
};
