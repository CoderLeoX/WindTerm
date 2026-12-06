#pragma once

#include "ByteSession.h"

#include <QByteArray>
#include <QString>

#include <utility>

namespace SerialTextPayload {

constexpr qsizetype MaximumBytes = 4096;

enum class LineEnding { None, CR, LF, CRLF };

inline bool encode(const QString &text, LineEnding ending, QByteArray *payload,
                   QString *error = nullptr)
{
    if (!payload) {
        if (error) *error = QStringLiteral("No output buffer was provided.");
        return false;
    }
    if (text.isEmpty()) {
        if (error) *error = QStringLiteral("Enter text to send.");
        return false;
    }

    QByteArray encoded = text.toUtf8();
    switch (ending) {
    case LineEnding::None: break;
    case LineEnding::CR: encoded.append('\r'); break;
    case LineEnding::LF: encoded.append('\n'); break;
    case LineEnding::CRLF: encoded.append("\r\n", 2); break;
    }
    if (encoded.size() > MaximumBytes) {
        if (error) *error = QStringLiteral("A single send is limited to 4096 UTF-8 bytes including its line ending.");
        return false;
    }
    *payload = std::move(encoded);
    if (error) error->clear();
    return true;
}

inline bool send(ByteSession *session, const QString &text, LineEnding ending,
                 qsizetype *queuedBytes = nullptr, QString *error = nullptr)
{
    if (!session || !session->isConnected()) {
        if (error) *error = QStringLiteral("Connect the selected serial port before sending.");
        return false;
    }
    QByteArray payload;
    if (!encode(text, ending, &payload, error))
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

} // namespace SerialTextPayload
