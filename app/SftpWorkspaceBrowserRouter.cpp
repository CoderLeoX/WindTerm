#include "SftpWorkspaceBrowserRouter.h"

#include "SftpBrowserDialog.h"
#include "WorkspaceTab.h"

#include <utility>

SftpWorkspaceBrowserRouter::SftpWorkspaceBrowserRouter(QObject *parent)
    : QObject(parent)
{
}

SftpBrowserDialog *SftpWorkspaceBrowserRouter::openForTab(WorkspaceTab *tab, bool *created)
{
    if (created)
        *created = false;
    if (!tab || tab->profile().transport != SessionTransport::Ssh
        || tab->isClosing() || tab->isRetired())
        return nullptr;
    if (SftpBrowserDialog *existing = dialogFor(tab))
        return existing;
    SftpSession *session = tab->ensureSftpSession();
    if (!session)
        return nullptr;

    const QString tabId = tab->id();
    auto *dialog = new SftpBrowserDialog(session, &m_gate, tabId, tab->terminal());
    m_dialogs.insert(tabId, dialog);
    connect(dialog, &QObject::destroyed, this, [this, tabId] {
        const auto it = m_dialogs.find(tabId);
        if (it != m_dialogs.end() && it.value().isNull())
            m_dialogs.erase(it);
    });
    connect(tab, &WorkspaceTab::closing, dialog, [dialog] { dialog->close(); });
    connect(tab, &WorkspaceTab::shutdownCompleted, dialog,
            [tab, dialog](WorkspaceTab *, QObject *owner) {
        if (owner == tab->sftpSession())
            dialog->finishAfterShutdown();
    });
    if (created)
        *created = true;
    return dialog;
}

SftpBrowserDialog *SftpWorkspaceBrowserRouter::dialogFor(const WorkspaceTab *tab) const
{
    return tab ? m_dialogs.value(tab->id()).data() : nullptr;
}

void SftpWorkspaceBrowserRouter::closeForTab(const WorkspaceTab *tab)
{
    if (SftpBrowserDialog *dialog = dialogFor(tab))
        dialog->close();
}

void SftpWorkspaceBrowserRouter::closeAll()
{
    for (const auto &dialog : std::as_const(m_dialogs))
        if (dialog)
            dialog->close();
}

void SftpWorkspaceBrowserRouter::forget(const WorkspaceTab *tab)
{
    if (tab)
        m_dialogs.remove(tab->id());
}
