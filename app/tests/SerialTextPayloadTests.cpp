#include "../SerialTextPayload.h"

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
    QByteArray payload;
    QString error;
    expect(SerialTextPayload::encode(QStringLiteral("AT"), SerialTextPayload::LineEnding::None,
                                     &payload, &error)
               && payload == QByteArray("AT") && error.isEmpty(),
           "no ending preserves the UTF-8 command bytes");
    expect(SerialTextPayload::encode(QStringLiteral("AT"), SerialTextPayload::LineEnding::CR,
                                     &payload)
               && payload == QByteArray("AT\r", 3), "CR ending is exact");
    expect(SerialTextPayload::encode(QStringLiteral("AT"), SerialTextPayload::LineEnding::LF,
                                     &payload)
               && payload == QByteArray("AT\n", 3), "LF ending is exact");
    expect(SerialTextPayload::encode(QStringLiteral("AT"), SerialTextPayload::LineEnding::CRLF,
                                     &payload)
               && payload == QByteArray("AT\r\n", 4), "CRLF ending is exact");
    expect(SerialTextPayload::encode(QStringLiteral("温度?"), SerialTextPayload::LineEnding::None,
                                     &payload)
               && payload == QStringLiteral("温度?").toUtf8(), "Unicode text is sent as UTF-8");
    expect(!SerialTextPayload::encode(QString(), SerialTextPayload::LineEnding::CR, &payload, &error)
               && error.contains(QStringLiteral("Enter text")), "empty commands are rejected");
    expect(SerialTextPayload::encode(QString(SerialTextPayload::MaximumBytes - 2, QLatin1Char('x')),
                                     SerialTextPayload::LineEnding::CRLF, &payload)
               && payload.size() == SerialTextPayload::MaximumBytes,
           "payload limit includes the selected line ending");
    expect(!SerialTextPayload::encode(QString(SerialTextPayload::MaximumBytes, QLatin1Char('x')),
                                      SerialTextPayload::LineEnding::CRLF, &payload, &error)
               && error.contains(QStringLiteral("4096")), "oversized encoded commands are rejected");
}
}

int main()
{
    vectors();
    if (failures == 0)
        std::cout << "PASS: serial text payload and line-ending vectors\n";
    return failures == 0 ? 0 : 1;
}
