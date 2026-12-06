#include "../SerialHexPayload.h"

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

void parseVectors()
{
    QByteArray payload;
    QString error;
    expect(SerialHexPayload::parse(QStringLiteral("00 ff 80 41"), &payload, &error)
               && payload == QByteArray::fromHex("00ff8041") && error.isEmpty(),
           "space-separated mixed-case bytes preserve exact binary values");
    expect(SerialHexPayload::parse(QStringLiteral("A0b1\tC2\n"), &payload, &error)
               && payload == QByteArray::fromHex("a0b1c2"),
           "contiguous digits and ASCII whitespace are accepted");

    expect(!SerialHexPayload::parse(QStringLiteral(" \t\r\n"), &payload, &error)
               && error.contains(QStringLiteral("at least one byte")),
           "empty input is rejected with guidance");
    expect(!SerialHexPayload::parse(QStringLiteral("0A 1"), &payload, &error)
               && error.contains(QStringLiteral("complete byte pairs")),
           "odd nibble count is rejected");
    expect(!SerialHexPayload::parse(QStringLiteral("0x41"), &payload, &error)
               && error.contains(QStringLiteral("hexadecimal digits")),
           "non-hex prefixes and punctuation are rejected");

    const QString maximumPayload = QStringLiteral("00 ").repeated(
        static_cast<int>(SerialHexPayload::MaximumBytes + 1));
    expect(!SerialHexPayload::parse(maximumPayload, &payload, &error)
               && error.contains(QStringLiteral("limited to 4096 bytes")),
           "payload above the per-send limit is rejected");
}
}

int main()
{
    parseVectors();
    if (failures == 0)
        std::cout << "PASS: serial hex payload parsing and bounds\n";
    return failures == 0 ? 0 : 1;
}
