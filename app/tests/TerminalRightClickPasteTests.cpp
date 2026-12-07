#include "../TerminalMiddleClickPaste.h"
#include "../TerminalRightClickPaste.h"
#include "../TerminalWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>

namespace {

int failures = 0;

void expect(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

void mouse(TerminalWidget &widget, QEvent::Type type, Qt::MouseButton button,
           Qt::MouseButtons buttons)
{
    QMouseEvent event(type, QPoint(8, 8), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(&widget, &event);
}

void preferenceVectors()
{
    QTemporaryDir directory;
    expect(directory.isValid(), "temporary settings directory is available");
    QSettings settings(directory.filePath(QStringLiteral("input.ini")), QSettings::IniFormat);
    expect(!TerminalRightClickPaste::loadEnabled(settings), "right-click paste defaults to disabled");
    expect(TerminalRightClickPaste::saveEnabled(settings, true), "right-click preference persists successfully");
    QSettings restarted(directory.filePath(QStringLiteral("input.ini")), QSettings::IniFormat);
    expect(TerminalRightClickPaste::loadEnabled(restarted), "right-click preference survives settings reload");
    expect(TerminalRightClickPaste::shouldRequest(true, true, false, false),
           "enabled active click with nonempty clipboard requests paste");
    expect(!TerminalRightClickPaste::shouldRequest(false, true, false, false),
           "disabled right-click preference does not request paste");
    expect(!TerminalRightClickPaste::shouldRequest(true, false, false, false),
           "inactive terminal does not request paste");
    expect(!TerminalRightClickPaste::shouldRequest(true, true, true, false),
           "accepted mouse report takes precedence over paste");
    expect(!TerminalRightClickPaste::shouldRequest(true, true, false, true),
           "empty clipboard does not request paste");
}

void widgetVectors()
{
    auto budget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    TerminalWidget widget(budget);
    QByteArray sent;
    int pasteRequests = 0;
    int middlePasteRequests = 0;
    QObject::connect(&widget, &TerminalWidget::sendRequested,
                     [&](const QByteArray &bytes) { sent += bytes; });
    QObject::connect(&widget, &TerminalWidget::rightClickPasteRequested,
                     [&](const QString &text) {
        ++pasteRequests;
        widget.sendPasteText(text); // same encoder/sendRequested route used by WorkspaceTab
    });
    QObject::connect(&widget, &TerminalWidget::middleClickPasteRequested,
                     [&](const QString &text) {
        ++middlePasteRequests;
        widget.sendPasteText(text);
    });

    QApplication::clipboard()->setText(QStringLiteral("héllo\r\nsecond\nthird\rfourth"));
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    mouse(widget, QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
    expect(sent.isEmpty() && pasteRequests == 0,
           "default-disabled right click sends nothing on press or release");

    widget.setRightClickPasteEnabled(true);
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    expect(pasteRequests == 1, "one right press generates one paste request");
    mouse(widget, QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
    expect(pasteRequests == 1, "right release does not repeat the paste request");
    expect(sent == QStringLiteral("héllo\rsecond\rthird\rfourth").toUtf8(),
           "UTF-8 clipboard and CRLF/CR/LF normalization use the existing paste route");

    sent.clear();
    QApplication::clipboard()->clear();
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    mouse(widget, QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
    expect(sent.isEmpty() && pasteRequests == 1, "empty clipboard sends nothing");

    QApplication::clipboard()->setText(QStringLiteral("inactive"));
    widget.setInputActive(false);
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    mouse(widget, QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
    expect(sent.isEmpty() && pasteRequests == 1, "inactive terminal sends nothing");

    widget.setInputActive(true);
    widget.feedBytes("\x1b[?2004h");
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    expect(sent == QByteArray("\x1b[200~inactive\x1b[201~"),
           "right-click paste preserves bracketed-paste wrappers");

    sent.clear();
    pasteRequests = 0;
    widget.feedBytes("\x1b[?1000h\x1b[?1006h");
    mouse(widget, QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
    mouse(widget, QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
    expect(sent == QByteArray("\x1b[<2;1;1M\x1b[<2;1;1m") && pasteRequests == 0,
           "SGR mouse-report press/release wins and clipboard content is not sent");

    sent.clear();
    widget.feedBytes("\x1b[?1000l\x1b[?1006l");
    mouse(widget, QEvent::MouseButtonPress, Qt::MiddleButton, Qt::MiddleButton);
    mouse(widget, QEvent::MouseButtonRelease, Qt::MiddleButton, Qt::NoButton);
    expect(sent.isEmpty() && pasteRequests == 0 && middlePasteRequests == 0
           && !TerminalMiddleClickPaste::shouldRequest(false, true, false, false),
           "enabling right-click paste does not enable middle-click paste");
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    preferenceVectors();
    widgetVectors();
    return failures ? 1 : 0;
}
