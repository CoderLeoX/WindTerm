#include "SftpWorkspaceBindings.h"

#include "SftpBrowserDialog.h"
#include "SftpSession.h"
#include "WorkspaceTab.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <memory>
#include <utility>

SftpWorkspaceBindings::SftpWorkspaceBindings(QObject *parent,
                                             OpeningRequestPredicate testPredicate,
                                             ShellReadyPredicate shellReadyPredicate)
    : QObject(parent), m_prompts(), m_router(),
      m_testRequestPredicate(std::move(testPredicate)),
      m_testShellReadyPredicate(std::move(shellReadyPredicate))
{
}

void SftpWorkspaceBindings::bindTab(WorkspaceTab *tab)
{
    if (!tab || m_boundTabs.contains(tab->id()))
        return;
    m_boundTabs.insert(tab->id());
    m_prompts.bindTab(tab);
    connect(tab, &WorkspaceTab::sftpHostKeyRequested, this,
            [this](WorkspaceTab *owner, quint64 id, const QString &host, quint16 port,
                   const QString &type, const QString &fingerprint) {
        showHostKeyPrompt(owner, id, host, port, type, fingerprint);
    });
    connect(tab, &WorkspaceTab::sftpCredentialsRequested, this,
            [this](WorkspaceTab *owner, quint64 id, bool privateKey) {
        showCredentialsPrompt(owner, id, privateKey);
    });
    connect(tab, &WorkspaceTab::sftpErrorOccurred, this,
            [this](WorkspaceTab *owner, quint64 id, const QString &message) {
        emit statusMessage(QStringLiteral("SFTP %1: %2").arg(owner->profile().name, message));
        m_prompts.closeForRequest(owner->id(), id);
    });
    connect(tab, &WorkspaceTab::sftpStateChanged, this,
            [this](WorkspaceTab *owner, quint64 id, const QString &state) {
        SftpSession *session = owner->sftpSession();
        if (!session || session->requestId() != id)
            return;
        SftpBrowserDialog *dialog = browserFor(owner);
        if (state == QStringLiteral("Connected") && dialog)
            dialog->onSftpConnected();
        if (state == QStringLiteral("Error") || state == QStringLiteral("Disconnected")
            || state == QStringLiteral("Cancelled")) {
            if (dialog)
                dialog->close();
        } else if (owner->isClosing() && dialog) {
            dialog->close();
        }
    });
    connect(tab, &WorkspaceTab::stateChanged, this,
            [this, tab](WorkspaceTab *, ByteSession *session, const QString &state) {
        const bool ended = state == QStringLiteral("Disconnected")
            || state == QStringLiteral("Error") || state == QStringLiteral("Cancelled");
        if (session == tab->sshSession() && ended)
            closeTab(tab);
    });
    connect(tab, &WorkspaceTab::closing, this,
            [this](WorkspaceTab *owner) { closeTab(owner); });
    connect(tab, &WorkspaceTab::retired, this,
            [this](WorkspaceTab *owner) { forget(owner); });
}

SftpBrowserDialog *SftpWorkspaceBindings::openBrowser(WorkspaceTab *tab,
                                                       const ConnectSftp &connect,
                                                       bool *created)
{
    if (created)
        *created = false;
    if (!shellIsConnected(tab)) {
        emit statusMessage(QStringLiteral("Connect the SSH shell before opening its SFTP browser."));
        return nullptr;
    }
    bindTab(tab);
    bool wasCreated = false;
    SftpBrowserDialog *dialog = m_router.openForTab(tab, &wasCreated);
    SftpSession *session = tab->sftpSession();
    if (!dialog || !session) {
        emit statusMessage(QStringLiteral("Could not create this tab's SFTP browser/session."));
        return nullptr;
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    if (!wasCreated) {
        if (session->isConnected())
            return dialog;
        if (session->isOpening() || session->sessionState() == QStringLiteral("Closing"))
            return dialog;
        if (connect && !connect(tab, session))
            emit statusMessage(QStringLiteral("Could not retry the independent SFTP connection."));
        return dialog;
    }
    if (created)
        *created = true;
    if (session->isConnected()) {
        dialog->onSftpConnected();
        return dialog;
    }
    if (!connect || !connect(tab, session))
        emit statusMessage(QStringLiteral("Could not start the independent SFTP connection."));
    return dialog;
}

SftpBrowserDialog *SftpWorkspaceBindings::browserFor(const WorkspaceTab *tab) const
{
    return m_router.dialogFor(tab);
}

void SftpWorkspaceBindings::closeTab(const WorkspaceTab *tab)
{
    if (!tab)
        return;
    m_prompts.closeForTab(tab->id());
    m_router.closeForTab(tab);
}

void SftpWorkspaceBindings::closeAll()
{
    m_prompts.closeAll();
    m_router.closeAll();
}

void SftpWorkspaceBindings::forget(const WorkspaceTab *tab)
{
    if (!tab)
        return;
    m_prompts.closeForTab(tab->id());
    m_router.forget(tab);
    m_boundTabs.remove(tab->id());
}

QDialog *SftpWorkspaceBindings::promptForTab(const QString &tabId) const
{
    return m_prompts.promptForTab(tabId);
}

QLineEdit *SftpWorkspaceBindings::secretForTab(const QString &tabId) const
{
    return m_prompts.secretForTab(tabId);
}

bool SftpWorkspaceBindings::requestIsOpening(WorkspaceTab *tab, quint64 requestId) const
{
    if (!tab || tab->isRetired())
        return false;
    if (m_testRequestPredicate)
        return m_testRequestPredicate(tab, requestId);
    SftpSession *session = tab->sftpSession();
    return session && session->requestId() == requestId
        && session->sessionState() == QStringLiteral("Opening");
}

bool SftpWorkspaceBindings::shellIsConnected(WorkspaceTab *tab) const
{
    if (!tab || !tab->sshSession() || tab->isClosing() || tab->isRetired())
        return false;
    return m_testShellReadyPredicate ? m_testShellReadyPredicate(tab)
                                     : tab->sshSession()->isConnected();
}

void SftpWorkspaceBindings::showHostKeyPrompt(WorkspaceTab *tab, quint64 requestId,
                                               const QString &host, quint16 port,
                                               const QString &type,
                                               const QString &fingerprint)
{
    SftpSession *session = tab ? tab->sftpSession() : nullptr;
    if (!session || !requestIsOpening(tab, requestId))
        return;
    auto *dialog = new QDialog(tab->terminal());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(QStringLiteral("Verify independent SFTP host key"));
    auto *layout = new QVBoxLayout(dialog);
    auto *details = new QLabel(QStringLiteral(
        "This is a separate SSH connection. Verify the key again; shell trust-once does not transfer.\n\n"
        "Host: %1\nPort: %2\nKey type: %3\nSHA-256: %4")
            .arg(host).arg(port).arg(type, fingerprint), dialog);
    details->setWordWrap(true);
    layout->addWidget(details);
    auto *buttons = new QDialogButtonBox(dialog);
    auto *reject = buttons->addButton(QStringLiteral("Reject"), QDialogButtonBox::RejectRole);
    auto *once = buttons->addButton(QStringLiteral("Trust once"), QDialogButtonBox::AcceptRole);
    auto *save = buttons->addButton(QStringLiteral("Trust and save"), QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);
    auto answered = std::make_shared<bool>(false);
    const auto answer = [this, tab, requestId, dialog, answered](SftpSession::HostKeyDecision decision) {
        *answered = true;
        if (requestIsOpening(tab, requestId))
            tab->sftpSession()->answerHostKey(requestId, decision);
        dialog->close();
    };
    connect(reject, &QPushButton::clicked, dialog,
            [answer] { answer(SftpSession::HostKeyDecision::Reject); });
    connect(once, &QPushButton::clicked, dialog,
            [answer] { answer(SftpSession::HostKeyDecision::TrustOnce); });
    connect(save, &QPushButton::clicked, dialog,
            [answer] { answer(SftpSession::HostKeyDecision::TrustAndSave); });
    connect(dialog, &QDialog::finished, dialog, [this, tab, requestId, answered] {
        if (!*answered && requestIsOpening(tab, requestId))
            tab->sftpSession()->answerHostKey(requestId, SftpSession::HostKeyDecision::Reject);
    });
    m_prompts.trackPrompt(tab->id(), requestId, dialog);
    dialog->show();
}

void SftpWorkspaceBindings::showCredentialsPrompt(WorkspaceTab *tab, quint64 requestId,
                                                   bool privateKey)
{
    SftpSession *session = tab ? tab->sftpSession() : nullptr;
    if (!session || !requestIsOpening(tab, requestId))
        return;
    auto *dialog = new QDialog(tab->terminal());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(privateKey ? QStringLiteral("SFTP key passphrase")
                                      : QStringLiteral("SFTP password"));
    auto *layout = new QVBoxLayout(dialog);
    auto *secret = new QLineEdit(dialog);
    secret->setEchoMode(QLineEdit::Password);
    layout->addWidget(secret);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Continue"));
    layout->addWidget(buttons);
    auto answered = std::make_shared<bool>(false);
    connect(buttons, &QDialogButtonBox::accepted, dialog,
            [this, tab, requestId, dialog, secret, answered] {
        *answered = true;
        if (requestIsOpening(tab, requestId)) {
            QString value = secret->text();
            QByteArray bytes = value.toUtf8();
            value.fill(QChar(u'\0'));
            secret->clear();
            tab->sftpSession()->provideSecret(requestId, std::move(bytes));
        }
        dialog->close();
    });
    connect(buttons, &QDialogButtonBox::rejected, dialog,
            [this, tab, requestId, dialog, secret, answered] {
        *answered = true;
        secret->clear();
        if (requestIsOpening(tab, requestId))
            tab->sftpSession()->cancelOpening();
        dialog->close();
    });
    connect(dialog, &QDialog::finished, dialog,
            [this, tab, requestId, secret, answered] {
        secret->clear();
        if (!*answered && requestIsOpening(tab, requestId))
            tab->sftpSession()->cancelOpening();
    });
    m_prompts.trackPrompt(tab->id(), requestId, dialog, secret);
    dialog->show();
}
