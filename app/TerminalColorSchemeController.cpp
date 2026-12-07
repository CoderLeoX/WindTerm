#include "TerminalColorSchemeController.h"

#include "TerminalWidget.h"

QString TerminalColorSchemeController::settingsKey()
{
    return QStringLiteral("appearance.terminalColorScheme");
}

TerminalColorSchemeController::TerminalColorSchemeController(QSettings *settings)
    : m_injectedSettings(settings)
{
}

QSettings *TerminalColorSchemeController::settings()
{
    return m_injectedSettings;
}

QString TerminalColorSchemeController::load()
{
    pruneDestroyedTerminals();
    if (QSettings *injected = settings()) {
        const QString stored = injected->value(settingsKey(), m_schemeId).toString();
        m_schemeId = TerminalColorScheme::containsId(stored)
            ? stored : TerminalColorScheme::defaultScheme().id;
    } else {
        QSettings storedSettings;
        const QString stored = storedSettings.value(settingsKey(), m_schemeId).toString();
        m_schemeId = TerminalColorScheme::containsId(stored)
            ? stored : TerminalColorScheme::defaultScheme().id;
    }
    for (const QPointer<TerminalWidget> &terminal : m_terminals) {
        if (terminal)
            terminal->setColorScheme(TerminalColorScheme::byId(m_schemeId));
    }
    return m_schemeId;
}

bool TerminalColorSchemeController::setSchemeId(const QString &id)
{
    if (!TerminalColorScheme::containsId(id))
        return false;
    if (QSettings *injected = settings()) {
        injected->setValue(settingsKey(), id);
        injected->sync();
        if (injected->status() != QSettings::NoError)
            return false;
    } else {
        QSettings storedSettings;
        storedSettings.setValue(settingsKey(), id);
        storedSettings.sync();
        if (storedSettings.status() != QSettings::NoError)
            return false;
    }
    m_schemeId = id;
    pruneDestroyedTerminals();
    for (const QPointer<TerminalWidget> &terminal : m_terminals)
        terminal->setColorScheme(TerminalColorScheme::byId(m_schemeId));
    return true;
}

void TerminalColorSchemeController::pruneDestroyedTerminals()
{
    for (int i = m_terminals.size() - 1; i >= 0; --i) {
        if (!m_terminals.at(i))
            m_terminals.removeAt(i);
    }
}

void TerminalColorSchemeController::registerTerminal(TerminalWidget *terminal)
{
    if (!terminal)
        return;
    pruneDestroyedTerminals();
    for (const QPointer<TerminalWidget> &registered : m_terminals) {
        if (registered == terminal) {
            terminal->setColorScheme(TerminalColorScheme::byId(m_schemeId));
            return;
        }
    }
    m_terminals.push_back(QPointer<TerminalWidget>(terminal));
    terminal->setColorScheme(TerminalColorScheme::byId(m_schemeId));
}
