#pragma once

#include <QSettings>

namespace TerminalMiddleClickPaste {

inline constexpr auto SettingsKey = "input.middleClickPaste";

inline bool loadEnabled(QSettings &settings)
{
    return settings.value(QLatin1String(SettingsKey), false).toBool();
}

inline bool saveEnabled(QSettings &settings, bool enabled)
{
    settings.setValue(QLatin1String(SettingsKey), enabled);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

inline bool shouldRequest(bool preferenceEnabled, bool inputActive,
                          bool mouseReportingAccepted, bool clipboardEmpty)
{
    return preferenceEnabled && inputActive && !mouseReportingAccepted && !clipboardEmpty;
}

} // namespace TerminalMiddleClickPaste
