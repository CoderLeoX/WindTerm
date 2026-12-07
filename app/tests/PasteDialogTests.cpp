#include "../PasteDialog.h"
#include "../TerminalWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>

#include <cstdio>
#include <memory>

static int failures = 0;
static void expect(bool condition, const char *name)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

static std::unique_ptr<PasteDialog> makeDialog(const QString &snapshot, QObject *target,
                                               const QString &identity, QObject **activeTarget,
                                               bool *writable, QObject **sentTarget,
                                               QString *sent, int *sendCount)
{
    PasteTargetGuard guard(target, identity,
        [activeTarget, writable](QObject *candidate, const QString &expected) {
            return candidate == *activeTarget && *writable
                && candidate->property("pasteTargetId").toString() == expected;
        });
    return std::make_unique<PasteDialog>(snapshot, std::move(guard),
        [sentTarget, sent, sendCount](QObject *recipient, const QString &text) {
            *sentTarget = recipient;
            *sent = text;
            ++*sendCount;
            return true;
        });
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    bool writable = true;
    QObject firstTarget;
    firstTarget.setProperty("pasteTargetId", QStringLiteral("tab-a"));
    QObject secondTarget;
    secondTarget.setProperty("pasteTargetId", QStringLiteral("tab-b"));
    QObject *activeTarget = &firstTarget;
    QObject *sentTarget = nullptr;
    QString sent;
    int sendCount = 0;
    const QString snapshot = QStringLiteral("first\r\nsecond\t") + QChar(1) + QChar(0x85);
    auto confirmed = makeDialog(snapshot, &firstTarget, QStringLiteral("tab-a"), &activeTarget,
                                &writable, &sentTarget, &sent, &sendCount);
    QApplication::clipboard()->setText(QStringLiteral("changed after open"));
    QString expectedPreview = QStringLiteral("first");
    expectedPreview += QChar(0x240d);
    expectedPreview += QChar(0x240a);
    expectedPreview += QLatin1Char('\n');
    expectedPreview += QStringLiteral("second");
    expectedPreview += QChar(0x21e5);
    expectedPreview += QChar(0x2401);
    expectedPreview += QStringLiteral("<U+0085>");
    const QString generatedPreview = PasteDialog::visiblePreview(snapshot);
    if (generatedPreview != expectedPreview) {
        const auto utf16Units = [](const QString &value) {
            QStringList units;
            for (const QChar character : value)
                units.append(QStringLiteral("%1").arg(character.unicode(), 4, 16, QLatin1Char('0')));
            return units.join(QLatin1Char(' '));
        };
        std::fprintf(stderr, "preview-utf16 expected=[%s] actual=[%s]\n",
            utf16Units(expectedPreview).toUtf8().constData(),
            utf16Units(generatedPreview).toUtf8().constData());
    }
    expect(generatedPreview == expectedPreview,
           "preview transformation emits the expected Unicode code points for the synthetic snapshot");
    QString actualPreview = confirmed->previewEditor()->toPlainText();
    actualPreview.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    actualPreview.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    expect(actualPreview.contains(expectedPreview),
           "preview makes line endings, tab, and C0 controls visible while retaining multiple lines");
    expect(confirmed->clipboardSnapshot() == snapshot, "dialog retains the opening clipboard snapshot");
    confirmed->pasteButton()->click();
    expect(confirmed->result() == QDialog::Accepted && sendCount == 1 && sent == snapshot
           && sentTarget == &firstTarget,
           "confirm sends the exact snapshot to the captured target");

    sendCount = 0;
    activeTarget = &firstTarget;
    auto cancelled = makeDialog(QStringLiteral("do not send"), &firstTarget, QStringLiteral("tab-a"),
                                &activeTarget, &writable, &sentTarget, &sent, &sendCount);
    cancelled->findChild<QPushButton *>(QStringLiteral("cancelPasteButton"))->click();
    expect(cancelled->result() == QDialog::Rejected && sendCount == 0,
           "cancel sends no clipboard text");

    sendCount = 0;
    auto empty = makeDialog(QString(), &firstTarget, QStringLiteral("tab-a"), &activeTarget,
                            &writable, &sentTarget, &sent, &sendCount);
    empty->pasteButton()->click();
    expect(empty->result() == QDialog::Accepted && sendCount == 0,
           "empty clipboard snapshot is an accepted no-op");

    sendCount = 0;
    writable = true;
    activeTarget = &firstTarget;
    auto becomesNonWritable = makeDialog(QStringLiteral("must not send after write closes"),
                                         &firstTarget, QStringLiteral("tab-a"), &activeTarget,
                                         &writable, &sentTarget, &sent, &sendCount);
    writable = false;
    becomesNonWritable->pasteButton()->click();
    expect(becomesNonWritable->result() == 0 && sendCount == 0
           && !becomesNonWritable->findChild<QLabel *>(QStringLiteral("pasteDialogStatus"))->text().isEmpty(),
           "target that becomes non-writable after open is rejected at confirmation");

    writable = true;
    sendCount = 0;
    auto switched = makeDialog(QStringLiteral("bound to first tab"), &firstTarget, QStringLiteral("tab-a"),
                               &activeTarget, &writable, &sentTarget, &sent, &sendCount);
    activeTarget = &secondTarget;
    switched->pasteButton()->click();
    expect(switched->result() == 0 && sendCount == 0
           && !switched->findChild<QLabel *>(QStringLiteral("pasteDialogStatus"))->text().isEmpty(),
           "switching to another tab before confirmation refuses delivery instead of rerouting");

    QObject *targetObject = new QObject;
    targetObject->setProperty("pasteTargetId", QStringLiteral("closing-tab"));
    activeTarget = targetObject;
    writable = true;
    sendCount = 0;
    auto closedTarget = makeDialog(QStringLiteral("must not reach a retired tab"), targetObject,
                                   QStringLiteral("closing-tab"), &activeTarget, &writable,
                                   &sentTarget, &sent, &sendCount);
    delete targetObject;
    activeTarget = nullptr;
    closedTarget->pasteButton()->click();
    expect(sendCount == 0 && closedTarget->result() == 0,
           "destroyed target tab cannot receive a pending paste");

    writable = true;
    sendCount = 0;
    activeTarget = &firstTarget;
    auto atLimit = makeDialog(QString(PasteDialog::MaximumUtf8Bytes, QLatin1Char('x')),
                              &firstTarget, QStringLiteral("tab-a"), &activeTarget, &writable,
                              &sentTarget, &sent, &sendCount);
    expect(atLimit->pasteButton()->isEnabled(), "exact 64 KiB UTF-8 boundary is accepted");
    atLimit->pasteButton()->click();
    expect(sendCount == 1 && sent.size() == PasteDialog::MaximumUtf8Bytes,
           "boundary payload is sent without truncation");

    sendCount = 0;
    auto oversized = makeDialog(QString(PasteDialog::MaximumUtf8Bytes + 1, QLatin1Char('x')),
                                &firstTarget, QStringLiteral("tab-a"), &activeTarget, &writable,
                                &sentTarget, &sent, &sendCount);
    expect(!oversized->pasteButton()->isEnabled()
           && oversized->previewEditor()->toPlainText().contains(QStringLiteral("Preview omitted")),
           "over-limit clipboard is explicitly rejected without preview truncation");
    oversized->pasteButton()->click();
    expect(sendCount == 0 && oversized->result() == 0,
           "over-limit clipboard never sends");

    TerminalWidget terminal(std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>());
    terminal.setInputActive(true);
    QByteArray terminalBytes;
    QObject::connect(&terminal, &TerminalWidget::sendRequested,
                     [&terminalBytes](const QByteArray &bytes) { terminalBytes += bytes; });
    QApplication::clipboard()->setText(QStringLiteral("a\r\nb\nc\rd"));
    QKeyEvent pasteKey(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier);
    QApplication::sendEvent(&terminal, &pasteKey);
    expect(terminalBytes == QByteArray("a\rb\rc\rd"),
           "paste keeps existing CRLF/CR/LF-to-CR conversion");
    terminalBytes.clear();
    terminal.feedBytes(QByteArray::fromHex("1b5b3f3230303468"));
    QApplication::clipboard()->setText(QStringLiteral("x\ny"));
    QKeyEvent bracketedPasteKey(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier);
    QApplication::sendEvent(&terminal, &bracketedPasteKey);
    expect(terminalBytes == QByteArray("\x1b[200~x\ry\x1b[201~", 15),
           "paste keeps existing bracketed-paste mode behavior");

    return failures ? 1 : 0;
}
