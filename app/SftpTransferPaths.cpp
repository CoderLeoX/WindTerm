#include "SftpTransferPaths.h"

namespace SftpTransferPaths {

QByteArray temporaryPathForTarget(const QByteArray &targetPath, const QByteArray &temporaryLeaf)
{
    const qsizetype slash = targetPath.lastIndexOf('/');
    if (slash < 0)
        return temporaryLeaf;
    if (slash == 0)
        return QByteArray("/") + temporaryLeaf;
    return targetPath.left(slash) + '/' + temporaryLeaf;
}

bool isWithinRemotePathLimit(const QByteArray &path)
{
    return path.size() <= MaxRemotePathBytes;
}

} // namespace SftpTransferPaths
