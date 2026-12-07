#include "../WorkspaceStateStore.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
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

QString id() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower(); }

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void schemaAndBoundaryVectors()
{
    const WorkspaceState empty;
    QString error;
    const QByteArray emptyBytes = WorkspaceStateStore::encode(empty, &error);
    WorkspaceState decoded;
    expect(!emptyBytes.isEmpty() && WorkspaceStateStore::decode(emptyBytes, &decoded, &error)
               && decoded.openProfileIds.isEmpty() && decoded.selectedIndex == -1,
           "empty workspace state round-trips");

    WorkspaceState state;
    for (int i = 0; i < WorkspaceStateStore::MaximumTabs; ++i)
        state.openProfileIds.append(id());
    state.selectedIndex = 5;
    expect(WorkspaceStateStore::validate(state, &error), "exact eight profile references are accepted");
    state.openProfileIds.append(id());
    expect(!WorkspaceStateStore::validate(state, &error), "ninth profile reference is rejected");

    state.openProfileIds.removeLast();
    const QString repeated = state.openProfileIds[0];
    state.openProfileIds[1] = repeated;
    expect(WorkspaceStateStore::validate(state, &error),
           "repeated profile references are accepted for multiple tabs of one profile");
    const QByteArray repeatedBytes = WorkspaceStateStore::encode(state, &error);
    expect(WorkspaceStateStore::decode(repeatedBytes, &decoded, &error)
               && decoded.openProfileIds.at(0) == decoded.openProfileIds.at(1)
               && decoded.selectedIndex == state.selectedIndex,
           "duplicate profile tabs and their selected index round-trip exactly");
    state.openProfileIds[1] = id();
    state.selectedIndex = 99;
    expect(!WorkspaceStateStore::validate(state, &error), "selected index outside open tabs is rejected");

    const QJsonObject future{{QStringLiteral("schemaVersion"), 2},
                             {QStringLiteral("openProfileIds"), QJsonArray{}},
                             {QStringLiteral("selectedIndex"), -1}};
    expect(!WorkspaceStateStore::decode(QJsonDocument(future).toJson(), &decoded, &error),
           "unknown future schema is rejected");
    const QJsonObject withSecret{{QStringLiteral("schemaVersion"), 1},
                                 {QStringLiteral("openProfileIds"), QJsonArray{}},
                                 {QStringLiteral("selectedIndex"), -1},
                                 {QStringLiteral("password"), QStringLiteral("must-not-be-stored")}};
    expect(!WorkspaceStateStore::decode(QJsonDocument(withSecret).toJson(), &decoded, &error),
           "unknown sensitive fields are rejected");
    expect(!WorkspaceStateStore::decode(QByteArray("{\"schemaVersion\":1,"), &decoded, &error),
           "truncated JSON is rejected");

    WorkspaceState sensitive{QStringList{id()}, 0};
    const QByteArray bytes = WorkspaceStateStore::encode(sensitive, &error);
    expect(!bytes.contains("password") && !bytes.contains("privateKey")
               && !bytes.contains("terminal") && !bytes.contains("output"),
           "encoded workspace state contains profile references only, no secrets or terminal data");
}

void atomicStoreVectors()
{
    QTemporaryDir dir;
    expect(dir.isValid(), "temporary config directory exists");
    const QString filePath = dir.filePath(QStringLiteral("workspace-state.json"));
    WorkspaceState original{{id(), id()}, 1};
    QByteArray originalBytes;
    {
        WorkspaceStateStore store;
        QString error;
        expect(store.open(dir.path(), &error) && store.isWritable(), "store opens writable");
        expect(store.save(original, &error), "store saves state with atomic replacement");
        originalBytes = readFile(filePath);
        WorkspaceStateStore reopened;
        expect(reopened.open(dir.path(), &error)
                   && reopened.state().openProfileIds == original.openProfileIds
                   && reopened.state().selectedIndex == original.selectedIndex,
               "stored order and selected profile round-trip");
        // The first store still owns the lock, so this second store is read-only.
        expect(!reopened.isWritable(), "concurrent reader does not acquire the write lock");
        expect(!reopened.save({}, &error) && readFile(filePath) == originalBytes,
               "write failure under lock contention preserves the existing file");
    }

    {
        WorkspaceStateStore failing([](QSaveFile &file, QString *error) {
            file.cancelWriting();
            if (error) *error = QStringLiteral("injected atomic replacement failure");
            return false;
        });
        QString error;
        expect(failing.open(dir.path(), &error), "store reopens after prior instance exits");
        WorkspaceState replacement{{id()}, 0};
        expect(!failing.save(replacement, &error) && readFile(filePath) == originalBytes,
               "failed atomic replacement leaves previous state byte-for-byte intact");
    }

    const QByteArray corrupt("{\"schemaVersion\":1,\"openProfileIds\":[");
    QFile file(filePath);
    expect(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "test installs corrupt state fixture");
    file.write(corrupt);
    file.close();
    WorkspaceStateStore corruptStore;
    QString error;
    expect(!corruptStore.open(dir.path(), &error), "corrupt state is refused");
    expect(readFile(filePath) == corrupt, "corrupt state is not overwritten on failed open");
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    schemaAndBoundaryVectors();
    atomicStoreVectors();
    if (failures == 0) std::cout << "PASS: workspace state schema and atomic store vectors\n";
    return failures == 0 ? 0 : 1;
}
