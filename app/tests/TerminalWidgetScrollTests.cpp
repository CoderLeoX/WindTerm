#include "../TerminalWidget.h"

#include <QApplication>
#include <QImage>
#include <QWheelEvent>
#include <cstdio>

static void wheel(TerminalWidget &widget, int pixel, int angle)
{
    QWheelEvent event(QPointF(10, 10), QPointF(10, 10), QPoint(0, pixel), QPoint(0, angle),
                      Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(&widget, &event);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    TerminalWidget widget(budget);
    widget.resize(160, 64);
    widget.show();
    app.processEvents();
    for (int i = 0; i < 100; ++i)
        widget.feedBytes(QByteArray::number(i) + "\r\n");
    const QImage live = widget.grab().toImage();
    wheel(widget, 0, 60);
    if (widget.historyOffset() != 0) return 1;
    wheel(widget, 0, 60);
    if (widget.historyOffset() != 3) return 2;
    const QImage historical = widget.grab().toImage();
    if (historical == live) return 14;
    widget.feedBytes("new output\r\nmore output\r\n");
    if (widget.grab().toImage() != historical) return 10;
    widget.feedBytes("\x1b[?1049hALT");
    if (widget.grab().toImage() == historical) return 11;
    widget.feedBytes("\x1b[?1049l");
    if (widget.grab().toImage() != historical) return 12;
    widget.resize(200, 64);
    app.processEvents();
    if (widget.grab().toImage().copy(0, 0, 160, 64) != historical) return 13;
    const int before = widget.historyOffset();
    wheel(widget, 1, 0);
    if (widget.historyOffset() != before) return 3;
    for (int i = 0; i < 100 && widget.historyOffset() == before; ++i)
        wheel(widget, 1, 0);
    if (widget.historyOffset() <= before) return 4;
    wheel(widget, 0, -12000);
    if (widget.historyOffset() != 0) return 5;
    wheel(widget, 0, 60);
    widget.feedBytes("\x1b[?1049h\x1b[?1049l");
    wheel(widget, 0, 60);
    if (widget.historyOffset() != 0) return 6;
    widget.feedBytes("\x1b[?1049h");
    wheel(widget, 0, 120);
    if (widget.historyOffset() != 0) return 7;
    widget.feedBytes("\x1b[?1049l");
    wheel(widget, 0, 60);
    if (!widget.setAutoScrollEnabled(false) || !widget.setAutoScrollEnabled(true)) return 8;
    wheel(widget, 0, 60);
    if (widget.historyOffset() != 0) return 9;
    std::puts("terminal wheel vectors passed");
    return 0;
}
