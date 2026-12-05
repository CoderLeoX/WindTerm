#pragma once

#include "SessionProfile.h"

#include <QVariantMap>

struct LegacySerialProfileMigration
{
    SessionProfile profile;
    QStringList defaultedFields;
};

LegacySerialProfileMigration migrateLegacySerialProfile(const QVariantMap &legacySettings);
