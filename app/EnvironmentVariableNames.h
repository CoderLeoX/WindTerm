#pragma once

#include <QString>
#include <QStringList>

#include <algorithm>

inline bool environmentVariableNameLess(const QString &left, const QString &right)
{
    const int insensitive = QString::compare(left, right, Qt::CaseInsensitive);
    return insensitive != 0 ? insensitive < 0 : left < right;
}

inline QStringList sortedEnvironmentVariableNames(QStringList names)
{
    std::sort(names.begin(), names.end(), environmentVariableNameLess);
    return names;
}
