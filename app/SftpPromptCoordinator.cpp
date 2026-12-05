#include "SftpPromptCoordinator.h"

#include "WorkspaceTab.h"

#include <QDialog>
#include <QLineEdit>
#include <QString>

SftpPromptCoordinator::SftpPromptCoordinator(QObject *parent)
    : QObject(parent)
{
}

void SftpPromptCoordinator::bindTab(WorkspaceTab *tab)
{
    if (!tab)
        return;
    connect(tab, &WorkspaceTab::sftpStateChanged, this,
            [this](WorkspaceTab *owner, quint64 requestId, const QString &state) {
        const QString id = owner->id();
        const auto it = m_prompts.constFind(id);
        if (it == m_prompts.cend())
            return;
        if (it->requestId != requestId || state != QStringLiteral("Opening"))
            closeForTab(id);
    });
    connect(tab, &WorkspaceTab::sftpErrorOccurred, this,
            [this](WorkspaceTab *owner, quint64 requestId, const QString &) {
        closeForRequest(owner->id(), requestId);
    });
    connect(tab, &WorkspaceTab::closing, this,
            [this](WorkspaceTab *owner) { closeForTab(owner->id()); });
}

void SftpPromptCoordinator::trackPrompt(const QString &tabId, quint64 requestId,
                                        QDialog *dialog, QLineEdit *secretField)
{
    if (tabId.isEmpty() || !dialog)
        return;
    dismiss(tabId);
    m_prompts.insert(tabId, Prompt{requestId, dialog, secretField});
    connect(dialog, &QDialog::finished, this, [this, tabId, dialog, secretField] {
        clearSecret(secretField);
        const auto it = m_prompts.find(tabId);
        if (it != m_prompts.end() && it->dialog == dialog)
            m_prompts.erase(it);
    });
}

void SftpPromptCoordinator::closeForRequest(const QString &tabId, quint64 requestId)
{
    const auto it = m_prompts.constFind(tabId);
    if (it != m_prompts.cend() && it->requestId == requestId)
        dismiss(tabId);
}

void SftpPromptCoordinator::closeForTab(const QString &tabId)
{
    dismiss(tabId);
}

void SftpPromptCoordinator::closeAll()
{
    const auto tabIds = m_prompts.keys();
    for (const QString &tabId : tabIds)
        dismiss(tabId);
}

QDialog *SftpPromptCoordinator::promptForTab(const QString &tabId) const
{
    return m_prompts.value(tabId).dialog.data();
}

QLineEdit *SftpPromptCoordinator::secretForTab(const QString &tabId) const
{
    return m_prompts.value(tabId).secret.data();
}

quint64 SftpPromptCoordinator::requestForTab(const QString &tabId) const
{
    return m_prompts.value(tabId).requestId;
}

void SftpPromptCoordinator::clearSecret(QLineEdit *secret)
{
    if (!secret)
        return;
    QString value = secret->text();
    value.fill(QChar(u'\0'));
    secret->clear();
}

void SftpPromptCoordinator::dismiss(const QString &tabId)
{
    auto it = m_prompts.find(tabId);
    if (it == m_prompts.end())
        return;
    Prompt prompt = it.value();
    m_prompts.erase(it);
    clearSecret(prompt.secret);
    if (prompt.dialog)
        prompt.dialog->close();
}
