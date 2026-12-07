#pragma once

#include "TerminalModel.h"

#include <QColor>
#include <QString>
#include <QVector>

class TerminalColorScheme final
{
public:
    QString id;
    QString name;
    QColor defaultForeground;
    QColor defaultBackground;
    QVector<QColor> ansi;

    QColor resolve(const TerminalColor &color, bool foreground) const;
    bool isValid() const;

    static const QVector<TerminalColorScheme> &builtins();
    static const TerminalColorScheme &defaultScheme();
    static const TerminalColorScheme &byId(const QString &id);
    static bool containsId(const QString &id);
};
