#pragma once

#include "SftpPromptCoordinator.h"
#include "SftpWorkspaceBrowserRouter.h"

#include <QSet>
#include <functional>

class SftpBrowserDialog;
class QDialog;
class QLineEdit;
class SftpSession;
class WorkspaceTab;

// Production owner for the SFTP-specific MainWindow wiring: per-tab signal
// binding, asynchronous trust/credential prompts, browser routing, and close.
class SftpWorkspaceBindings final : public QObject
{
    Q_OBJECT
public:
    using ConnectSftp = std::function<bool(WorkspaceTab *, SftpSession *)>;
    using OpeningRequestPredicate = std::function<bool(WorkspaceTab *, quint64)>;
    using ShellReadyPredicate = std::function<bool(WorkspaceTab *)>;

    explicit SftpWorkspaceBindings(QObject *parent = nullptr,
                                   OpeningRequestPredicate testPredicate = {},
                                   ShellReadyPredicate shellReadyPredicate = {});
    void bindTab(WorkspaceTab *tab);
    SftpBrowserDialog *openBrowser(WorkspaceTab *tab, const ConnectSftp &connect,
                                   bool *created = nullptr);
    SftpBrowserDialog *browserFor(const WorkspaceTab *tab) const;
    void closeTab(const WorkspaceTab *tab);
    void closeAll();
    void forget(const WorkspaceTab *tab);
    QDialog *promptForTab(const QString &tabId) const;
    QLineEdit *secretForTab(const QString &tabId) const;
    SftpWorkspaceOperationGate &operationGate() { return m_router.operationGate(); }

signals:
    void statusMessage(const QString &message);

private:
    bool requestIsOpening(WorkspaceTab *tab, quint64 requestId) const;
    bool shellIsConnected(WorkspaceTab *tab) const;
    void showHostKeyPrompt(WorkspaceTab *tab, quint64 requestId, const QString &host,
                           quint16 port, const QString &type, const QString &fingerprint);
    void showCredentialsPrompt(WorkspaceTab *tab, quint64 requestId, bool privateKey);

    QSet<QString> m_boundTabs;
    SftpPromptCoordinator m_prompts;
    SftpWorkspaceBrowserRouter m_router;
    OpeningRequestPredicate m_testRequestPredicate;
    ShellReadyPredicate m_testShellReadyPredicate;
};
