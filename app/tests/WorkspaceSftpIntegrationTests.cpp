#include "../SessionWorkspacePolicy.h"
#include "../SftpBrowserDialog.h"
#include "../SftpWorkspaceBindings.h"
#include "../WorkspaceTab.h"

#include <QApplication>
#include <QEventLoop>
#include <QDialog>
#include <QLineEdit>
#include <QLayout>
#include <QPlainTextEdit>
#include <QPointer>
#include <QStackedWidget>
#include <QTimer>
#include <iostream>

class WorkspaceTabTestAccess
{
public:
    static void display(WorkspaceTab &tab, const QByteArray &bytes)
    {
        tab.displayReceivedBytes(bytes);
    }
};

namespace {
int failures = 0;
void expect(bool value, const char *label)
{
    if (!value) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
}

void testSerialRxHexView()
{
    QWidget workspace;
    auto frameBudget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    SessionProfile serialProfile;
    serialProfile.id = QStringLiteral("serial-rx-hex-profile");
    serialProfile.name = QStringLiteral("Serial RX Hex");
    serialProfile.transport = SessionTransport::Serial;
    WorkspaceTab serialTab(serialProfile, &workspace, frameBudget);
    auto *serialStack = qobject_cast<QStackedWidget *>(serialTab.terminal()->parentWidget());
    auto *serialHex = serialStack
        ? serialStack->findChild<QPlainTextEdit *>(QStringLiteral("serialRxHexOutput")) : nullptr;
    expect(serialStack && serialHex && serialTab.page()->layout()
               && serialTab.page()->layout()->indexOf(serialStack) >= 0
               && serialStack->currentWidget() == serialTab.terminal(),
           "serial workspace page owns the terminal stack and starts in terminal mode");

    int serialResponses = 0;
    QObject::connect(serialTab.terminal(), &TerminalWidget::responseRequested,
                     &serialTab, [&serialResponses](const QByteArray &) { ++serialResponses; });
    WorkspaceTabTestAccess::display(serialTab, QByteArray("stale", 5));
    expect(serialTab.terminal()->findText(QStringLiteral("stale")),
           "terminal parser displays bytes before switching to raw view");

    serialTab.setSerialRxHexViewEnabled(true);
    expect(serialTab.serialRxHexViewEnabled() && serialStack && serialHex
               && serialStack->currentWidget() == serialHex
               && !serialTab.terminal()->findText(QStringLiteral("stale")),
           "serial toggle selects hex view and resets the previous terminal screen");
    const QByteArray dsr("\x1b[5n", 4);
    WorkspaceTabTestAccess::display(serialTab, dsr);
    expect(serialResponses == 0 && serialHex->toPlainText().contains(
               QStringLiteral("00000000  1B 5B 35 6E")),
           "hex mode displays the raw DSR bytes without sending a terminal response");

    QByteArray largeCapture;
    largeCapture.resize(16 * 4097);
    for (int i = 0; i < largeCapture.size(); ++i)
        largeCapture[i] = static_cast<char>(i & 0xff);
    WorkspaceTabTestAccess::display(serialTab, largeCapture);
    expect(serialHex->document()->blockCount() == 4096,
           "serial hex document retains at most 4096 rows after a large capture");

    serialTab.clearSerialRxHexView();
    expect(serialHex->toPlainText().isEmpty(), "clear screen removes the current hex capture");
    WorkspaceTabTestAccess::display(serialTab, QByteArray(1, static_cast<char>(0x7f)));
    expect(serialHex->toPlainText().startsWith(QStringLiteral("00000000  7F")),
           "clearing a capture resets its byte offset to zero");

    serialTab.setSerialRxHexViewEnabled(false);
    expect(!serialTab.serialRxHexViewEnabled() && serialStack
               && serialStack->currentWidget() == serialTab.terminal()
               && serialHex->toPlainText().isEmpty(),
           "switching back returns to terminal view and clears the raw capture");
    WorkspaceTabTestAccess::display(serialTab, dsr);
    expect(serialResponses == 1,
           "terminal parser resumes and emits a DSR response after leaving hex mode");

    SessionProfile tcpProfile;
    tcpProfile.id = QStringLiteral("tcp-profile");
    tcpProfile.name = QStringLiteral("Raw TCP");
    tcpProfile.transport = SessionTransport::RawTcp;
    WorkspaceTab tcpTab(tcpProfile, &workspace, frameBudget);
    auto *tcpStack = qobject_cast<QStackedWidget *>(tcpTab.terminal()->parentWidget());
    tcpTab.setSerialRxHexViewEnabled(true);
    expect(!tcpTab.serialRxHexViewEnabled() && tcpStack
               && tcpStack->currentWidget() == tcpTab.terminal(),
           "serial RX hex toggle cannot change a non-serial workspace tab");
}

void testLazySftpAndWorkspaceGate()
{
    QWidget workspace;
    auto frameBudget = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    SessionProfile sshProfile;
    sshProfile.id = QStringLiteral("ssh-profile");
    sshProfile.name = QStringLiteral("SSH");
    sshProfile.transport = SessionTransport::Ssh;

    WorkspaceTab first(sshProfile, &workspace, frameBudget);
    WorkspaceTab second(sshProfile, &workspace, frameBudget);
    WorkspaceTab third(sshProfile, &workspace, frameBudget);
    expect(first.sftpSession() == nullptr && second.sftpSession() == nullptr
               && third.sftpSession() == nullptr,
           "SSH tabs do not create SFTP workers until their browser is requested");

    bool promptRequestOpening = true;
    SftpWorkspaceBindings bindings(nullptr,
        [&promptRequestOpening](WorkspaceTab *tab, quint64 requestId) {
            return promptRequestOpening && tab->sftpSession()
                && tab->sftpSession()->requestId() == requestId;
        },
        [](WorkspaceTab *) { return true; }); // Controlled shell-connected seam; no SSH peer.
    bindings.bindTab(&first);
    bindings.bindTab(&second);
    bindings.bindTab(&third);
    bool firstCreated = false;
    bool secondCreated = false;
    bool thirdCreated = false;
    int connectRequests = 0;
    const auto fakeConnect = [&connectRequests](WorkspaceTab *, SftpSession *) {
        ++connectRequests;
        return true;
    };
    SftpBrowserDialog *firstBrowser = bindings.openBrowser(&first, fakeConnect, &firstCreated);
    SftpBrowserDialog *secondBrowser = bindings.openBrowser(&second, fakeConnect, &secondCreated);
    SftpBrowserDialog *thirdBrowser = bindings.openBrowser(&third, fakeConnect, &thirdCreated);
    QPointer<SftpBrowserDialog> firstBrowserGuard(firstBrowser);
    QPointer<SftpBrowserDialog> secondBrowserGuard(secondBrowser);
    QPointer<SftpBrowserDialog> thirdBrowserGuard(thirdBrowser);
    SftpSession *firstSession = first.sftpSession();
    SftpSession *secondSession = second.sftpSession();
    SftpSession *thirdSession = third.sftpSession();
    expect(firstCreated && secondCreated && thirdCreated && connectRequests == 3
               && firstBrowser && secondBrowser && thirdBrowser,
           "the MainWindow SFTP bindings create per-tab browsers and route connection starts");
    bool duplicateCreated = true;
    expect(bindings.openBrowser(&first, fakeConnect, &duplicateCreated) == firstBrowser && !duplicateCreated,
           "reopening one tab routes to its existing browser instead of replacing it");
    expect(firstBrowser != secondBrowser && firstBrowser != thirdBrowser
               && secondBrowser != thirdBrowser
               && bindings.browserFor(&first) == firstBrowser
               && bindings.browserFor(&second) == secondBrowser
               && bindings.browserFor(&third) == thirdBrowser,
           "production bindings keep one distinct browser mapped to each tab");
    expect(firstSession && secondSession && thirdSession,
           "each SSH tab lazily creates and retains its own SFTP facade");
    expect(firstSession->workerThreadRunning() && secondSession->workerThreadRunning()
               && thirdSession->workerThreadRunning(),
           "each opened SFTP browser has an independent worker thread");

    SftpWorkspaceOperationGate &gate = bindings.operationGate();
    expect(firstBrowser->parentWidget() == first.terminal()
               && secondBrowser->parentWidget() == second.terminal()
               && thirdBrowser->parentWidget() == third.terminal(),
           "each SFTP browser is a child of its own terminal tab");
    int firstSessionRequests = 0;
    int secondSessionRequests = 0;
    int thirdSessionRequests = 0;
    expect(firstBrowser->startOperation(QStringLiteral("listing"), [&] {
               ++firstSessionRequests;
               return true;
           }, SftpBrowserDialog::OperationKind::Listing) == SftpBrowserDialog::OperationStartResult::Started,
           "first real browser acquires a workspace operation slot");
    expect(firstBrowser->startOperation(QStringLiteral("second operation"), [&] {
               ++firstSessionRequests;
               return true;
           }) == SftpBrowserDialog::OperationStartResult::LimitReached,
           "one browser cannot hold two operations");
    expect(secondBrowser->startOperation(QStringLiteral("upload"), [&] {
               ++secondSessionRequests;
               return true;
           }, SftpBrowserDialog::OperationKind::Transfer) == SftpBrowserDialog::OperationStartResult::Started,
           "second tab can concurrently use the second workspace slot");
    expect(thirdBrowser->startOperation(QStringLiteral("download"), [&] {
               ++thirdSessionRequests;
               return true;
           }, SftpBrowserDialog::OperationKind::Transfer) == SftpBrowserDialog::OperationStartResult::LimitReached,
           "third browser is explicitly rejected at the two-operation limit");
    expect(firstSessionRequests == 1 && secondSessionRequests == 1 && thirdSessionRequests == 0,
           "a rejected third operation never dispatches to its SFTP session");
    expect(gate.activeCount() == 2,
           "workspace gate counts exactly the two active browser leases");
    Q_EMIT firstSession->errorOccurred(firstSession->requestId(), QStringLiteral("simulated operation error"));
    expect(!firstBrowser->hasOperationLease() && gate.activeCount() == 1,
           "an SFTP operation error signal releases its browser lease automatically");
    expect(thirdBrowser->startOperation(QStringLiteral("download after release"), [&] {
               ++thirdSessionRequests;
               return true;
           }, SftpBrowserDialog::OperationKind::Transfer) == SftpBrowserDialog::OperationStartResult::Started,
           "a later browser can proceed after another operation completes");
    expect(thirdSessionRequests == 1,
           "the released slot now dispatches the later operation to its own SFTP session");
    expect(gate.activeCount() == 2,
           "releasing and reacquiring keeps the active count bounded");
    Q_EMIT secondSession->stateChanged(secondSession->requestId(), QStringLiteral("Cancelled"));
    expect(!secondBrowser->hasOperationLease() && gate.activeCount() == 1,
           "an SFTP cancellation state signal releases its browser lease automatically");
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const int connectRequestsBeforeReopen = connectRequests;
    secondBrowser = bindings.openBrowser(&second, fakeConnect, &secondCreated);
    secondBrowserGuard = secondBrowser;
    expect(secondBrowser && secondCreated && bindings.browserFor(&second) == secondBrowser
               && connectRequests == connectRequestsBeforeReopen + 1,
           "a cancelled SFTP browser is reopened through the production route and reconnect callback");
    Q_EMIT thirdSession->transferFinished(thirdSession->requestId(), 0, false,
                                          QStringLiteral("simulated failed operation"), false);
    expect(!thirdBrowser->hasOperationLease() && gate.activeCount() == 0,
           "an operation completion signal releases its browser lease automatically");

    constexpr quint64 closeOperationId = 73;
    quint64 cancelledOperationId = 0;
    thirdBrowser->setCancelOperationHandlerForTesting(
        [&cancelledOperationId](quint64 operationId) { cancelledOperationId = operationId; });
    expect(thirdBrowser->startOperationWithId(QStringLiteral("directory listing"),
            [closeOperationId] { return closeOperationId; }, SftpBrowserDialog::OperationKind::Listing)
               == SftpBrowserDialog::OperationStartResult::Started,
           "closing-browser vector starts a tracked operation through the production browser");
    QPointer<SftpBrowserDialog> closingGuard(thirdBrowser);
    thirdBrowser->close();
    expect(closingGuard && closingGuard->isVisible() && closingGuard->hasOperationLease()
               && cancelledOperationId == closeOperationId && gate.activeCount() == 1,
           "browser close dispatches cancel for the active ID and retains dialog and lease while pending");
    Q_EMIT thirdSession->operationFinished(thirdSession->requestId(), closeOperationId, false,
                                           QStringLiteral("cancelled by browser close"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    expect(!closingGuard && gate.activeCount() == 0,
           "browser close completes after the cancellation result and releases its lease");

    Q_EMIT first.sftpCredentialsRequested(&first, firstSession->requestId(), false);
    QDialog *statePrompt = bindings.promptForTab(first.id());
    QLineEdit *stateSecret = bindings.secretForTab(first.id());
    if (stateSecret)
        stateSecret->setText(QStringLiteral("transient credential"));
    expect(statePrompt && stateSecret,
           "production bindings route the current tab credential request into a tracked prompt");
    promptRequestOpening = false;
    Q_EMIT firstSession->stateChanged(firstSession->requestId(), QStringLiteral("Cancelling"));
    expect(bindings.promptForTab(first.id()) == nullptr && stateSecret
               && stateSecret->text().isEmpty(),
           "SftpSession cancellation traverses WorkspaceTab and production bindings to clear the prompt secret");
    expect(!firstSession->provideSecret(firstSession->requestId() + 1, QByteArray("stale")),
           "a stale prompt request ID cannot submit credentials to the worker");
    promptRequestOpening = true;
    Q_EMIT first.sftpCredentialsRequested(&first, firstSession->requestId() + 1, false);
    expect(bindings.promptForTab(first.id()) == nullptr,
           "the production prompt route ignores a stale request ID");
    promptRequestOpening = true;
    Q_EMIT third.sftpHostKeyRequested(&third, thirdSession->requestId(),
        QStringLiteral("test-host"), 22, QStringLiteral("key-type"), QStringLiteral("sha256-fingerprint"));
    expect(bindings.promptForTab(third.id()) != nullptr,
           "the production host-key route creates a tab-bound verification prompt");
    promptRequestOpening = false;
    Q_EMIT thirdSession->stateChanged(thirdSession->requestId(), QStringLiteral("Error"));
    expect(bindings.promptForTab(third.id()) == nullptr,
           "a final SFTP error closes its host-key prompt through the facade-to-binding route");
    promptRequestOpening = true;

    Q_EMIT first.sftpCredentialsRequested(&first, firstSession->requestId(), false);
    QLineEdit *tabSecret = bindings.secretForTab(first.id());
    if (tabSecret)
        tabSecret->setText(QStringLiteral("tab-close secret"));
    Q_EMIT second.sftpCredentialsRequested(&second, secondSession->requestId(), false);
    QLineEdit *appSecret = bindings.secretForTab(second.id());
    if (appSecret)
        appSecret->setText(QStringLiteral("app-close secret"));
    expect(firstBrowser->startOperation(QStringLiteral("directory listing"), [] { return true; },
                                        SftpBrowserDialog::OperationKind::Listing)
               == SftpBrowserDialog::OperationStartResult::Started
               && secondBrowser->startOperation(QStringLiteral("upload"), [] { return true; },
                                                 SftpBrowserDialog::OperationKind::Transfer)
                   == SftpBrowserDialog::OperationStartResult::Started,
           "tab/app close vectors begin with two active browser operations");
    bindings.closeAll();
    expect(gate.activeCount() == 2,
           "application browser close retains active leases until operations or workers finish");

    QObject::connect(&first, &WorkspaceTab::retired, &workspace, [&] {
        if (!second.isRetired() || !third.isRetired())
            return;
        QCoreApplication::quit();
    });
    QObject::connect(&second, &WorkspaceTab::retired, &workspace, [&] {
        if (!first.isRetired() || !third.isRetired())
            return;
        QCoreApplication::quit();
    });
    QObject::connect(&third, &WorkspaceTab::retired, &workspace, [&] {
        if (!first.isRetired() || !second.isRetired())
            return;
        QCoreApplication::quit();
    });
    first.requestClose();
    expect(bindings.promptForTab(first.id()) == nullptr && tabSecret
               && tabSecret->text().isEmpty(),
           "tab close dismisses its SFTP prompt and clears its secret");
    bindings.closeAll();
    expect(bindings.promptForTab(second.id()) == nullptr && appSecret
               && appSecret->text().isEmpty(),
           "application close dismisses all remaining SFTP prompts and clears secrets");
    expect(gate.activeCount() == 2,
           "repeated close-all is idempotent and keeps leases until safe shutdown");
    second.requestClose();
    third.requestClose();
    QTimer::singleShot(5000, &workspace, [] { QCoreApplication::quit(); });
    if (!first.isRetired() || !second.isRetired() || !third.isRetired())
        QCoreApplication::exec();
    expect(first.isRetired() && second.isRetired() && third.isRetired(),
           "tab close waits for its lazily created SFTP worker to stop");
    expect(gate.activeCount() == 0,
           "tab/app close releases all browser operation leases after worker shutdown");
    expect(bindings.browserFor(&third) == nullptr && bindings.browserFor(&first) == nullptr
               && bindings.browserFor(&second) == nullptr,
           "retiring each tab removes only its corresponding dialog route");
    expect(!firstSession->workerThreadRunning() && !secondSession->workerThreadRunning()
               && !thirdSession->workerThreadRunning(),
           "all per-tab SFTP threads are stopped before the tabs retire");
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    testSerialRxHexView();
    testLazySftpAndWorkspaceGate();
    return failures == 0 ? 0 : 1;
}
