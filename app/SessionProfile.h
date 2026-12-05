#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

enum class SessionTransport {
    Serial,
    RawTcp,
    Telnet,
    Ssh,
    LocalShell
};

struct SessionProfile
{
    QString id;
    QString name;
    SessionTransport transport = SessionTransport::Serial;

    QString portName;
    int baudRate = 115200;
    int dataBits = 8;
    QString parity = QStringLiteral("none");
    QString stopBits = QStringLiteral("1");
    QString flowControl = QStringLiteral("none");

    QString host;
    int port = 0;
    QString username;
    QString authMode = QStringLiteral("password");
    QString privateKeyPath;

    QString localShell;
    QString workingDirectory;
};

struct SessionCatalogData
{
    QVector<SessionProfile> profiles;
    QString selectedProfileId;
    bool legacyNetworkImportPending = false;
    QStringList legacyImportedTransports;
};

QString sessionTransportId(SessionTransport transport);
QString sessionTransportLabel(SessionTransport transport);
bool parseSessionTransport(const QString &id, SessionTransport *transport);
bool validateSessionProfile(const SessionProfile &profile, QString *error,
                            bool requireConnectable = false);
bool validateSessionCatalog(const SessionCatalogData &catalog, QString *error);
QJsonObject sessionProfileToJson(const SessionProfile &profile);
bool sessionProfileFromJson(const QJsonObject &object, SessionProfile *profile, QString *error);
