#include "../SerialBaudRateOptions.h"

#include <QApplication>
#include <QComboBox>
#include <QIntValidator>
#include <QLineEdit>

#include <limits>
#include <iostream>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (condition)
        return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}
}

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);

    QComboBox baud;
    SerialBaudRateOptions::configure(&baud);
    expect(baud.isEditable(), "baud selector accepts custom values");
    expect(baud.findData(921600) >= 0 && baud.findData(4000000) >= 0,
           "common high-speed presets are present");

    SerialBaudRateOptions::select(&baud, 921600);
    expect(baud.currentText() == QStringLiteral("921600")
               && SerialBaudRateOptions::value(&baud) == 921600,
           "preset selection round-trips through the profile value helper");

    constexpr int customRate = 1234567;
    SerialBaudRateOptions::select(&baud, customRate);
    expect(baud.currentText() == QString::number(customRate)
               && SerialBaudRateOptions::value(&baud) == customRate,
           "custom positive rate survives profile loading and form conversion");

    SerialBaudRateOptions::select(&baud, std::numeric_limits<int>::max());
    expect(SerialBaudRateOptions::value(&baud) == std::numeric_limits<int>::max(),
           "maximum positive signed 32-bit rate is representable");

    QString overflow = QStringLiteral("2147483648");
    int cursor = overflow.size();
    const auto *validator = qobject_cast<const QIntValidator *>(baud.lineEdit()->validator());
    expect(validator && validator->validate(overflow, cursor) != QValidator::Acceptable,
           "value beyond signed 32-bit range is rejected by the input validator");

    if (failures == 0)
        std::cout << "PASS: editable baud presets, custom-rate round trip, and integer bounds\n";
    return failures == 0 ? 0 : 1;
}
