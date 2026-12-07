#include "../WorkspaceStatePolicy.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>

#include <iostream>

namespace {
int failures = 0;
void expect(bool condition, const char *label)
{
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

SessionProfile profile(const QString &name)
{
    SessionProfile item;
    item.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    item.name = name;
    item.transport = SessionTransport::Serial;
    return item;
}

void orderSelectionAndMissingProfileVectors()
{
    const SessionProfile first = profile(QStringLiteral("first"));
    const SessionProfile second = profile(QStringLiteral("second"));
    const SessionProfile third = profile(QStringLiteral("third"));
    const QVector<SessionProfile> catalog{first, second, third};

    WorkspaceState state{{third.id, first.id, second.id}, 1};
    auto plan = WorkspaceStatePolicy::resolve(state, catalog);
    expect(plan.profilesInOrder.size() == 3
               && plan.profilesInOrder.at(0).id == third.id
               && plan.profilesInOrder.at(1).id == first.id
               && plan.profilesInOrder.at(2).id == second.id,
           "restore plan preserves saved tab order");
    expect(plan.selectedIndex == 1, "restore plan selects the saved profile ID");

    state.selectedIndex = 99;
    plan = WorkspaceStatePolicy::resolve(state, catalog);
    expect(plan.selectedIndex == 0, "invalid saved selection falls back to the first restored tab");

    const QString missing = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    state.openProfileIds = QStringList{missing, second.id};
    state.selectedIndex = 0;
    plan = WorkspaceStatePolicy::resolve(state, catalog);
    expect(plan.profilesInOrder.size() == 1 && plan.profilesInOrder.first().id == second.id
               && plan.missingProfileIds == QStringList{missing} && plan.selectedIndex == 0,
           "unknown/deleted profile is skipped and reported while remaining tabs restore");

    state.openProfileIds.clear();
    state.selectedIndex = -1;
    plan = WorkspaceStatePolicy::resolve(state, catalog);
    expect(plan.profilesInOrder.isEmpty() && plan.selectedIndex == -1,
           "empty state restores no tab and has no selection");
}

void duplicateAndCaptureVectors()
{
    expect(WorkspaceStateStore::DefaultAutoSaveIntervalMinutes == 5
               && WorkspaceStateStore::MinimumAutoSaveIntervalMinutes == 1
               && WorkspaceStateStore::MaximumAutoSaveIntervalMinutes == 60,
           "five-minute default and configurable 1–60 minute bounds are explicit");
    const SessionProfile item = profile(QStringLiteral("one"));
    WorkspaceState duplicated{{item.id, item.id, item.id.toUpper()}, 1};
    auto plan = WorkspaceStatePolicy::resolve(duplicated, {item});
    expect(plan.profilesInOrder.size() == 3 && plan.selectedIndex == 1,
           "same profile can be restored in multiple tab instances with second selected");
    QString stateError;
    const QByteArray persisted = WorkspaceStateStore::encode(duplicated, &stateError);
    WorkspaceState decoded;
    const bool decodedOk = WorkspaceStateStore::decode(persisted, &decoded, &stateError);
    plan = decodedOk ? WorkspaceStatePolicy::resolve(decoded, {item})
                     : WorkspaceStatePolicy::RestorePlan{};
    expect(decodedOk && plan.profilesInOrder.size() == 3 && plan.selectedIndex == 1,
           "serialized last-session state recreates duplicate tabs and selects the second instance");
    const QString missing = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    plan = WorkspaceStatePolicy::resolve({{missing, item.id, item.id}, 2}, {item});
    expect(plan.profilesInOrder.size() == 2 && plan.selectedIndex == 1
               && plan.missingProfileIds == QStringList{missing},
           "skipping a deleted profile remaps selection to the correct duplicate tab instance");

    QString error;
    const WorkspaceState captured = WorkspaceStatePolicy::capture(
        {item.id, item.id, profile(QStringLiteral("two")).id}, 1, &error);
    expect(captured.openProfileIds.size() == 3
               && captured.openProfileIds.at(0) == captured.openProfileIds.at(1)
               && captured.selectedIndex == 1 && error.isEmpty(),
           "capture preserves repeated profile references and exact selected tab index");
    const WorkspaceState empty = WorkspaceStatePolicy::capture({}, -1, &error);
    expect(empty.openProfileIds.isEmpty() && empty.selectedIndex == -1,
           "capture handles empty workspace");
}

void startupPreferenceVectors()
{
    expect(WorkspaceStatePolicy::shouldRestoreLastSessions(QStringLiteral("LastSessions")),
           "LastSessions preference enables last-session restore");
    expect(WorkspaceStatePolicy::shouldRestoreLastSessions(QStringLiteral("  lastsessions  ")),
           "LastSessions preference comparison ignores case and surrounding whitespace");
    expect(!WorkspaceStatePolicy::shouldRestoreLastSessions(QStringLiteral("None")),
           "None preference disables automatic session restore");
    expect(!WorkspaceStatePolicy::shouldRestoreLastSessions(QStringLiteral("SpecificSessions"))
               && !WorkspaceStatePolicy::shouldRestoreLastSessions(QStringLiteral("unknown")),
           "unsupported startup preferences never trigger an accidental LastSessions restore");

    using Disposition = WorkspaceStatePolicy::RestoreDisposition;
    expect(!WorkspaceStatePolicy::mayPersistSnapshot(Disposition::Skipped, false),
           "None/unknown startup mode with no tab operation preserves the old snapshot, including on close");
    expect(WorkspaceStatePolicy::mayPersistSnapshot(Disposition::Skipped, true),
           "a deliberate user tab clear/change after skipped restore enables persistence");
    expect(!WorkspaceStatePolicy::mayPersistSnapshot(Disposition::InProgress, false)
               && !WorkspaceStatePolicy::mayPersistSnapshot(Disposition::InProgress, true),
           "pending LastSessions restore cannot persist a partial snapshot, even after close or Stay begins");
    expect(WorkspaceStatePolicy::mayPersistSnapshot(Disposition::Completed, false),
           "completed LastSessions restore enables interval and close-flush persistence");

    bool explicitChange = false;
    if (WorkspaceStatePolicy::shouldArmOnSelectionChange(Disposition::InProgress))
        explicitChange = true;
    expect(!explicitChange && !WorkspaceStatePolicy::mayPersistSnapshot(Disposition::InProgress, explicitChange),
           "selection changes during restore do not arm or persist a partial snapshot");
    const Disposition interrupted = Disposition::Skipped;
    explicitChange = false; // Interruption discards all pre-interruption interaction markers.
    expect(!WorkspaceStatePolicy::mayPersistSnapshot(interrupted, explicitChange),
           "close/Stay and retirement after interrupted restore preserve the old snapshot");
    explicitChange = true;
    expect(WorkspaceStatePolicy::mayPersistSnapshot(interrupted, explicitChange),
           "a fresh explicit tab operation after interruption arms persistence");
}

void interruptedRestorePreservesSnapshotVector()
{
    QTemporaryDir directory;
    expect(directory.isValid(), "temporary state directory is available");
    if (!directory.isValid()) return;

    WorkspaceStateStore store;
    QString error;
    expect(store.open(directory.path(), &error), "existing workspace state store opens for gate integration vector");
    if (!store.isOpen() || !store.isWritable()) return;

    const SessionProfile savedProfile = profile(QStringLiteral("saved"));
    const SessionProfile partialProfile = profile(QStringLiteral("partial"));
    const WorkspaceState original{{savedProfile.id, savedProfile.id}, 1};
    expect(store.save(original, &error), "write pre-existing LastSessions snapshot");

    const QString statePath = QDir(directory.path()).filePath(QStringLiteral("workspace-state.json"));
    QFile beforeFile(statePath);
    expect(beforeFile.open(QIODevice::ReadOnly), "read original snapshot bytes");
    const QByteArray before = beforeFile.readAll();
    beforeFile.close();

    WorkspaceStateWriteCoordinator coordinator;
    coordinator.beginRestore();
    expect(!coordinator.noteSelectionChange(), "selection during pending restore is remembered outside the write gate");
    expect(!coordinator.mayPersist(), "pending restore remains unarmed after selection change");

    // This is the production save gate used by MainWindow's interval, debounce,
    // close flush, and Stay-after-close-wave paths.
    coordinator.interruptRestore();
    expect(coordinator.disposition() == WorkspaceStatePolicy::RestoreDisposition::Skipped
               && !coordinator.hasExplicitTabChange(),
           "close-wave interruption clears all pre-interruption selection/write markers");
    const WorkspaceState partial{{partialProfile.id}, 0};
    expect(coordinator.saveIfAllowed(store, partial, &error),
           "close flush after Stay is a successful no-op while persistence remains unarmed");

    QFile afterStayFile(statePath);
    expect(afterStayFile.open(QIODevice::ReadOnly), "read snapshot after Stay close-wave completion");
    const QByteArray afterStay = afterStayFile.readAll();
    afterStayFile.close();
    expect(afterStay == before, "pending restore followed by selection and Stay preserves exact old snapshot bytes");

    expect(coordinator.saveIfAllowed(store, partial, &error),
           "a completed application close flush is also a no-op after interrupted restore");
    QFile afterCloseFile(statePath);
    expect(afterCloseFile.open(QIODevice::ReadOnly), "read snapshot after completed close-wave flush");
    const QByteArray afterClose = afterCloseFile.readAll();
    afterCloseFile.close();
    expect(afterClose == before, "interrupted restore close completion cannot overwrite the old snapshot");

    coordinator.noteExplicitTabChange();
    expect(coordinator.saveIfAllowed(store, {}, &error),
           "a fresh tab operation after interruption enables an intentional empty snapshot");
    expect(store.state().openProfileIds.isEmpty() && store.state().selectedIndex == -1,
           "fresh post-interruption tab clear persists the empty workspace");
}
}

int main()
{
    orderSelectionAndMissingProfileVectors();
    duplicateAndCaptureVectors();
    startupPreferenceVectors();
    interruptedRestorePreservesSnapshotVector();
    if (failures == 0) std::cout << "PASS: workspace state restore policy vectors\n";
    return failures == 0 ? 0 : 1;
}
