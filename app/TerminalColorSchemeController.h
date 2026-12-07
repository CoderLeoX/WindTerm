#pragma once

#include "TerminalColorScheme.h"

#include <QPointer>
#include <QSettings>
#include <QVector>

class TerminalWidget;

class TerminalColorSchemeController final
{
public:
    static QString settingsKey();

    explicit TerminalColorSchemeController(QSettings *settings = nullptr);
    QString load();
    bool setSchemeId(const QString &id);
    QString schemeId() const { return m_schemeId; }
    void registerTerminal(TerminalWidget *terminal);
    int registeredTerminalCount() const { return m_terminals.size(); }

private:
    QSettings *settings();
    void pruneDestroyedTerminals();
    QSettings *m_injectedSettings = nullptr;
    QString m_schemeId = QStringLiteral("default");
    QVector<QPointer<TerminalWidget>> m_terminals;
};
