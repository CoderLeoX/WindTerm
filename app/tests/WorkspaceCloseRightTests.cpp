#include "../WorkspaceTabCloseController.h"
#include "../WorkspaceStatePolicy.h"

#include <QApplication>

#include <iostream>
#include <QStringList>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

QVector<WorkspaceTabCloseEntry> tabs(int count)
{
    QVector<WorkspaceTabCloseEntry> result;
    for (int i = 0; i < count; ++i)
        result.push_back({QStringLiteral("tab-%1").arg(i),
                          QStringLiteral("profile-%1").arg(i), false, false});
    return result;
}

void testAnchorsAndEmptyTargets()
{
    WorkspaceTabCloseController controller;
    QStringList requested;
    const auto request = [&requested](const QString &id) { requested.append(id); return true; };

    expect(controller.closeToRight(QStringLiteral("tab-0"), tabs(4), false, request),
           "first-tab anchor starts a close-right batch");
    expect(requested == QStringList{QStringLiteral("tab-1")},
           "the first captured UUID is the tab immediately right of the anchor");
    controller.cancelPending();
    controller.tabRetired(QStringLiteral("tab-1"));

    requested.clear();
    expect(controller.closeToRight(QStringLiteral("tab-2"), tabs(4), false, request),
           "middle anchor starts a close-right batch");
    expect(requested == QStringList{QStringLiteral("tab-3")},
           "middle anchor leaves the anchor and its left side alone");
    controller.cancelPending();
    controller.tabRetired(QStringLiteral("tab-3"));

    requested.clear();
    expect(!controller.closeToRight(QStringLiteral("tab-3"), tabs(4), false, request),
           "last-tab anchor has no targets");
    expect(requested.isEmpty(), "empty target set makes no close request");
    expect(!controller.closeToRight(QStringLiteral("missing"), tabs(4), false, request),
           "stale anchor UUID is rejected");
    auto closingAnchor = tabs(2);
    closingAnchor[0].closing = true;
    expect(!controller.closeToRight(QStringLiteral("tab-0"), closingAnchor, false, request),
           "a closing anchor cannot initiate a right-side batch");
}

void testStableUuidQueueAndDuplicateProfiles()
{
    WorkspaceTabCloseController controller;
    QVector<WorkspaceTabCloseEntry> entries{
        {QStringLiteral("anchor"), QStringLiteral("profile-anchor"), false, false},
        {QStringLiteral("same-profile-instance-a"), QStringLiteral("duplicate-profile"), false, false},
        {QStringLiteral("same-profile-instance-b"), QStringLiteral("duplicate-profile"), false, false},
        {QStringLiteral("tail"), QStringLiteral("profile-tail"), false, false}};
    QStringList requested;
    const auto request = [&requested](const QString &id) { requested.append(id); return true; };
    expect(controller.closeToRight(QStringLiteral("anchor"), entries, false, request),
           "a multi-tab batch is accepted");
    expect(requested == QStringList{QStringLiteral("same-profile-instance-a")},
           "only the first target starts before asynchronous retirement");
    expect(!controller.closeToRight(QStringLiteral("anchor"), entries, false, request),
           "a repeated click cannot start a second overlapping batch");

    // Earlier tabs retire and indices shift, but the captured IDs stay stable.
    entries.removeAt(0);
    controller.tabRetired(QStringLiteral("same-profile-instance-a"));
    expect(requested == QStringList{QStringLiteral("same-profile-instance-a"),
                                    QStringLiteral("same-profile-instance-b")},
           "the next request uses the originally captured UUID after indices move");
    controller.tabRetired(QStringLiteral("same-profile-instance-b"));
    expect(requested.last() == QStringLiteral("tail"),
           "identical profile IDs do not collapse distinct tab instances");
    controller.tabRetired(QStringLiteral("tail"));
    expect(!controller.isBusy(), "batch finishes only after all requested tabs retire");
}

void testCloseWaveRaceAndAutosaveExclusion()
{
    WorkspaceTabCloseController controller;
    QStringList requested;
    const auto request = [&requested](const QString &id) { requested.append(id); return true; };
    expect(!controller.closeToRight(QStringLiteral("tab-0"), tabs(3), true, request),
           "application close wave prevents starting close-right work");
    expect(controller.closeToRight(QStringLiteral("tab-0"), tabs(3), false, request),
           "close-right starts before application close");
    controller.cancelPending();
    controller.tabRetired(QStringLiteral("tab-1"));
    expect(requested == QStringList{QStringLiteral("tab-1")},
           "application close cancels queued close-right targets and takes over remaining tabs");

    QString error;
    const auto state = WorkspaceStatePolicy::captureLiveTabs({
        {QStringLiteral("left"), QStringLiteral("profile-a"), false, false},
        {QStringLiteral("retiring"), QStringLiteral("profile-b"), true, false},
        {QStringLiteral("duplicate"), QStringLiteral("profile-a"), false, false},
        {QStringLiteral("retired"), QStringLiteral("profile-c"), false, true}},
        QStringLiteral("retiring"), &error);
    expect(error.isEmpty(), "autosave snapshot remains valid when a closing tab is excluded");
    expect(state.openProfileIds == QStringList{QStringLiteral("profile-a"), QStringLiteral("profile-a")},
           "autosave omits the retiring target while preserving duplicate profile tabs");
    expect(state.selectedIndex == 0,
           "selection falls back to a surviving tab when the selected tab is retiring");
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    testAnchorsAndEmptyTargets();
    testStableUuidQueueAndDuplicateProfiles();
    testCloseWaveRaceAndAutosaveExclusion();
    if (failures == 0)
        std::cout << "All close-right vectors passed.\n";
    return failures == 0 ? 0 : 1;
}
