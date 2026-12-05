#pragma once

#include <QByteArray>

namespace SftpTransferPaths {

constexpr int MaxRemotePathBytes = 16 * 1024;

// Place a generated leaf beside a target while preserving the server's raw path bytes.
QByteArray temporaryPathForTarget(const QByteArray &targetPath, const QByteArray &temporaryLeaf);
bool isWithinRemotePathLimit(const QByteArray &path);

} // namespace SftpTransferPaths
