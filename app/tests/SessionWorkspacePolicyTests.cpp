#include "../SessionWorkspacePolicy.h"
#include "../EnvironmentVariableNames.h"

#include <QCoreApplication>
#include <iostream>

namespace {
int failures = 0;
void expect(bool value, const char *label)
{
    if (!value) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
}

void testTabLimitAndInputRouting()
{
    expect(SessionWorkspacePolicy::canOpenTab(0), "empty workspace accepts first tab");
    expect(SessionWorkspacePolicy::canOpenTab(7), "workspace accepts eighth tab");
    expect(!SessionWorkspacePolicy::canOpenTab(8), "workspace rejects ninth tab");
    expect(!SessionWorkspacePolicy::canOpenTab(2, true),
           "a close wave still rejects new tabs after the user chooses Stay");
    expect(SessionWorkspacePolicy::canOpenTab(2, false),
           "new tabs are available after the close wave fully retires");
    expect(SessionWorkspacePolicy::acceptsUserInput(QStringLiteral("a"), QStringLiteral("a"), false),
           "active tab accepts keyboard/paste input");
    expect(!SessionWorkspacePolicy::acceptsUserInput(QStringLiteral("b"), QStringLiteral("a"), false),
           "background tab cannot receive keyboard/paste input");
    expect(!SessionWorkspacePolicy::acceptsUserInput(QStringLiteral("a"), QStringLiteral("a"), true),
           "closing tab rejects new input");
}

void testSelectedFacadeOwnership()
{
    const QVector<SessionTransport> transports{
        SessionTransport::Serial, SessionTransport::RawTcp, SessionTransport::Telnet,
        SessionTransport::Ssh, SessionTransport::LocalShell};
    for (SessionTransport transport : transports) {
        const auto plan = SessionWorkspacePolicy::facadePlan(transport);
        expect(plan.primaryCount() == 1,
               "each tab constructs exactly one selected primary transport facade");
        expect(plan.sftpCapable == (transport == SessionTransport::Ssh),
               "only SSH profiles can create the independent SFTP facade on demand");
    }
}

void testRoundRobinBudgets()
{
    QVector<int> queued(8, 1024 * 1024);
    const auto first = SessionWorkspacePolicy::planRxDrain(queued, 0);
    expect(first.size() == 8, "one drain slice is planned for each busy tab");
    int total = 0;
    for (const auto &slice : first) {
        expect(slice.bytes <= SessionWorkspacePolicy::PerTabRxBytes,
               "per-tab drain is at most 64 KiB");
        total += slice.bytes;
    }
    expect(total == SessionWorkspacePolicy::WorkspaceRxBytes,
           "workspace drain is at most and reaches 512 KiB with eight full queues");
    expect(first.front().tabIndex == 0 && first.back().tabIndex == 7,
           "first frame follows its selected round-robin origin");
    const auto second = SessionWorkspacePolicy::planRxDrain(queued,
        SessionWorkspacePolicy::nextStartIndex(0, queued.size()));
    expect(second.front().tabIndex == 1 && second.back().tabIndex == 0,
           "next frame rotates starting tab to prevent fixed-order starvation");
    expect(SessionWorkspacePolicy::planRxDrain(queued, 0, 4).isEmpty(),
           "soft 4 ms budget prevents starting another frame drain");
}

void testPausedFrameBudget()
{
    SessionWorkspacePolicy::PausedFrameBudget budget;
    int owners[5]{};
    const qint64 perTab = SessionWorkspacePolicy::MaxPausedFrameBytesPerTab;
    const qint64 workspace = SessionWorkspacePolicy::MaxPausedFrameBytesWorkspace;
    expect(!budget.reserve(nullptr, 1), "paused frame reservation requires an owner");
    expect(!budget.reserve(&owners[0], perTab + 1), "paused frame rejects more than 8 MiB for one tab");
    for (int i = 0; i < 4; ++i)
        expect(budget.reserve(&owners[i], perTab), "workspace accepts four maximum per-tab paused frames");
    expect(budget.totalBytes() == workspace, "paused frame accounting reaches exactly 32 MiB");
    expect(!budget.reserve(&owners[4], 1), "workspace rejects paused frames above 32 MiB");
    expect(budget.reserve(&owners[0], perTab / 2), "resizing a reservation replaces its previous charge");
    expect(budget.totalBytes() == workspace - perTab / 2,
           "replacement reservation adjusts actual aggregate accounting");
    expect(budget.reserve(&owners[4], perTab / 2), "released workspace budget becomes available");
    expect(budget.reserve(&owners[1], 0), "clearing a paused frame releases its charge");
    expect(budget.totalBytes() == workspace - perTab,
           "release removes exactly the owning tab's reserved frame bytes");
}

void testProfileRetentionAndResponseOwnership()
{
    const QVector<QString> ids{QStringLiteral("profile-a"), QStringLiteral("profile-b")};
    const QVector<bool> retired{false, false};
    expect(!SessionWorkspacePolicy::profileCanBeDeleted(ids, retired, QStringLiteral("profile-a")),
           "any non-retired tab protects its profile from deletion");
    expect(SessionWorkspacePolicy::profileCanBeDeleted(ids, {true, false}, QStringLiteral("profile-a")),
           "retired tab no longer protects its profile");
    QByteArray serialWire;
    QByteArray sshWire;
    const QByteArray dsr("\x1b[0n", 4);
    // WorkspaceTab binds each parser callback to its own facade. Simulate two
    // such captures while the serial tab is selected: the background SSH
    // parser's response must still reach only its captured SSH sink.
    SessionWorkspacePolicy::routeParserResponse(false, true, dsr,
        [&sshWire](const QByteArray &bytes) { sshWire += bytes; });
    expect(sshWire == dsr && serialWire.isEmpty(),
           "background parser response routes to its own session, not active tab");
    SessionWorkspacePolicy::routeUserInput(true, false, true, QByteArray("x"),
        [&serialWire](const QByteArray &bytes) { serialWire += bytes; });
    SessionWorkspacePolicy::routeUserInput(false, false, true, QByteArray("y"),
        [&sshWire](const QByteArray &bytes) { sshWire += bytes; });
    expect(serialWire == QByteArray("x") && sshWire == dsr,
           "keyboard input is accepted only by active tab");
    expect(SessionWorkspacePolicy::acceptsResize(true, false)
               && !SessionWorkspacePolicy::acceptsResize(false, false),
           "visible geometry is routed only to active tab");
}

void testCloseRaces()
{
    bool finished = false;
    expect(!SessionWorkspacePolicy::mayFinishInput(false, 0, finished),
           "temporarily empty queue cannot finish before seal");
    expect(!SessionWorkspacePolicy::mayFinishInput(true, 7, finished),
           "sealed tail must drain before finishInput");
    expect(SessionWorkspacePolicy::mayFinishInput(true, 0, finished),
           "sealed and drained generation may finish");
    finished = true;
    expect(!SessionWorkspacePolicy::mayFinishInput(true, 0, finished),
           "duplicate close race cannot call finishInput twice");
    expect(!SessionWorkspacePolicy::mayRetire(false, 0),
           "tab cannot retire before finishInput");
    expect(!SessionWorkspacePolicy::mayRetire(true, 1),
           "tab cannot retire while any worker is live");
    expect(SessionWorkspacePolicy::mayRetire(true, 0),
           "tab retires only after all workers stop");
}

void testEnvironmentVariablePrefixOrdering()
{
    const QStringList sorted = sortedEnvironmentVariableNames({
        QStringLiteral("ProgramFiles(x86)"), QStringLiteral("ProgramFiles")});
    expect(sorted == QStringList{QStringLiteral("ProgramFiles"),
                                 QStringLiteral("ProgramFiles(x86)")},
           "environment names sort by key before a parenthesized prefix extension");
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testTabLimitAndInputRouting();
    testSelectedFacadeOwnership();
    testRoundRobinBudgets();
    testPausedFrameBudget();
    testProfileRetentionAndResponseOwnership();
    testCloseRaces();
    testEnvironmentVariablePrefixOrdering();
    return failures == 0 ? 0 : 1;
}
