#include "LegacySerialProfileMigration.h"

#include <QSerialPort>
#include <QUuid>

namespace {

bool exactInteger(const QVariant &value, int *result)
{
    if (!value.isValid() || value.userType() == QMetaType::Bool)
        return false;
    bool integerOk = false;
    bool numberOk = false;
    const int integer = value.toInt(&integerOk);
    const double number = value.toDouble(&numberOk);
    if (!integerOk || !numberOk || number != static_cast<double>(integer))
        return false;
    *result = integer;
    return true;
}

template <typename IsValid>
int readLegacyInteger(const QVariantMap &settings, const QString &key, int fallback,
                      const QString &label, QStringList *defaultedFields, IsValid isValid)
{
    if (!settings.contains(key))
        return fallback;
    int value = 0;
    if (exactInteger(settings.value(key), &value) && isValid(value))
        return value;
    defaultedFields->append(label);
    return fallback;
}

bool validBaud(int baud)
{
    return baud == 1200 || baud == 2400 || baud == 4800 || baud == 9600
        || baud == 19200 || baud == 38400 || baud == 57600 || baud == 115200
        || baud == 230400;
}

QString parityName(int value)
{
    switch (static_cast<QSerialPort::Parity>(value)) {
    case QSerialPort::NoParity: return QStringLiteral("none");
    case QSerialPort::EvenParity: return QStringLiteral("even");
    case QSerialPort::OddParity: return QStringLiteral("odd");
    case QSerialPort::SpaceParity: return QStringLiteral("space");
    case QSerialPort::MarkParity: return QStringLiteral("mark");
    }
    return QStringLiteral("none");
}

QString stopBitsName(int value)
{
    switch (static_cast<QSerialPort::StopBits>(value)) {
    case QSerialPort::OneStop: return QStringLiteral("1");
    case QSerialPort::OneAndHalfStop: return QStringLiteral("1.5");
    case QSerialPort::TwoStop: return QStringLiteral("2");
    }
    return QStringLiteral("1");
}

QString flowControlName(int value)
{
    switch (static_cast<QSerialPort::FlowControl>(value)) {
    case QSerialPort::NoFlowControl: return QStringLiteral("none");
    case QSerialPort::HardwareControl: return QStringLiteral("hardware");
    case QSerialPort::SoftwareControl: return QStringLiteral("software");
    }
    return QStringLiteral("none");
}

} // namespace

LegacySerialProfileMigration migrateLegacySerialProfile(const QVariantMap &legacySettings)
{
    LegacySerialProfileMigration result;
    SessionProfile &profile = result.profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    profile.name = legacySettings.isEmpty() ? QStringLiteral("Serial") : QStringLiteral("Imported Serial");
    profile.transport = SessionTransport::Serial;

    const QVariant portValue = legacySettings.value(QStringLiteral("serial/port"));
    const QString rawPort = portValue.toString();
    if (legacySettings.contains(QStringLiteral("serial/port"))) {
        bool hasControl = false;
        for (const QChar character : rawPort)
            hasControl = hasControl || character.category() == QChar::Other_Control;
        const bool supportedType = portValue.userType() == QMetaType::QString
            || portValue.userType() == QMetaType::QByteArray;
        if (supportedType && rawPort.toUtf8().size() <= 256 && !hasControl)
            profile.portName = rawPort;
        else
            result.defaultedFields.append(QStringLiteral("port name"));
    }

    profile.baudRate = readLegacyInteger(legacySettings, QStringLiteral("serial/baud"), 115200,
        QStringLiteral("baud rate"), &result.defaultedFields, validBaud);
    profile.dataBits = readLegacyInteger(legacySettings, QStringLiteral("serial/dataBits"), 8,
        QStringLiteral("data bits"), &result.defaultedFields, [](int value) { return value >= 5 && value <= 8; });

    const int parity = readLegacyInteger(legacySettings, QStringLiteral("serial/parity"), QSerialPort::NoParity,
        QStringLiteral("parity"), &result.defaultedFields, [](int value) {
            switch (static_cast<QSerialPort::Parity>(value)) {
            case QSerialPort::NoParity:
            case QSerialPort::EvenParity:
            case QSerialPort::OddParity:
            case QSerialPort::SpaceParity:
            case QSerialPort::MarkParity: return true;
            }
            return false;
        });
    const int stopBits = readLegacyInteger(legacySettings, QStringLiteral("serial/stopBits"), QSerialPort::OneStop,
        QStringLiteral("stop bits"), &result.defaultedFields, [](int value) {
            switch (static_cast<QSerialPort::StopBits>(value)) {
            case QSerialPort::OneStop:
            case QSerialPort::OneAndHalfStop:
            case QSerialPort::TwoStop: return true;
            }
            return false;
        });
    const int flowControl = readLegacyInteger(legacySettings, QStringLiteral("serial/flowControl"),
        QSerialPort::NoFlowControl, QStringLiteral("flow control"), &result.defaultedFields,
        [](int value) {
            switch (static_cast<QSerialPort::FlowControl>(value)) {
            case QSerialPort::NoFlowControl:
            case QSerialPort::HardwareControl:
            case QSerialPort::SoftwareControl: return true;
            }
            return false;
        });

    profile.parity = parityName(parity);
    profile.stopBits = stopBitsName(stopBits);
    profile.flowControl = flowControlName(flowControl);
    return result;
}
