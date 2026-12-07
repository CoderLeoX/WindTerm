#include "../TerminalWidget.h"
#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QInputDialog>
#include <QTimer>
#include <QElapsedTimer>
#include <QWheelEvent>
#include <cstdio>

static int failures = 0;
static void expect(bool condition, const char *name)
{
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", name); ++failures; }
}
static QString copy(TerminalWidget &widget)
{
    QApplication::clipboard()->clear();
    QKeyEvent event(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    QApplication::sendEvent(&widget, &event);
    return QApplication::clipboard()->text();
}
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    TerminalWidget widget(std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>());
    QFontMetrics metrics(widget.font());
    widget.resize(16 + 8 * metrics.horizontalAdvance(QLatin1Char('M')), 16 + 3 * metrics.height());
    widget.show();
    app.processEvents();
    widget.feedBytes("Foo foo\r\nbar\r\nbaz\r\nfoo");
    QTimer::singleShot(0, [&widget] {
        auto *dialog = widget.findChild<QInputDialog *>();
        if (dialog) { dialog->setTextValue("FOO"); dialog->accept(); }
    });
    QTimer::singleShot(2000, [&widget] {
        auto *dialog = widget.findChild<QInputDialog *>();
        if (dialog && dialog->isVisible()) dialog->reject();
    });
    QKeyEvent findKey(QEvent::KeyPress, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    QApplication::sendEvent(&widget, &findKey);
    expect(copy(widget) == "Foo" && widget.historyOffset() > 0,
           "find shortcut and dialog find case insensitive historical match");
    expect(widget.findNext() && copy(widget) == "foo" && widget.historyOffset() > 0,
           "next match finds second occurrence on same historical line");
    expect(widget.findNext() && copy(widget) == "foo" && widget.historyOffset() == 0,
           "next match reveals live viewport");
    expect(widget.findNext() && copy(widget) == "Foo", "forward search wraps");
    expect(widget.findNext(true) && copy(widget) == "foo" && widget.historyOffset() == 0,
           "backward search wraps");
    QByteArray sent;
    QObject::connect(&widget, &TerminalWidget::sendRequested,
                     [&](const QByteArray &bytes) { sent += bytes; });
    QKeyEvent nextKey(QEvent::KeyPress, Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
    QApplication::sendEvent(&widget, &nextKey);
    expect(copy(widget) == "Foo" && sent.isEmpty(), "next shortcut wraps without sending to transport");
    QKeyEvent f3(QEvent::KeyPress, Qt::Key_F3, Qt::NoModifier);
    QApplication::sendEvent(&widget, &f3);
    expect(sent == QByteArray("\x1bOR", 3), "F3 remains forwarded to transport");
    expect(!widget.findText("missing"), "absent query reports no match");
    expect(!widget.findText(QString(257, QLatin1Char('x'))), "query length is bounded");
    expect(!widget.findText("   "), "whitespace-only query rejected");
    expect(!widget.findText("bar\nbaz"), "search does not span lines");
    widget.resetSession();
    widget.feedBytes("one\r\ntwo\r\none\r\ntwo\r\none");
    expect(widget.findText("one") && widget.historyOffset() > 0, "first one is historical");
    widget.feedBytes("!");
    expect(widget.findNext(true) && copy(widget) == "one" && widget.historyOffset() == 0,
           "backward search after output restarts at newest match");
    QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(&widget, &wheel);
    expect(widget.historyOffset() > 0, "wheel moves into history");
    expect(widget.findNext(true) && copy(widget) == "one" && widget.historyOffset() == 0,
           "backward search after manual scroll restarts at newest match");
    widget.feedBytes("\x1b[?1049hALT");
    expect(!widget.findText("foo"), "alternate screen excludes main history");
    expect(widget.findText("alt") && copy(widget) == "ALT", "alternate screen content found");
    widget.feedBytes("\x1b[?1049l");
    expect(widget.findText("one") && copy(widget) == "one", "main history restored after alternate screen");
    widget.resetSession();
    widget.feedBytes(QByteArray::fromHex("41e4b8ad65cc8142"));
    expect(widget.findText(QString::fromUtf8("中e\xcc\x81"))
           && copy(widget) == QString::fromUtf8("中e\xcc\x81"),
           "wide and combining characters preserve match selection");
    widget.resetSession();
    widget.feedBytes(QString::fromUtf8("Ärger").toUtf8());
    expect(widget.findText(QString::fromUtf8("ärGER")) && copy(widget) == QString::fromUtf8("Ärger"),
           "non-ASCII case-insensitive match retains original text");
    widget.resetSession();
    widget.feedBytes("1234567x\r\na\r\nb\r\nc");
    widget.resize(16 + 10 * metrics.horizontalAdvance(QLatin1Char('M')), widget.height());
    app.processEvents();
    expect(widget.findText("x ") && copy(widget) == "x ", "search includes virtual padding after stored row");
    widget.resize(16 + 8 * metrics.horizontalAdvance(QLatin1Char('M')), widget.height());
    app.processEvents();
    widget.resetSession();
    for (int i = 0; i < 10020; ++i) widget.feedBytes("x\r\n");
    widget.resize(16 + 500 * metrics.horizontalAdvance(QLatin1Char('M')), widget.height());
    app.processEvents();
    QElapsedTimer timer;
    timer.start();
    expect(!widget.findText("not-present"), "bounded history scan rejects missing query");
    const qint64 elapsed = timer.elapsed();
    std::fprintf(stderr, "MAX_HISTORY_SEARCH_MS=%lld\n", static_cast<long long>(elapsed));
    timer.restart();
    expect(widget.findText(QStringLiteral("x") + QString(255, QLatin1Char(' '))),
           "long trailing-space query finds padded history");
    std::fprintf(stderr, "MAX_HISTORY_PADDED_QUERY_MS=%lld\n", static_cast<long long>(timer.elapsed()));
    widget.resetSession();
    expect(!widget.findNext(), "new session clears prior query");
    return failures ? 1 : 0;
}
