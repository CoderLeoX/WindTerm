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

static void mouse(TerminalWidget &widget, QEvent::Type type, QPoint position,
                  Qt::MouseButton button, Qt::MouseButtons buttons,
                  Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QMouseEvent event(type, position, button, buttons, modifiers);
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
    widget.feedBytes("\x1b[?1006h");
    mouse(widget, QEvent::MouseButtonPress, point(2, 1), Qt::LeftButton, Qt::LeftButton);
    expect(sent.isEmpty(), "1006 alone does not enable mouse tracking");
    widget.feedBytes("\x1b[?1006l\x1b[?1000h");
    mouse(widget, QEvent::MouseButtonPress, point(2, 1), Qt::LeftButton, Qt::LeftButton);
    expect(sent.isEmpty(), "1000 alone does not send unsupported legacy encoding");
    widget.feedBytes("\x1b[?1006h");
    mouse(widget, QEvent::MouseButtonPress, point(2, 1), Qt::LeftButton, Qt::LeftButton);
    expect(sent == QByteArray("\x1b[<0;3;2M"), "SGR left press uses one-based cell coordinates");
    mouse(widget, QEvent::MouseButtonRelease, point(2, 1), Qt::LeftButton, Qt::NoButton);
    expect(sent == QByteArray("\x1b[<0;3;2M\x1b[<0;3;2m"), "SGR release uses lowercase m and released button");
    mouse(widget, QEvent::MouseButtonPress, point(3, 0), Qt::MiddleButton, Qt::MiddleButton,
          Qt::ShiftModifier | Qt::ControlModifier);
    mouse(widget, QEvent::MouseButtonRelease, point(3, 0), Qt::MiddleButton, Qt::NoButton,
          Qt::ShiftModifier | Qt::ControlModifier);
    expect(sent.endsWith("\x1b[<21;4;1M\x1b[<21;4;1m"),
           "SGR modifier bits are added to middle press and release");
    mouse(widget, QEvent::MouseButtonPress, point(0, 0), Qt::RightButton, Qt::RightButton,
          Qt::AltModifier);
    mouse(widget, QEvent::MouseButtonRelease, point(-100, -100), Qt::RightButton, Qt::NoButton,
          Qt::AltModifier);
    expect(sent.endsWith("\x1b[<10;1;1M\x1b[<10;1;1m"),
           "right button Alt modifier and clamped coordinates are encoded");
    const QByteArray beforeAltLeft = sent;
    widget.feedBytes("ALT");
    mouse(widget, QEvent::MouseButtonPress, point(0, 0), Qt::LeftButton, Qt::LeftButton,
          Qt::AltModifier);
    mouse(widget, QEvent::MouseMove, point(2, 0), Qt::NoButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseButtonRelease, point(2, 0), Qt::LeftButton, Qt::NoButton);
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(sent == beforeAltLeft && QApplication::clipboard()->text() == QStringLiteral("ALT"),
           "Alt+left remains local selection through release after Alt is lifted");
    widget.feedBytes("\x1b[?1000l");
    const QByteArray beforeDisabled = sent;
    mouse(widget, QEvent::MouseButtonPress, point(1, 1), Qt::RightButton, Qt::RightButton);
    expect(sent == beforeDisabled, "disabling 1000 stops SGR mouse reports");
    widget.feedBytes("\x1b[?1000h\x1b[?1006h");
    widget.feedBytes("\x1b" "c");
    const QByteArray beforeRis = sent;
    mouse(widget, QEvent::MouseButtonPress, point(1, 1), Qt::RightButton, Qt::RightButton);
    expect(sent == beforeRis, "RIS resets mouse reporting modes");
    TerminalWidget isolated(budget);
    QByteArray isolatedSent;
    QObject::connect(&isolated, &TerminalWidget::sendRequested,
                     [&](const QByteArray &bytes) { isolatedSent += bytes; });
    isolated.feedBytes("\x1b[?1000h\x1b[?1006h");
    mouse(isolated, QEvent::MouseButtonPress, point(0, 0), Qt::RightButton, Qt::RightButton);
    expect(sent == beforeRis && isolatedSent == "\x1b[<2;1;1M",
           "mouse mode state is isolated per TerminalWidget");
    sent.clear();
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
    widget.feedBytes("\x1b[?1000h\x1b[?1006h");
    const QByteArray beforeWheel = sent;
    const auto sendWheel = [&](QPoint pixelDelta, QPoint angleDelta) {
        QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), pixelDelta, angleDelta,
                          Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(&widget, &wheel);
    };
    sendWheel({}, QPoint(0, 60));
    expect(sent == beforeWheel, "fractional wheel angle is accumulated without early report");
    sendWheel({}, QPoint(0, 60));
    expect(sent == beforeWheel + "\x1b[<64;1;1M",
           "one full positive wheel notch reports SGR button 64 without scrolling history");
    sendWheel({}, QPoint(0, -120));
    expect(sent.endsWith("\x1b[<65;1;1M") && widget.historyOffset() == 0,
           "negative wheel notch reports SGR button 65 without scrolling history");
    widget.feedBytes("\x1b[?1049h");
    sendWheel({}, QPoint(0, 120));
    expect(sent.endsWith("\x1b[<64;1;1M") && widget.historyOffset() == 0,
           "wheel reporting remains active on alternate screen");
    const int beforeHorizontal = sent.size();
    sendWheel({}, QPoint(120, 0));
    expect(sent.size() == beforeHorizontal, "horizontal wheel is ignored");
    const int pixelNotch = ch;
    sendWheel(QPoint(0, pixelNotch - 1), {});
    const int afterFractionalPixel = sent.size();
    sendWheel(QPoint(0, 1), {});
    expect(sent.size() == afterFractionalPixel + QByteArrayLiteral("\x1b[<64;1;1M").size()
           && sent.endsWith("\x1b[<64;1;1M"),
           "pixel wheel reports once per cell-height threshold");
    const int beforeCancellation = sent.size();
    sendWheel({}, QPoint(0, 60));
    sendWheel({}, QPoint(0, -60));
    expect(sent.size() == beforeCancellation,
           "opposite fractional angle deltas cancel without a wheel report");
    sendWheel({}, QPoint(0, 60));
    sendWheel(QPoint(0, pixelNotch - 1), {});
    expect(sent.size() == beforeCancellation,
           "switching from angle to pixel input discards the angle remainder");
    sendWheel(QPoint(0, 1), {});
    expect(sent.size() == beforeCancellation + QByteArrayLiteral("\x1b[<64;1;1M").size(),
           "pixel remainder completes independently after angle-to-pixel switch");
    const int beforePixelToAngle = sent.size();
    sendWheel(QPoint(0, pixelNotch - 1), {});
    sendWheel({}, QPoint(0, 60));
    expect(sent.size() == beforePixelToAngle,
           "switching from pixel to angle input discards the pixel remainder");
    sendWheel({}, QPoint(0, 60));
    expect(sent.size() == beforePixelToAngle + QByteArrayLiteral("\x1b[<64;1;1M").size(),
           "angle remainder completes independently after pixel-to-angle switch");
    widget.feedBytes("\x1b[?1000l\x1b[?1006l");
    widget.feedBytes("\x1b[?1049l");
    drag(widget, point(0, 0), point(2, 0));
    key(widget, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    expect(QApplication::clipboard()->text() == QStringLiteral("row"), "history row selectable");
    sendWheel({}, QPoint(0, 120));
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
