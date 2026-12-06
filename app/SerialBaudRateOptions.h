#pragma once

#include <QComboBox>
#include <QIntValidator>
#include <QLineEdit>

#include <limits>

namespace SerialBaudRateOptions {

inline void configure(QComboBox *combo)
{
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    for (const int rate : {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200,
                           230400, 250000, 460800, 500000, 576000, 921600,
                           1000000, 1500000, 2000000, 3000000, 4000000})
        combo->addItem(QString::number(rate), rate);
    combo->lineEdit()->setValidator(new QIntValidator(1, std::numeric_limits<int>::max(), combo->lineEdit()));
    combo->setToolTip(QStringLiteral(
        "Choose a preset or enter any positive 32-bit baud rate. The serial adapter and driver must support it."));
}

inline void select(QComboBox *combo, int rate)
{
    const int index = combo->findData(rate);
    if (index >= 0)
        combo->setCurrentIndex(index);
    else
        combo->setCurrentText(QString::number(rate));
}

inline int value(const QComboBox *combo)
{
    bool ok = false;
    const int rate = combo->currentText().toInt(&ok);
    return ok ? rate : 0;
}

} // namespace SerialBaudRateOptions
