#pragma once

#include <QByteArray>
#include <QString>

class SerialRxHexDump
{
public:
    static constexpr int BytesPerRow = 16;

    QString append(const QByteArray &bytes)
    {
        QString output;
        for (int offset = 0; offset < bytes.size(); offset += BytesPerRow) {
            const int count = qMin(BytesPerRow, bytes.size() - offset);
            const QByteArray row = bytes.mid(offset, count);
            output += formatRow(row, m_nextOffset);
            m_nextOffset += static_cast<quint64>(count);
            if (offset + count < bytes.size())
                output += QLatin1Char('\n');
        }
        return output;
    }

    void reset() { m_nextOffset = 0; }
    quint64 nextOffset() const { return m_nextOffset; }

    static QString formatRow(const QByteArray &row, quint64 offset)
    {
        QString output = QString::number(static_cast<qulonglong>(offset), 16)
                             .rightJustified(8, QLatin1Char('0')).toUpper()
                         + QStringLiteral("  ");
        for (int index = 0; index < BytesPerRow; ++index) {
            if (index < row.size()) {
                output += QStringLiteral("%1 ").arg(static_cast<uchar>(row.at(index)), 2, 16,
                                                     QLatin1Char('0')).toUpper();
            } else {
                output += QStringLiteral("   ");
            }
        }
        output += QStringLiteral(" | ");
        for (const char byte : row) {
            const uchar value = static_cast<uchar>(byte);
            output += value >= 0x20 && value <= 0x7e
                ? QChar(value) : QLatin1Char('.');
        }
        output += QStringLiteral(" |");
        return output;
    }

private:
    quint64 m_nextOffset = 0;
};
