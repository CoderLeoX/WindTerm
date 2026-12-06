#pragma once

#include "ByteSession.h"

#include <QByteArray>
#include <QString>

#include <utility>

namespace SerialHexPayload {

constexpr qsizetype MaximumBytes = 4096;

inline int hexValue(QChar character)
{
    const ushort value = character.unicode();
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

inline bool parse(const QString &text, QByteArray *payload, QString *error = nullptr)
{
    if (!payload) {
        if (error) *error = QStringLiteral("No output buffer was provided.");
        return false;
    }

    QByteArray parsed;
    parsed.reserve(qMin<qsizetype>(text.size() / 2, MaximumBytes));
    int highNibble = -1;
    for (const QChar character : text) {
        const ushort value = character.unicode();
        if (value == ' ' || value == '\t' || value == '\r' || value == '\n')
            continue;

        const int digit = hexValue(character);
        if (digit < 0) {
            if (error) *error = QStringLiteral("Use hexadecimal digits 0–9 and A–F, separated by spaces.");
            return false;
        }
        if (highNibble < 0) {
            highNibble = digit;
        } else {
            parsed.append(static_cast<char>((highNibble << 4) | digit));
            highNibble = -1;
            if (parsed.size() > MaximumBytes) {
                if (error) *error = QStringLiteral("A single send is limited to 4096 bytes.");
                return false;
            }
        }
    }

    if (highNibble >= 0) {
        if (error) *error = QStringLiteral("The hexadecimal input must contain complete byte pairs.");
        return false;
    }
    if (parsed.isEmpty()) {
        if (error) *error = QStringLiteral("Enter at least one byte to send.");
        return false;
    }

    *payload = std::move(parsed);
    if (error) error->clear();
    return true;
}

inline bool send(ByteSession *session, const QString &text,
                 qsizetype *queuedBytes = nullptr, QString *error = nullptr)
{
    if (!session || !session->isConnected()) {
        if (error) *error = QStringLiteral("Connect the selected serial port before sending.");
        return false;
    }

    QByteArray payload;
    if (!parse(text, &payload, error))
        return false;
    const qint64 queued = session->sendBytes(payload);
    if (queued != payload.size()) {
        if (error && error->isEmpty())
            *error = QStringLiteral("The serial transmit queue rejected this payload.");
        return false;
    }
    if (queuedBytes) *queuedBytes = payload.size();
    if (error) error->clear();
    return true;
}

} // namespace SerialHexPayload
