#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>

class QDialog;
class QLineEdit;
class WorkspaceTab;

// Owns the lifetime contract for SFTP-only trust and credential prompts.
// Presentation stays with MainWindow; this coordinator closes stale prompts
// when their SFTP request changes state or their tab begins closing.
class SftpPromptCoordinator final : public QObject
{
    Q_OBJECT
public:
    explicit SftpPromptCoordinator(QObject *parent = nullptr);
    void bindTab(WorkspaceTab *tab);
    void trackPrompt(const QString &tabId, quint64 requestId, QDialog *dialog,
                     QLineEdit *secretField = nullptr);
    void closeForRequest(const QString &tabId, quint64 requestId);
    void closeForTab(const QString &tabId);
    void closeAll();

    QDialog *promptForTab(const QString &tabId) const;
    QLineEdit *secretForTab(const QString &tabId) const;
    quint64 requestForTab(const QString &tabId) const;

private:
    struct Prompt {
        quint64 requestId = 0;
        QPointer<QDialog> dialog;
        QPointer<QLineEdit> secret;
    };
    static void clearSecret(QLineEdit *secret);
    void dismiss(const QString &tabId);

    QHash<QString, Prompt> m_prompts;
};
