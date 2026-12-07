#include "../TerminalColorScheme.h"
#include "../TerminalColorSchemeController.h"
#include "../TerminalWidget.h"

#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <memory>

namespace {

int failures = 0;

void expect(bool condition, const char *message)
{
    if (!condition) {
        qCritical("FAIL: %s", message);
        ++failures;
    }
}

QImage render(TerminalWidget &widget)
{
    QImage image(widget.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    widget.render(&painter);
    painter.end();
    return image;
}

QColor renderedCellBackground(TerminalWidget &widget, int column = 0)
{
    const QImage image = render(widget);
    const int x = 8 + column * widget.fontMetrics().horizontalAdvance(QLatin1Char('M')) + 1;
    const int y = 8 + 1;
    return image.pixelColor(x, y);
}

void selectRange(TerminalWidget &widget, const QPoint &start, const QPoint &end)
{
    QMouseEvent down(QEvent::MouseButtonPress, start, Qt::LeftButton,
                     Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, end, Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, end, Qt::LeftButton,
                   Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&widget, &down);
    QApplication::sendEvent(&widget, &move);
    QApplication::sendEvent(&widget, &up);
}

void schemeVectors()
{
    expect(TerminalColorScheme::builtins().size() == 3, "three original built-in schemes exist");
    for (const TerminalColorScheme &scheme : TerminalColorScheme::builtins())
        expect(scheme.isValid(), "each built-in scheme contains valid defaults and 16 ANSI colors");
    const TerminalColorScheme &defaultScheme = TerminalColorScheme::defaultScheme();
    expect(defaultScheme.resolve(TerminalColor{}, true) == QColor("#000000"),
           "Default foreground is explicit black");
    expect(defaultScheme.resolve(TerminalColor{}, false) == QColor("#ffffff"),
           "Default background is explicit white");
    const int boundaries[] = {0, 7, 8, 15};
    for (int index : boundaries) {
        TerminalColor color;
        color.kind = TerminalColor::Indexed;
        color.index = index;
        expect(defaultScheme.resolve(color, true) == defaultScheme.ansi.at(index),
               "ANSI indices 0 through 15 resolve to the selected scheme palette");
    }
    const struct { int index; QColor expected; } indexed[] = {
        {16, QColor(0, 0, 0)}, {231, QColor(255, 255, 255)},
        {232, QColor(8, 8, 8)}, {255, QColor(238, 238, 238)}
    };
    for (const auto &entry : indexed) {
        TerminalColor color;
        color.kind = TerminalColor::Indexed;
        color.index = entry.index;
        expect(defaultScheme.resolve(color, true) == entry.expected,
               "xterm indexed colors 16, 231, 232, and 255 retain the existing cube/gray algorithm");
    }
    TerminalColor rgb;
    rgb.kind = TerminalColor::Rgb;
    rgb.red = 3; rgb.green = 127; rgb.blue = 249;
    expect(TerminalColorScheme::byId(QStringLiteral("midnight")).resolve(rgb, true)
               == QColor(3, 127, 249), "RGB values pass through unchanged");
    expect(TerminalColorScheme::byId(QStringLiteral("unknown")).id == defaultScheme.id,
           "unknown scheme IDs fall back to Default");
}

void settingsAndTabs(QApplication &app)
{
    Q_UNUSED(app);
    QTemporaryDir directory;
    expect(directory.isValid(), "temporary settings directory is available");
    QSettings settings(directory.filePath(QStringLiteral("colors.ini")), QSettings::IniFormat);
    settings.setValue(TerminalColorSchemeController::settingsKey(), QStringLiteral("not-a-scheme"));
    settings.sync();
    TerminalColorSchemeController controller(&settings);
    expect(controller.load() == QStringLiteral("default"), "unknown persisted scheme falls back to Default");

    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    TerminalWidget first(budget);
    TerminalWidget second(budget);
    TerminalWidget later(budget);
    controller.registerTerminal(&first);
    controller.registerTerminal(&second);
    expect(controller.setSchemeId(QStringLiteral("midnight")), "known scheme selection persists");
    expect(settings.value(TerminalColorSchemeController::settingsKey()).toString()
               == QStringLiteral("midnight"), "QSettings stores the validated scheme ID");
    expect(first.colorSchemeId() == QStringLiteral("midnight")
               && second.colorSchemeId() == QStringLiteral("midnight"),
           "scheme change synchronizes every registered existing terminal tab");
    controller.registerTerminal(&later);
    expect(later.colorSchemeId() == QStringLiteral("midnight"),
           "new terminal tabs inherit the current application scheme");
    expect(!controller.setSchemeId(QStringLiteral("unknown")), "unknown scheme cannot be selected");
    expect(first.colorSchemeId() == QStringLiteral("midnight"),
           "rejected unknown ID does not disturb the current tab scheme");
    TerminalColorSchemeController restarted(&settings);
    expect(restarted.load() == QStringLiteral("midnight"),
           "a new controller instance restores the persisted application scheme");
    TerminalWidget afterRestart(budget);
    restarted.registerTerminal(&afterRestart);
    expect(afterRestart.colorSchemeId() == QStringLiteral("midnight"),
           "a tab created after restart inherits the restored scheme");
}

void terminalRegistrationChurn()
{
    QTemporaryDir directory;
    QSettings settings(directory.filePath(QStringLiteral("churn.ini")), QSettings::IniFormat);
    TerminalColorSchemeController controller(&settings);
    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();

    for (int i = 0; i < 128; ++i) {
        auto *terminal = new TerminalWidget(budget);
        controller.registerTerminal(terminal);
        expect(controller.registeredTerminalCount() == 1,
               "registration registry contains the live terminal after each churn iteration");
        delete terminal;
        auto *replacement = new TerminalWidget(budget);
        controller.registerTerminal(replacement);
        expect(controller.registeredTerminalCount() == 1,
               "registering after destruction prunes stale entries without a scheme change");
        delete replacement;
    }
}

void widgetRendering()
{
    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    TerminalWidget widget(budget);
    widget.resize(520, 400);
    widget.show();
    QApplication::processEvents();
    widget.feedBytes("\x1b[41mX\x1b[0m");
    QApplication::processEvents();
    expect(renderedCellBackground(widget) == QColor("#cd3131"),
           "default scheme renders ANSI red background");
    widget.setColorScheme(TerminalColorScheme::byId(QStringLiteral("midnight")));
    QApplication::processEvents();
    expect(renderedCellBackground(widget) == QColor("#e06c75"),
           "scheme change redraws existing ANSI cells");

    widget.resetSession();
    widget.feedBytes("\x1b[7;31mX\x1b[0m");
    QApplication::processEvents();
    expect(renderedCellBackground(widget) == QColor("#e06c75"),
           "inverse rendering swaps the selected scheme foreground into the cell background");

    widget.resetSession();
    widget.feedBytes("find me");
    QApplication::processEvents();
    const QFontMetrics metrics(widget.font());
    const int cellWidth = metrics.horizontalAdvance(QLatin1Char('M'));
    selectRange(widget, QPoint(8 + cellWidth / 2, 8 + metrics.height() / 2),
                QPoint(8 + cellWidth * 2 + cellWidth / 2, 8 + metrics.height() / 2));
    const QColor highlight = widget.palette().color(QPalette::Highlight);
    expect(renderedCellBackground(widget) == highlight,
           "manual text selection continues to use the readable application highlight color");
    widget.setColorScheme(TerminalColorScheme::byId(QStringLiteral("paper")));
    QApplication::processEvents();
    expect(renderedCellBackground(widget) == highlight,
           "selection remains legible after changing the terminal scheme");
    widget.resetSession();
    widget.feedBytes("find me");
    QApplication::processEvents();
    expect(widget.findText(QStringLiteral("find")), "find overlay can be created for readability check");
    expect(renderedCellBackground(widget) == highlight,
           "find selection continues to use the readable application highlight color");

    widget.resetSession();
    widget.setColorScheme(TerminalColorScheme::byId(QStringLiteral("midnight")));
    widget.feedBytes("\x1b[41mX\x1b[0m");
    QApplication::processEvents();
    expect(widget.setAutoScrollEnabled(false), "paused frame can be captured before scheme change");
    const QColor before = renderedCellBackground(widget);
    widget.setColorScheme(TerminalColorScheme::byId(QStringLiteral("paper")));
    QApplication::processEvents();
    expect(before == QColor("#e06c75") && renderedCellBackground(widget) == QColor("#b3261e"),
           "changing scheme refreshes the paused-frame cache");
    const int cursorX = 8 + widget.fontMetrics().horizontalAdvance(QLatin1Char('M'));
    const QImage paused = render(widget);
    expect(paused.pixelColor(cursorX, 8) == widget.palette().color(QPalette::Highlight),
           "cursor remains visible with the new paused-frame scheme");
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    schemeVectors();
    settingsAndTabs(app);
    terminalRegistrationChurn();
    widgetRendering();
    return failures ? 1 : 0;
}
