#include "../TerminalWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <cstdio>

static int failures = 0;
static void expect(bool condition, const char *name)
{
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", name); ++failures; }
}

static void drag(TerminalWidget &widget, QPoint start, QPoint end)
{
    QMouseEvent down(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&widget, &down);
    QApplication::sendEvent(&widget, &move);
    QApplication::sendEvent(&widget, &up);
}

static void key(TerminalWidget &widget, int code, Qt::KeyboardModifiers modifiers)
{
    QKeyEvent event(QEvent::KeyPress, code, modifiers);
    QApplication::sendEvent(&widget, &event);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    TerminalWidget widget(budget);
    QFontMetrics metrics(widget.font());
    const int cw = metrics.horizontalAdvance(QLatin1Char('M'));
    const int ch = metrics.height();
    widget.resize(16 + 8 * cw, 16 + 3 * ch);
    widget.show();
    app.processEvents();
    const auto point = [cw, ch](int col, int row) {
        return QPoint(8 + col * cw + cw / 2, 8 + row * ch + ch / 2);
    };
    QByteArray sent;
    QObject::connect(&widget, &TerminalWidget::sendRequested,
                     [&](const QByteArray &bytes) { sent += bytes; });
    widget.feedBytes(QByteArray::fromHex("414243e4b8ad5a3132") + "\r\nline");
    const QImage unselected = widget.grab().toImage();
    drag(widget, point(1, 0), point(2, 1));
    expect(widget.grab().toImage() != unselected, "selection visibly highlighted");
    QApplication::clipboard()->setText(QStringLiteral("sentinel"));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QString::fromUtf8("BC中Z12\nlin"), "multirow selection copies wide character");
    expect(sent.isEmpty(), "copy sends no bytes to transport");
    key(widget, Qt::Key_C, Qt::ControlModifier);
    expect(sent == QByteArray(1, '\x03'), "Ctrl+C with selection still sends interrupt");
    drag(widget, point(4, 0), point(1, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QString::fromUtf8("BC中"), "reverse drag includes wide continuation once");
    widget.feedBytes("!");
    QApplication::clipboard()->setText(QStringLiteral("sentinel"));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("sentinel"), "output invalidates old selection");
    key(widget, Qt::Key_C, Qt::ControlModifier);
    expect(sent == QByteArray(2, '\x03'), "Ctrl+C without selection sends interrupt");
    widget.resetSession();
    widget.feedBytes(QByteArray::fromHex("65cc8142"));
    drag(widget, point(0, 0), point(1, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QString::fromUtf8("e\xcc\x81" "B"),
           "copy preserves combining mark attached to base cell");
    widget.resetSession();
    for (int i = 0; i < 20; ++i) widget.feedBytes("row\r\n");
    QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(&widget, &wheel);
    drag(widget, point(0, 0), point(2, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("row"), "history row selectable");
    QApplication::sendEvent(&widget, &wheel);
    QApplication::clipboard()->setText(QStringLiteral("sentinel"));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("sentinel"), "scroll invalidates selection");
    widget.feedBytes("\x1b[?1049hALT");
    drag(widget, point(0, 0), point(2, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("ALT"), "alternate screen selectable");
    widget.resize(widget.width() + cw, widget.height());
    app.processEvents();
    QApplication::clipboard()->setText(QStringLiteral("sentinel"));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("sentinel"), "resize invalidates selection");
    expect(widget.setAutoScrollEnabled(false), "pause snapshot enabled");
    drag(widget, point(0, 0), point(2, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("sentinel"), "paused snapshot does not select stale model");
    return failures ? 1 : 0;
}
