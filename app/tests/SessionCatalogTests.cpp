#include "../SessionCatalogStore.h"
#include "../LegacySerialProfileMigration.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QSerialPort>
#include <QUuid>

#include <iostream>

namespace {

int failures = 0;

void expect(bool condition, const char *label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
}

SessionProfile serialProfile(const QString &name = QStringLiteral("Serial A"))
{
    SessionProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    profile.name = name;
    profile.transport = SessionTransport::Serial;
    profile.portName = QStringLiteral("/dev/ttyUSB0");
    return profile;
}

void roundTripAndSecretAllowlist()
{
    SessionCatalogData catalog;
    catalog.profiles.append(serialProfile());
    SessionProfile tcp;
    tcp.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    tcp.name = QStringLiteral("TCP A");
    tcp.transport = SessionTransport::RawTcp;
    tcp.host = QStringLiteral("example.invalid");
    tcp.port = 2222;
    catalog.profiles.append(tcp);
    SessionProfile telnet = tcp;
    telnet.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    telnet.name = QStringLiteral("Telnet A");
    telnet.transport = SessionTransport::Telnet;
    catalog.profiles.append(telnet);
    SessionProfile ssh = tcp;
    ssh.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    ssh.name = QStringLiteral("SSH A");
    ssh.transport = SessionTransport::Ssh;
    ssh.username = QStringLiteral("operator");
    ssh.authMode = QStringLiteral("privateKey");
    ssh.privateKeyPath = QStringLiteral("/home/operator/.ssh/id_ed25519");
    catalog.profiles.append(ssh);
    SessionProfile localShell;
    localShell.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    localShell.name = QStringLiteral("Local Shell A");
    localShell.transport = SessionTransport::LocalShell;
    localShell.localShell = QStringLiteral("bash");
    localShell.workingDirectory = QStringLiteral("/tmp");
    catalog.profiles.append(localShell);
    catalog.selectedProfileId = ssh.id;
    catalog.legacyNetworkImportPending = true;
    catalog.legacyImportedTransports.append(QStringLiteral("rawTcp"));

    QString error;
    const QByteArray bytes = SessionCatalogStore::encode(catalog, &error);
    expect(!bytes.isEmpty(), "encode five transport profiles");
    expect(!bytes.contains("secret-value") && !bytes.contains("private-passphrase")
               && !bytes.contains("bearer-token"), "serialized catalog contains no secret values");
    SessionCatalogData decoded;
    expect(SessionCatalogStore::decode(bytes, &decoded, &error), "decode catalog");
    expect(decoded.profiles.size() == 5 && decoded.selectedProfileId == ssh.id,
           "round-trip profile count and selection");
    expect(decoded.profiles.at(3).privateKeyPath == ssh.privateKeyPath,
           "SSH key path round-trips as non-secret metadata");
    expect(decoded.profiles.at(4).localShell == QStringLiteral("bash")
               && decoded.profiles.at(4).workingDirectory == QStringLiteral("/tmp"),
           "Local Shell profile round-trips only shell and working directory");
    expect(decoded.legacyNetworkImportPending
               && decoded.legacyImportedTransports == QStringList{QStringLiteral("rawTcp")},
           "legacy import checkpoint round-trips for idempotent retry");

    SessionProfile duplicate = decoded.profiles.first();
    duplicate.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    duplicate.name = QStringLiteral("Serial copy");
    duplicate.portName = QStringLiteral("/dev/ttyUSB1");
    decoded.profiles.append(duplicate);
    expect(decoded.profiles.first().portName == QStringLiteral("/dev/ttyUSB0")
               && decoded.profiles.last().portName == QStringLiteral("/dev/ttyUSB1"),
           "duplicate profile value copy is isolated");
}

void legacySerialMigrationVectors()
{
    QVariantMap valid;
    valid.insert(QStringLiteral("serial/port"), QStringLiteral("COM7"));
    valid.insert(QStringLiteral("serial/baud"), QStringLiteral("57600"));
    valid.insert(QStringLiteral("serial/dataBits"), 7);
    valid.insert(QStringLiteral("serial/parity"), static_cast<int>(QSerialPort::EvenParity));
    valid.insert(QStringLiteral("serial/stopBits"), static_cast<int>(QSerialPort::TwoStop));
    valid.insert(QStringLiteral("serial/flowControl"), static_cast<int>(QSerialPort::HardwareControl));
    const LegacySerialProfileMigration imported = migrateLegacySerialProfile(valid);
    expect(imported.defaultedFields.isEmpty(), "supported legacy serial values import without defaults");
    expect(imported.profile.name == QStringLiteral("Imported Serial")
               && imported.profile.portName == QStringLiteral("COM7")
               && imported.profile.baudRate == 57600 && imported.profile.dataBits == 7
               && imported.profile.parity == QStringLiteral("even")
               && imported.profile.stopBits == QStringLiteral("2")
               && imported.profile.flowControl == QStringLiteral("hardware"),
           "supported legacy serial values map to the profile fields");

    QVariantMap mixed;
    mixed.insert(QStringLiteral("serial/port"), QStringLiteral("COM8"));
    mixed.insert(QStringLiteral("serial/baud"), 57600);
    mixed.insert(QStringLiteral("serial/dataBits"), 9);
    mixed.insert(QStringLiteral("serial/parity"), static_cast<int>(QSerialPort::OddParity));
    mixed.insert(QStringLiteral("serial/stopBits"), static_cast<int>(QSerialPort::OneAndHalfStop));
    mixed.insert(QStringLiteral("serial/flowControl"), static_cast<int>(QSerialPort::SoftwareControl));
    const LegacySerialProfileMigration mixedResult = migrateLegacySerialProfile(mixed);
    expect(mixedResult.profile.portName == QStringLiteral("COM8")
               && mixedResult.profile.baudRate == 57600 && mixedResult.profile.dataBits == 8
               && mixedResult.profile.parity == QStringLiteral("odd")
               && mixedResult.profile.stopBits == QStringLiteral("1.5")
               && mixedResult.profile.flowControl == QStringLiteral("software")
               && mixedResult.defaultedFields == QStringList{QStringLiteral("data bits")},
           "mixed legacy migration preserves valid fields and defaults only invalid data bits");

    QVariantMap invalid;
    invalid.insert(QStringLiteral("serial/port"), QStringLiteral("/dev/tty\nUSB0"));
    invalid.insert(QStringLiteral("serial/baud"), QStringLiteral("115200x"));
    invalid.insert(QStringLiteral("serial/dataBits"), 9);
    invalid.insert(QStringLiteral("serial/parity"), 999);
    invalid.insert(QStringLiteral("serial/stopBits"), 0);
    invalid.insert(QStringLiteral("serial/flowControl"), QStringLiteral("invalid"));
    const LegacySerialProfileMigration fallback = migrateLegacySerialProfile(invalid);
    expect(fallback.profile.portName.isEmpty() && fallback.profile.baudRate == 115200
               && fallback.profile.dataBits == 8 && fallback.profile.parity == QStringLiteral("none")
               && fallback.profile.stopBits == QStringLiteral("1")
               && fallback.profile.flowControl == QStringLiteral("none"),
           "unsupported legacy serial values fall back independently while valid values survive");
    expect(fallback.defaultedFields == QStringList{QStringLiteral("port name"), QStringLiteral("baud rate"),
               QStringLiteral("data bits"), QStringLiteral("parity"), QStringLiteral("stop bits"),
               QStringLiteral("flow control")},
           "migration reports only unsupported fields using defaults");

    const LegacySerialProfileMigration empty = migrateLegacySerialProfile({});
    expect(empty.profile.name == QStringLiteral("Serial") && empty.profile.portName.isEmpty()
               && empty.profile.baudRate == 115200 && empty.profile.dataBits == 8
               && empty.defaultedFields.isEmpty(),
           "absent legacy settings produce clean documented defaults without warning");
}

void strictParsingAndBounds()
{
    SessionCatalogData catalog;
    catalog.profiles.append(serialProfile());
    QString error;
    QByteArray bytes = SessionCatalogStore::encode(catalog, &error);
    expect(!bytes.isEmpty(), "encode source for strict parse vectors");

    QByteArray unknown = bytes;
    unknown.replace("\"name\":\"Serial A\"", "\"name\":\"Serial A\",\"password\":\"secret-value\"");
    expect(!SessionCatalogStore::decode(unknown, &catalog, &error), "reject unknown secret field");

    QByteArray future = bytes;
    future.replace("\"schemaVersion\":2", "\"schemaVersion\":99");
    expect(!SessionCatalogStore::decode(future, &catalog, &error), "reject future schema");

    const QString duplicateId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    catalog.profiles = {serialProfile(QStringLiteral("One")), serialProfile(QStringLiteral("Two"))};
    catalog.profiles[1].id = catalog.profiles[0].id;
    expect(!validateSessionCatalog(catalog, &error), "reject duplicate UUID");
    catalog.profiles[1].id = duplicateId;
    catalog.profiles[1].name = QStringLiteral("one");
    expect(!validateSessionCatalog(catalog, &error), "reject case-insensitive duplicate name");

    catalog.profiles = {serialProfile()};
    catalog.selectedProfileId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    catalog.selectedProfileId.clear();
    expect(validateSessionCatalog(catalog, &error), "empty selection is explicit and valid");

    catalog.selectedProfileId = catalog.profiles.first().id;
    bytes = SessionCatalogStore::encode(catalog, &error);
    const QString staleId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    bytes.replace(QByteArray("\"selectedProfileId\":\"") + catalog.selectedProfileId.toUtf8() + "\"",
                  QByteArray("\"selectedProfileId\":\"") + staleId.toUtf8() + "\"");
    SessionCatalogData decoded;
    expect(SessionCatalogStore::decode(bytes, &decoded, &error)
               && decoded.selectedProfileId.isEmpty(),
           "missing selected UUID resolves to explicit no-selection");
    expect(!SessionCatalogStore::decode(QByteArray(SessionCatalogStore::MaxCatalogBytes + 1, 'x'),
                                        &catalog, &error), "reject catalog above byte cap");

    SessionCatalogData tooMany;
    for (int i = 0; i < 101; ++i) {
        SessionProfile profile = serialProfile(QStringLiteral("Profile %1").arg(i));
        profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
        tooMany.profiles.append(profile);
    }
    expect(!validateSessionCatalog(tooMany, &error), "reject more than 100 profiles");

    SessionProfile incomplete;
    incomplete.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    incomplete.name = QStringLiteral("Draft TCP");
    incomplete.transport = SessionTransport::RawTcp;
    expect(validateSessionProfile(incomplete, &error, false), "allow incomplete network draft profile");
    expect(!validateSessionProfile(incomplete, &error, true), "reject incomplete draft at connect time");
}

void schemaV1MigrationPreservesBackupAndFailureBytes()
{
    SessionCatalogData catalog;
    SessionProfile old = serialProfile(QStringLiteral("Old serial"));
    catalog.profiles.append(old);
    catalog.selectedProfileId = old.id;
    QString error;
    QByteArray v1 = SessionCatalogStore::encode(catalog, &error);
    v1.replace("\"schemaVersion\":2", "\"schemaVersion\":1");
    expect(!v1.isEmpty() && v1.contains("\"schemaVersion\":1"), "prepare legacy schema v1 fixture");

    QTemporaryDir successfulDirectory;
    const QString catalogPath = QDir(successfulDirectory.path()).filePath(QStringLiteral("profiles.json"));
    QFile oldFile(catalogPath);
    expect(oldFile.open(QIODevice::WriteOnly) && oldFile.write(v1) == v1.size(),
           "write legacy catalog fixture");
    oldFile.close();
    SessionCatalogStore migrated;
    expect(migrated.open(successfulDirectory.path(), &error), "open migrates v1 catalog to v2");
    expect(migrated.data().profiles.size() == 1 && migrated.data().profiles.first().id == old.id
               && migrated.data().selectedProfileId == old.id,
           "schema migration preserves profile identity and selected profile");
    QFile backup(QDir(successfulDirectory.path()).filePath(QStringLiteral("profiles.json.v1.bak")));
    expect(backup.open(QIODevice::ReadOnly) && backup.readAll() == v1,
           "schema migration keeps exact byte-for-byte v1 backup");
    migrated.close();
    QFile migratedFile(catalogPath);
    expect(migratedFile.open(QIODevice::ReadOnly)
               && migratedFile.readAll().contains("\"schemaVersion\":2"),
           "successful migration commits schema v2 atomically");

    QTemporaryDir failedDirectory;
    const QString failedPath = QDir(failedDirectory.path()).filePath(QStringLiteral("profiles.json"));
    QFile failedOld(failedPath);
    expect(failedOld.open(QIODevice::WriteOnly) && failedOld.write(v1) == v1.size(),
           "write second legacy fixture");
    failedOld.close();
    QFile badBackup(failedPath + QStringLiteral(".v1.bak"));
    expect(badBackup.open(QIODevice::WriteOnly) && badBackup.write("not the original") > 0,
           "write mismatched backup to force fail-closed migration");
    badBackup.close();
    SessionCatalogStore rejected;
    expect(!rejected.open(failedDirectory.path(), &error),
           "mismatched migration backup blocks catalog write");
    QFile retained(failedPath);
    expect(retained.open(QIODevice::ReadOnly) && retained.readAll() == v1,
           "migration failure retains old catalog bytes for retry or older reader");
}

void atomicStoreAndSingleWriter()
{
    QTemporaryDir temporary;
    expect(temporary.isValid(), "temporary directory available");
    const QString directory = QDir(temporary.path()).filePath(QStringLiteral("profiles"));
    SessionCatalogStore first;
    QString error;
    expect(first.open(directory, &error) && first.isWritable() && !first.hasCatalogFile(),
           "first store opens empty catalog writable");
    const auto directoryPermissions = QFileInfo(directory).permissions();
    const auto forbiddenPermissions = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
        | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    expect(!(directoryPermissions & forbiddenPermissions), "catalog directory has no group/other access");
    SessionCatalogData initial;
    const SessionProfile original = serialProfile();
    initial.profiles.append(original);
    initial.selectedProfileId = original.id;
    expect(first.commit(initial, &error), "first atomic catalog commit");
    expect(!(QFileInfo(QDir(directory).filePath(QStringLiteral("profiles.json"))).permissions()
             & forbiddenPermissions), "catalog file has no group/other access");

    SessionCatalogStore second;
    expect(second.open(directory, &error) && !second.isWritable(), "second store becomes read-only");
    SessionCatalogData conflicting = second.data();
    SessionProfile extra = serialProfile(QStringLiteral("Concurrent"));
    conflicting.profiles.append(extra);
    expect(!second.commit(conflicting, &error), "second writer cannot overwrite while lock held");

    SessionCatalogData updated = first.data();
    SessionProfile duplicate = original;
    duplicate.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    duplicate.name = QStringLiteral("Copy");
    updated.profiles.append(duplicate);
    expect(first.commit(updated, &error), "locked writer commits updated snapshot");
    second.close();
    first.close();
    SessionCatalogStore reopened;
    expect(reopened.open(directory, &error) && reopened.isWritable(), "writer lock is released and reacquired");
    expect(reopened.data().profiles.size() == 2, "reopened catalog contains latest complete revision");
}

void corruptFileIsNotOverwritten()
{
    QTemporaryDir temporary;
    const QString directory = QDir(temporary.path()).filePath(QStringLiteral("profiles"));
    QDir().mkpath(directory);
    const QString filePath = QDir(directory).filePath(QStringLiteral("profiles.json"));
    const QByteArray original("{bad json");
    QFile file(filePath);
    expect(file.open(QIODevice::WriteOnly) && file.write(original) == original.size(),
           "write corrupt input fixture");
    file.close();
    SessionCatalogStore store;
    QString error;
    expect(!store.open(directory, &error), "reject corrupt existing catalog");
    QFile preserved(filePath);
    expect(preserved.open(QIODevice::ReadOnly) && preserved.readAll() == original,
           "corrupt catalog bytes are preserved");
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    roundTripAndSecretAllowlist();
    legacySerialMigrationVectors();
    strictParsingAndBounds();
    schemaV1MigrationPreservesBackupAndFailureBytes();
    atomicStoreAndSingleWriter();
    corruptFileIsNotOverwritten();
    if (failures != 0)
        return 1;
    std::cout << "Session catalog vectors passed.\n";
    return 0;
}
