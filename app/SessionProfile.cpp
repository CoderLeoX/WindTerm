#include "SessionProfile.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QUuid>
#include <QSet>

namespace {

bool boundedUtf8(const QString &value, qsizetype maxBytes)
{
    return value.toUtf8().size() <= maxBytes;
}

bool hasControl(const QString &value)
{
    for (const QChar ch : value) {
        if (ch.isNull() || ch.category() == QChar::Other_Control)
            return true;
    }
    return false;
}

bool exactKeys(const QJsonObject &object, const QSet<QString> &allowed, QString *error)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!allowed.contains(it.key())) {
            if (error)
                *error = QStringLiteral("Unknown catalog field: %1").arg(it.key());
            return false;
        }
    }
    return true;
}

bool stringField(const QJsonObject &object, const QString &key, QString *value,
                 bool required, QString *error)
{
    const QJsonValue json = object.value(key);
    if (!json.isString()) {
        if (!required && json.isUndefined()) {
            value->clear();
            return true;
        }
        if (error)
            *error = QStringLiteral("Catalog field '%1' must be a string.").arg(key);
        return false;
    }
    *value = json.toString();
    return true;
}

bool intField(const QJsonObject &object, const QString &key, int *value, QString *error)
{
    const QJsonValue json = object.value(key);
    if (!json.isDouble() || json.toDouble() != static_cast<double>(json.toInt())) {
        if (error)
            *error = QStringLiteral("Catalog field '%1' must be an integer.").arg(key);
        return false;
    }
    *value = json.toInt();
    return true;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[1-8][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$"));
    return pattern.match(id).hasMatch();
}

} // namespace

QString sessionTransportId(SessionTransport transport)
{
    switch (transport) {
    case SessionTransport::Serial: return QStringLiteral("serial");
    case SessionTransport::RawTcp: return QStringLiteral("rawTcp");
    case SessionTransport::Telnet: return QStringLiteral("telnet");
    case SessionTransport::Ssh: return QStringLiteral("ssh");
    case SessionTransport::LocalShell: return QStringLiteral("localShell");
    }
    return {};
}

QString sessionTransportLabel(SessionTransport transport)
{
    switch (transport) {
    case SessionTransport::Serial: return QStringLiteral("Serial");
    case SessionTransport::RawTcp: return QStringLiteral("Raw TCP");
    case SessionTransport::Telnet: return QStringLiteral("Telnet");
    case SessionTransport::Ssh: return QStringLiteral("SSH");
    case SessionTransport::LocalShell: return QStringLiteral("Local Shell");
    }
    return QStringLiteral("Unknown");
}

bool parseSessionTransport(const QString &id, SessionTransport *transport)
{
    if (id == QStringLiteral("serial")) *transport = SessionTransport::Serial;
    else if (id == QStringLiteral("rawTcp")) *transport = SessionTransport::RawTcp;
    else if (id == QStringLiteral("telnet")) *transport = SessionTransport::Telnet;
    else if (id == QStringLiteral("ssh")) *transport = SessionTransport::Ssh;
    else if (id == QStringLiteral("localShell")) *transport = SessionTransport::LocalShell;
    else return false;
    return true;
}

bool validateSessionProfile(const SessionProfile &profile, QString *error, bool requireConnectable)
{
    if (sessionTransportId(profile.transport).isEmpty()) {
        if (error) *error = QStringLiteral("Profile transport is invalid.");
        return false;
    }
    if (!validId(profile.id)) {
        if (error) *error = QStringLiteral("Profile ID must be a canonical lowercase UUID.");
        return false;
    }
    if (profile.name.trimmed().isEmpty() || hasControl(profile.name) || !boundedUtf8(profile.name, 128)) {
        if (error) *error = QStringLiteral("Profile name must be 1–128 UTF-8 bytes without control characters.");
        return false;
    }
    if (profile.transport == SessionTransport::Serial) {
        if (!boundedUtf8(profile.portName, 256) || hasControl(profile.portName)) {
            if (error) *error = QStringLiteral("Serial port name exceeds 256 UTF-8 bytes or contains controls.");
            return false;
        }
        const bool baudOk = profile.baudRate == 1200 || profile.baudRate == 2400
            || profile.baudRate == 4800 || profile.baudRate == 9600 || profile.baudRate == 19200
            || profile.baudRate == 38400 || profile.baudRate == 57600 || profile.baudRate == 115200
            || profile.baudRate == 230400;
        if (!baudOk || profile.dataBits < 5 || profile.dataBits > 8
            || (profile.parity != QStringLiteral("none") && profile.parity != QStringLiteral("even")
                && profile.parity != QStringLiteral("odd") && profile.parity != QStringLiteral("space")
                && profile.parity != QStringLiteral("mark"))
            || (profile.stopBits != QStringLiteral("1") && profile.stopBits != QStringLiteral("1.5")
                && profile.stopBits != QStringLiteral("2"))
            || (profile.flowControl != QStringLiteral("none")
                && profile.flowControl != QStringLiteral("hardware")
                && profile.flowControl != QStringLiteral("software"))) {
            if (error) *error = QStringLiteral("Serial profile has an unsupported baud rate or framing value.");
            return false;
        }
        if (requireConnectable && profile.portName.isEmpty()) {
            if (error) *error = QStringLiteral("Select a serial port before connecting.");
            return false;
        }
    } else if (profile.transport == SessionTransport::LocalShell) {
        static const QSet<QString> shells{QStringLiteral("bash"), QStringLiteral("zsh"),
                                          QStringLiteral("pwsh"), QStringLiteral("cmd"),
                                          QStringLiteral("powershell")};
        if (!shells.contains(profile.localShell) || !boundedUtf8(profile.workingDirectory, 4096)
            || hasControl(profile.workingDirectory)) {
            if (error) *error = QStringLiteral("Local Shell profile has an unsupported shell or invalid working directory.");
            return false;
        }
    } else {
        if ((requireConnectable && profile.host.trimmed().isEmpty())
            || !boundedUtf8(profile.host, 255) || hasControl(profile.host)) {
            if (error) *error = QStringLiteral("Host must be nonempty, at most 255 UTF-8 bytes, and contain no controls.");
            return false;
        }
        if (profile.port < 0 || profile.port > 65535
            || (requireConnectable && profile.port == 0)) {
            if (error) *error = QStringLiteral("Port must be between 1 and 65535 before connecting.");
            return false;
        }
        if (profile.transport == SessionTransport::Ssh) {
            if ((requireConnectable && profile.username.trimmed().isEmpty())
                || !boundedUtf8(profile.username, 256) || hasControl(profile.username)
                || (profile.authMode != QStringLiteral("password")
                    && profile.authMode != QStringLiteral("privateKey"))
                || !boundedUtf8(profile.privateKeyPath, 4096) || hasControl(profile.privateKeyPath)) {
                if (error) *error = QStringLiteral("SSH profile has invalid username, auth mode, or key path.");
                return false;
            }
            if (requireConnectable && profile.authMode == QStringLiteral("privateKey")
                && profile.privateKeyPath.trimmed().isEmpty()) {
                if (error) *error = QStringLiteral("Choose a private-key path before connecting.");
                return false;
            }
        }
    }
    return true;
}

bool validateSessionCatalog(const SessionCatalogData &catalog, QString *error)
{
    if (catalog.profiles.size() > 100) {
        if (error) *error = QStringLiteral("A catalog may contain at most 100 profiles.");
        return false;
    }
    QSet<QString> ids;
    QSet<QString> names;
    for (const SessionProfile &profile : catalog.profiles) {
        if (!validateSessionProfile(profile, error))
            return false;
        if (ids.contains(profile.id)) {
            if (error) *error = QStringLiteral("Catalog contains a duplicate profile UUID.");
            return false;
        }
        ids.insert(profile.id);
        const QString foldedName = profile.name.trimmed().toCaseFolded();
        if (names.contains(foldedName)) {
            if (error) *error = QStringLiteral("Profile names must be unique, ignoring case.");
            return false;
        }
        names.insert(foldedName);
    }
    if (!catalog.selectedProfileId.isEmpty() && !ids.contains(catalog.selectedProfileId)) {
        if (error) *error = QStringLiteral("Selected profile ID must exist or be empty.");
        return false;
    }
    QSet<QString> imported;
    if (catalog.legacyImportedTransports.size() > 3) {
        if (error) *error = QStringLiteral("Legacy import state exceeds the network transport limit.");
        return false;
    }
    for (const QString &transport : catalog.legacyImportedTransports) {
        SessionTransport parsed;
        if (!parseSessionTransport(transport, &parsed) || parsed == SessionTransport::Serial
            || parsed == SessionTransport::LocalShell
            || imported.contains(transport)) {
            if (error) *error = QStringLiteral("Legacy-import state contains an invalid transport.");
            return false;
        }
        imported.insert(transport);
    }
    return true;
}

QJsonObject sessionProfileToJson(const SessionProfile &profile)
{
    QJsonObject object{{QStringLiteral("id"), profile.id},
                       {QStringLiteral("name"), profile.name},
                       {QStringLiteral("transport"), sessionTransportId(profile.transport)}};
    if (profile.transport == SessionTransport::Serial) {
        object.insert(QStringLiteral("portName"), profile.portName);
        object.insert(QStringLiteral("baudRate"), profile.baudRate);
        object.insert(QStringLiteral("dataBits"), profile.dataBits);
        object.insert(QStringLiteral("parity"), profile.parity);
        object.insert(QStringLiteral("stopBits"), profile.stopBits);
        object.insert(QStringLiteral("flowControl"), profile.flowControl);
    } else if (profile.transport == SessionTransport::LocalShell) {
        object.insert(QStringLiteral("localShell"), profile.localShell);
        object.insert(QStringLiteral("workingDirectory"), profile.workingDirectory);
    } else {
        object.insert(QStringLiteral("host"), profile.host);
        object.insert(QStringLiteral("port"), profile.port);
        if (profile.transport == SessionTransport::Ssh) {
            object.insert(QStringLiteral("username"), profile.username);
            object.insert(QStringLiteral("authMode"), profile.authMode);
            object.insert(QStringLiteral("privateKeyPath"), profile.privateKeyPath);
        }
    }
    return object;
}

bool sessionProfileFromJson(const QJsonObject &object, SessionProfile *profile, QString *error)
{
    QString transportId;
    if (!stringField(object, QStringLiteral("id"), &profile->id, true, error)
        || !stringField(object, QStringLiteral("name"), &profile->name, true, error)
        || !stringField(object, QStringLiteral("transport"), &transportId, true, error)
        || !parseSessionTransport(transportId, &profile->transport)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Profile transport is unknown.");
        return false;
    }

    QSet<QString> keys{QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("transport")};
    if (profile->transport == SessionTransport::Serial) {
        keys.unite({QStringLiteral("portName"), QStringLiteral("baudRate"), QStringLiteral("dataBits"),
                    QStringLiteral("parity"), QStringLiteral("stopBits"), QStringLiteral("flowControl")});
        if (!exactKeys(object, keys, error)
            || !stringField(object, QStringLiteral("portName"), &profile->portName, true, error)
            || !intField(object, QStringLiteral("baudRate"), &profile->baudRate, error)
            || !intField(object, QStringLiteral("dataBits"), &profile->dataBits, error)
            || !stringField(object, QStringLiteral("parity"), &profile->parity, true, error)
            || !stringField(object, QStringLiteral("stopBits"), &profile->stopBits, true, error)
            || !stringField(object, QStringLiteral("flowControl"), &profile->flowControl, true, error))
            return false;
    } else if (profile->transport == SessionTransport::LocalShell) {
        keys.unite({QStringLiteral("localShell"), QStringLiteral("workingDirectory")});
        if (!exactKeys(object, keys, error)
            || !stringField(object, QStringLiteral("localShell"), &profile->localShell, true, error)
            || !stringField(object, QStringLiteral("workingDirectory"), &profile->workingDirectory, true, error))
            return false;
    } else {
        keys.unite({QStringLiteral("host"), QStringLiteral("port")});
        if (profile->transport == SessionTransport::Ssh)
            keys.unite({QStringLiteral("username"), QStringLiteral("authMode"), QStringLiteral("privateKeyPath")});
        if (!exactKeys(object, keys, error)
            || !stringField(object, QStringLiteral("host"), &profile->host, true, error)
            || !intField(object, QStringLiteral("port"), &profile->port, error))
            return false;
        if (profile->transport == SessionTransport::Ssh
            && (!stringField(object, QStringLiteral("username"), &profile->username, true, error)
                || !stringField(object, QStringLiteral("authMode"), &profile->authMode, true, error)
                || !stringField(object, QStringLiteral("privateKeyPath"), &profile->privateKeyPath, true, error)))
            return false;
    }
    return validateSessionProfile(*profile, error);
}
