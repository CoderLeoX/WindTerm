#pragma once

#include "SftpWorkspaceOperationGate.h"

#include <QHash>
#include <QObject>
#include <QPointer>

class SftpBrowserDialog;
class WorkspaceTab;

// The same per-tab SFTP routing used by MainWindow and the offscreen
// integration vectors. Browser and SftpSession ownership remain tab-local.
class SftpWorkspaceBrowserRouter final : public QObject
{
    Q_OBJECT
public:
    explicit SftpWorkspaceBrowserRouter(QObject *parent = nullptr);
    SftpBrowserDialog *openForTab(WorkspaceTab *tab, bool *created = nullptr);
    SftpBrowserDialog *dialogFor(const WorkspaceTab *tab) const;
    void closeForTab(const WorkspaceTab *tab);
    void closeAll();
    void forget(const WorkspaceTab *tab);
    SftpWorkspaceOperationGate &operationGate() { return m_gate; }

private:
    QHash<QString, QPointer<SftpBrowserDialog>> m_dialogs;
    SftpWorkspaceOperationGate m_gate;
};
