#include "../SerialRxHexDump.h"

#include <iostream>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

void vectors()
{
    SerialRxHexDump dump;
    const QString first = dump.append(QByteArray::fromHex("00417fff"));
    expect(first.startsWith(QStringLiteral("00000000  00 41 7F FF")),
           "binary bytes render with stable uppercase hex and a zero-based offset");
    expect(first.endsWith(QStringLiteral("| .A.. |")),
           "printable ASCII is shown and non-printable bytes are replaced with dots");
    expect(dump.nextOffset() == 4, "offset advances by exact received byte count");

    const QString second = dump.append(QByteArray::fromHex("4243"));
    expect(second.startsWith(QStringLiteral("00000004  42 43")),
           "offset continues across separate receive callbacks");
    expect(second.endsWith(QStringLiteral("| BC |")), "ASCII column matches the next chunk");

    QByteArray row;
    for (int value = 0; value < SerialRxHexDump::BytesPerRow + 1; ++value)
        row.append(static_cast<char>(value));
    dump.reset();
    const QString rows = dump.append(row);
    expect(rows.count(QLatin1Char('\n')) == 1,
           "long input is split into rows of at most sixteen bytes");
    expect(rows.contains(QStringLiteral("00000010  10")),
           "the final partial row uses its actual byte offset");
    expect(dump.nextOffset() == static_cast<quint64>(row.size()),
           "reset starts a fresh capture at offset zero");
}
}

int main()
{
    vectors();
    if (failures == 0)
        std::cout << "PASS: serial RX hex dump formatting and offsets\n";
    return failures == 0 ? 0 : 1;
}
