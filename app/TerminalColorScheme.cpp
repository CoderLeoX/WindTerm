#include "TerminalColorScheme.h"

namespace {

QVector<QColor> colors(const char *const (&hex)[16])
{
    QVector<QColor> result;
    result.reserve(16);
    for (const char *value : hex)
        result.push_back(QColor(QString::fromLatin1(value)));
    return result;
}

} // namespace

const QVector<TerminalColorScheme> &TerminalColorScheme::builtins()
{
    static const QVector<TerminalColorScheme> schemes = {
        {QStringLiteral("default"), QStringLiteral("Default"), QColor("#000000"), QColor("#ffffff"),
         colors({"#000000", "#cd3131", "#0dbc79", "#e5e510", "#2472c8", "#bc3fbc", "#11a8cd", "#e5e5e5",
                 "#666666", "#f14c4c", "#23d18b", "#f5f543", "#3b8eea", "#d670d6", "#29b8db", "#ffffff"})},
        {QStringLiteral("midnight"), QStringLiteral("Midnight"), QColor("#d8dee9"), QColor("#20242b"),
         colors({"#252a34", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#abb2bf",
                 "#5c6370", "#ff7a85", "#b0e890", "#f2d28d", "#79bdff", "#d995ed", "#6bc6d2", "#ffffff"})},
        {QStringLiteral("paper"), QStringLiteral("Paper"), QColor("#262626"), QColor("#f7f2e8"),
         colors({"#282828", "#b3261e", "#287a3e", "#8a6400", "#2457a7", "#7c3f91", "#176b75", "#e7dfd0",
                 "#777064", "#d13b32", "#398b4e", "#a77a08", "#376fc1", "#9653aa", "#24818b", "#ffffff"})}
    };
    return schemes;
}

const TerminalColorScheme &TerminalColorScheme::defaultScheme()
{
    return builtins().front();
}

const TerminalColorScheme &TerminalColorScheme::byId(const QString &id)
{
    for (const TerminalColorScheme &scheme : builtins()) {
        if (scheme.id == id)
            return scheme;
    }
    return defaultScheme();
}

bool TerminalColorScheme::containsId(const QString &id)
{
    for (const TerminalColorScheme &scheme : builtins()) {
        if (scheme.id == id)
            return true;
    }
    return false;
}

bool TerminalColorScheme::isValid() const
{
    if (id.isEmpty() || name.isEmpty() || !defaultForeground.isValid()
        || !defaultBackground.isValid() || ansi.size() != 16)
        return false;
    for (const QColor &color : ansi) {
        if (!color.isValid())
            return false;
    }
    return true;
}

QColor TerminalColorScheme::resolve(const TerminalColor &color, bool foreground) const
{
    if (color.kind == TerminalColor::Rgb)
        return QColor(color.red, color.green, color.blue);
    if (color.kind == TerminalColor::Default)
        return foreground ? defaultForeground : defaultBackground;

    const int index = qBound(0, color.index, 255);
    if (index < 16)
        return ansi.at(index);
    if (index < 232) {
        const int cube = index - 16;
        const int values[] = {0, 95, 135, 175, 215, 255};
        return QColor(values[cube / 36], values[(cube / 6) % 6], values[cube % 6]);
    }
    const int gray = 8 + (index - 232) * 10;
    return QColor(gray, gray, gray);
}
