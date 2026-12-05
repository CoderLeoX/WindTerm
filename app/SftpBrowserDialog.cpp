#include "SftpBrowserDialog.h"

#include "SftpSession.h"
#include "SftpWorkspaceOperationGate.h"

#include <QInputDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTimer>
#include <QVBoxLayout>
#include <QCloseEvent>

#include <libssh/sftp.h>

namespace {
QByteArray joinRemotePath(const QByteArray &directory, const QByteArray &name)
{
    if (directory.isEmpty())
        return name;
    return directory.endsWith('/') ? directory + name : directory + '/' + name;
}
}

SftpBrowserDialog::SftpBrowserDialog(SftpSession *session, SftpWorkspaceOperationGate *gate,
                                     QString tabId, QWidget *parent)
    : QDialog(parent), m_session(session), m_gate(gate), m_tabId(std::move(tabId))
{
    setWindowTitle(QStringLiteral("SFTP remote browser"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(680, 440);

    auto *layout = new QVBoxLayout(this);
    auto *pathRow = new QHBoxLayout;
    m_path = new QLineEdit(this);
    m_path->setObjectName(QStringLiteral("sftpPath"));
    m_path->setReadOnly(true);
    m_up = new QPushButton(QStringLiteral("Up"), this);
    m_enterPath = new QPushButton(QStringLiteral("Enter path…"), this);
    m_refresh = new QPushButton(QStringLiteral("Refresh"), this);
    m_refresh->setObjectName(QStringLiteral("sftpRefresh"));
    m_upload = new QPushButton(QStringLiteral("Upload file…"), this);
    m_download = new QPushButton(QStringLiteral("Download selected…"), this);
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(m_up);
    pathRow->addWidget(m_enterPath);
    pathRow->addWidget(m_refresh);
    pathRow->addWidget(m_upload);
    pathRow->addWidget(m_download);
    layout->addLayout(pathRow);

    m_entries = new QTreeWidget(this);
    m_entries->setColumnCount(3);
    m_entries->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Size")});
    m_entries->setRootIsDecorated(false);
    m_entries->setUniformRowHeights(true);
    layout->addWidget(m_entries, 1);

    auto *bottom = new QHBoxLayout;
    m_status = new QLabel(QStringLiteral("Opening a separate SFTP connection…"), this);
    m_status->setWordWrap(true);
    m_next = new QPushButton(QStringLiteral("Load next page"), this);
    m_next->setObjectName(QStringLiteral("sftpNextPage"));
    m_cancelListing = new QPushButton(QStringLiteral("Cancel operation"), this);
    m_cancelListing->setEnabled(false);
    auto *close = new QPushButton(QStringLiteral("Close"), this);
    bottom->addWidget(m_status, 1);
    bottom->addWidget(m_cancelListing);
    bottom->addWidget(m_next);
    bottom->addWidget(close);
    layout->addLayout(bottom);

    connect(m_up, &QPushButton::clicked, this, &SftpBrowserDialog::goUp);
    connect(m_enterPath, &QPushButton::clicked, this, &SftpBrowserDialog::enterPath);
    connect(m_refresh, &QPushButton::clicked, this, [this] { navigate(m_currentPath); });
    connect(m_upload, &QPushButton::clicked, this, [this] {
        if (!m_session || !m_session->isConnected() || m_transferActive)
            return;
        const QString localPath = QFileDialog::getOpenFileName(this, QStringLiteral("Select one file to upload"));
        if (localPath.isEmpty())
            return;
        const QByteArray leaf = QFileInfo(localPath).fileName().toUtf8();
        const QByteArray remotePath = joinRemotePath(m_currentPath, leaf);
        m_transferActive = true;
        m_status->setText(QStringLiteral("Preparing a single-file upload; existing remote files require explicit confirmation…"));
        const auto result = startOperation(QStringLiteral("Upload"), [this, localPath, remotePath] {
            m_operationId = m_session->uploadFile(localPath, remotePath);
            return m_operationId != 0;
        }, OperationKind::Transfer);
        if (result != OperationStartResult::Started) {
            m_transferActive = false;
            if (result == OperationStartResult::BackendRejected)
                m_status->setText(QStringLiteral("Could not schedule the upload; finish this tab's current operation first."));
        }
        updateActions();
    });
    connect(m_download, &QPushButton::clicked, this, [this] {
        if (!m_session || !m_session->isConnected() || m_transferActive)
            return;
        const auto selected = m_entries->selectedItems();
        if (selected.isEmpty() || selected.constFirst()->data(0, Qt::UserRole + 1).toUInt() != SSH_FILEXFER_TYPE_REGULAR) {
            m_status->setText(QStringLiteral("Select one regular remote file to download."));
            return;
        }
        const QByteArray name = selected.constFirst()->data(0, Qt::UserRole).toByteArray();
        const QByteArray remotePath = joinRemotePath(m_currentPath, name);
        const QString suggested = QString::fromUtf8(name.constData(), name.size());
        const QString localPath = QFileDialog::getSaveFileName(this, QStringLiteral("Download one remote file"), suggested);
        if (localPath.isEmpty())
            return;
        const QFileInfo targetInfo(localPath);
        const bool exists = targetInfo.exists() || targetInfo.isSymLink();
        if (exists && QMessageBox::question(this, QStringLiteral("Replace local file?"),
                QStringLiteral("The selected local file already exists. Replace its contents only after the download is complete? If another process changes this path before commit, the completed download may replace the path's then-current contents."),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        m_transferActive = true;
        m_status->setText(QStringLiteral("Preparing an atomic single-file download…"));
        const auto result = startOperation(QStringLiteral("Download"), [this, remotePath, localPath, exists] {
            m_operationId = m_session->downloadFile(remotePath, localPath, exists);
            return m_operationId != 0;
        }, OperationKind::Transfer);
        if (result != OperationStartResult::Started) {
            m_transferActive = false;
            if (result == OperationStartResult::BackendRejected)
                m_status->setText(QStringLiteral("Could not schedule the download; finish this tab's current operation first."));
        }
        updateActions();
    });
    connect(m_next, &QPushButton::clicked, this, [this] {
        if (m_session && m_hasMore && m_operationId
            && !m_session->loadNextPage(m_operationId)) {
            m_status->setText(QStringLiteral("Could not schedule the next page; cancelling this listing."));
            cancelCurrentOperation();
        }
        m_hasMore = false;
        updateActions();
    });
    connect(m_cancelListing, &QPushButton::clicked, this, [this] {
        if (m_session && m_operationId && (m_isListing || m_transferActive)) {
            m_status->setText(QStringLiteral("Cancellation requested; waiting for the current bounded SFTP request to return…"));
            cancelCurrentOperation();
        }
    });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_entries, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem *item, int) {
        if (!item || !m_session || !m_session->isConnected())
            return;
        const quint32 type = item->data(0, Qt::UserRole + 1).toUInt();
        if (type != SSH_FILEXFER_TYPE_DIRECTORY)
            return;
        navigate(joinRemotePath(m_currentPath, item->data(0, Qt::UserRole).toByteArray()));
    });
    connect(m_session, &SftpSession::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (!m_session || id != m_session->requestId())
            return;
        if (state == QStringLiteral("Connected"))
            onSftpConnected();
        else if (state == QStringLiteral("Opening"))
            m_status->setText(QStringLiteral("Opening separate SFTP connection…"));
        else if (state == QStringLiteral("Cancelling"))
            m_status->setText(QStringLiteral("Cancellation requested; waiting for current connection call to return…"));
        else if (state == QStringLiteral("Error") || state == QStringLiteral("Disconnected")
                 || state == QStringLiteral("Cancelled")) {
            m_status->setText(QStringLiteral("SFTP: %1").arg(state));
            m_transferActive = false;
            m_isListing = false;
            m_hasMore = false;
            m_operationId = 0;
            finishOperationLease();
            if (m_closePending)
                QTimer::singleShot(0, this, &QDialog::close);
        }
        updateActions();
    });
    connect(m_session, &SftpSession::progressChanged, this,
            [this](quint64 id, const QString &phase) {
        if (m_session && id == m_session->requestId())
            m_status->setText(phase);
    });
    connect(m_session, &SftpSession::directoryPageReceived, this,
            [this](quint64 id, quint64 op, const QByteArray &path,
                   const QVector<SftpEntry> &entries, bool more, bool truncated) {
        if (!m_session || id != m_session->requestId() || op != m_operationId || path != m_currentPath)
            return;
        for (const SftpEntry &entry : entries) {
            auto *item = new QTreeWidgetItem(m_entries);
            item->setText(0, displayName(entry.nameBytes));
            item->setData(0, Qt::UserRole, entry.nameBytes);
            item->setData(0, Qt::UserRole + 1, entry.type);
            if (entry.type == SSH_FILEXFER_TYPE_DIRECTORY)
                item->setText(1, QStringLiteral("Directory"));
            else if (entry.type == SSH_FILEXFER_TYPE_SYMLINK)
                item->setText(1, QStringLiteral("Symbolic link (navigation disabled)"));
            else if (entry.type == SSH_FILEXFER_TYPE_REGULAR)
                item->setText(1, QStringLiteral("File"));
            else
                item->setText(1, QStringLiteral("Other"));
            item->setText(2, entry.sizeKnown ? QString::number(entry.size) : QStringLiteral("unknown"));
        }
        m_hasMore = more;
        m_truncated = m_truncated || truncated;
        m_isListing = more;
        if (truncated)
            m_status->setText(QStringLiteral("Some remote names were omitted because they exceeded the per-name limit."));
        updateActions();
    });
    connect(m_session, &SftpSession::operationFinished, this,
            [this](quint64 id, quint64 op, bool ok, const QString &message) {
        if (!m_session || id != m_session->requestId() || op != m_operationId)
            return;
        if (!message.isEmpty())
            m_status->setText(message);
        m_isListing = false;
        m_operationId = 0;
        if (!ok)
            m_hasMore = false;
        finishOperationLease();
        updateActions();
        if (m_closePending)
            QTimer::singleShot(0, this, &QDialog::close);
    });
    connect(m_session, &SftpSession::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (m_session && id == m_session->requestId()) {
            m_status->setText(message);
            if (m_operationLeaseToken) {
                m_transferActive = false;
                m_isListing = false;
                m_hasMore = false;
                m_operationId = 0;
                finishOperationLease();
                updateActions();
                if (m_closePending)
                    QTimer::singleShot(0, this, &QDialog::close);
            }
        }
    });
    connect(m_session, &SftpSession::overwriteConfirmationRequested, this,
            [this](quint64 id, quint64 op, const QString &displayPath) {
        if (!m_session || id != m_session->requestId() || op != m_operationId)
            return;
        const auto answer = QMessageBox::question(this, QStringLiteral("Replace remote file?"),
            QStringLiteral("The remote destination already exists:\n%1\n\nReplace only through the server's advertised POSIX rename extension? If unsupported, the upload will stop and leave the old file unchanged.")
                .arg(displayPath), QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        m_session->answerOverwrite(op, answer == QMessageBox::Yes);
    });
    connect(m_session, &SftpSession::transferProgress, this,
            [this](quint64 id, quint64 op, quint64 completed, quint64 total) {
        if (!m_session || id != m_session->requestId() || op != m_operationId)
            return;
        m_status->setText(total == 0
            ? QStringLiteral("Transferring empty file…")
            : QStringLiteral("Transfer progress: %1 / %2 bytes")
                  .arg(completed).arg(total));
    });
    connect(m_session, &SftpSession::transferFinished, this,
            [this](quint64 id, quint64 op, bool success, const QString &message, bool remoteMayRemain) {
        Q_UNUSED(success)
        Q_UNUSED(remoteMayRemain)
        if (!m_session || id != m_session->requestId() || op != m_operationId)
            return;
        m_transferActive = false;
        m_operationId = 0;
        finishOperationLease();
        m_status->setText(message);
        updateActions();
        if (m_closePending) {
            m_operationId = 0;
            QTimer::singleShot(0, this, &QDialog::close);
            return;
        }
        if (m_session->isConnected() && success)
            QTimer::singleShot(0, this, [this] { if (m_session && m_session->isConnected()) navigate(m_currentPath); });
    });
    updatePathLabel();
    updateActions();
}

SftpBrowserDialog::~SftpBrowserDialog()
{
    if (m_session && (m_session->isConnected() || m_session->isOpening()))
        m_session->disconnectSession();
    finishOperationLease();
}

void SftpBrowserDialog::finishAfterShutdown()
{
    m_closePending = false;
    m_transferActive = false;
    m_isListing = false;
    m_operationId = 0;
    finishOperationLease();
    close();
}

void SftpBrowserDialog::onSftpConnected()
{
    if (!m_session || !m_session->isConnected())
        return;
    m_status->setText(QStringLiteral("Connected on a separate SSH session. Single-file upload and download are supported."));
    if (!m_operationId)
        navigate({});
    updateActions();
}

void SftpBrowserDialog::navigate(const QByteArray &path)
{
    if (!m_session || !m_session->isConnected() || m_operationLeaseToken)
        return;
    m_currentPath = path;
    updatePathLabel();
    m_entries->clear();
    m_truncated = false;
    m_hasMore = false;
    m_isListing = true;
    m_status->setText(QStringLiteral("Reading remote directory in 200-entry pages…"));
    const auto result = startOperation(QStringLiteral("Directory listing"), [this, path] {
        m_operationId = m_session->listDirectory(path);
        return m_operationId != 0;
    }, OperationKind::Listing);
    if (result != OperationStartResult::Started) {
        if (result == OperationStartResult::BackendRejected)
            m_status->setText(QStringLiteral("Could not schedule the directory listing."));
        m_isListing = false;
    }
    updateActions();
}

void SftpBrowserDialog::enterPath()
{
    if (!m_session || !m_session->isConnected())
        return;
    bool accepted = false;
    const QString initial = QString::fromUtf8(m_currentPath.constData(), m_currentPath.size());
    const QString typed = QInputDialog::getText(this, QStringLiteral("Open remote path"),
        QStringLiteral("Enter a UTF-8 remote path. Use Up to navigate without typing '..'."),
        QLineEdit::Normal, initial, &accepted);
    if (!accepted)
        return;
    const QByteArray path = typed.toUtf8();
    if (typed.contains(QChar(u'\0')) || path.size() > 16 * 1024) {
        m_status->setText(QStringLiteral("Remote path is too long or contains NUL."));
        return;
    }
    for (const QByteArray &part : path.split('/')) {
        if (part == "." || part == "..") {
            m_status->setText(QStringLiteral("Path input cannot contain '.' or '..' components."));
            return;
        }
    }
    navigate(path);
}

void SftpBrowserDialog::goUp()
{
    if (!m_session || !m_session->isConnected() || m_currentPath.isEmpty())
        return;
    QByteArray parent = m_currentPath;
    while (parent.size() > 1 && parent.endsWith('/'))
        parent.chop(1);
    const qsizetype slash = parent.lastIndexOf('/');
    if (slash < 0)
        parent.clear();
    else if (slash == 0)
        parent = QByteArray("/");
    else
        parent.truncate(slash);
    navigate(parent);
}

void SftpBrowserDialog::updatePathLabel()
{
    if (m_currentPath.isEmpty()) {
        m_path->setText(QStringLiteral("<server default directory>"));
        return;
    }
    const QString text = QString::fromUtf8(m_currentPath.constData(), m_currentPath.size());
    m_path->setText(text.toUtf8() == m_currentPath
        ? text : QStringLiteral("<non-UTF-8 path · %1 bytes · hex: %2>")
                    .arg(m_currentPath.size())
                    .arg(QString::fromLatin1(m_currentPath.toHex(' '))));
}

void SftpBrowserDialog::updateActions()
{
    const bool connected = m_session && m_session->isConnected();
    const bool busy = m_operationLeaseToken != 0;
    m_upload->setEnabled(connected && !busy);
    m_download->setEnabled(connected && !busy);
    m_up->setEnabled(connected && !busy && !m_currentPath.isEmpty());
    m_enterPath->setEnabled(connected && !busy);
    m_refresh->setEnabled(connected && !busy);
    m_next->setEnabled(connected && !m_transferActive && m_hasMore && m_isListing && busy);
    m_cancelListing->setEnabled(connected && (m_isListing || m_transferActive));
    if (m_transferActive)
        m_cancelListing->setText(QStringLiteral("Cancel transfer"));
    else
        m_cancelListing->setText(QStringLiteral("Cancel operation"));
}

void SftpBrowserDialog::closeEvent(QCloseEvent *event)
{
    if (m_session && m_session->isOpening()) {
        m_closePending = true;
        m_session->cancelOpening();
        m_status->setText(QStringLiteral("Cancellation requested; waiting for the SFTP connection request to return before closing."));
        event->ignore();
        return;
    }
    if ((m_transferActive || m_isListing) && m_session) {
        m_closePending = true;
        cancelCurrentOperation();
        m_status->setText(QStringLiteral("Cancellation requested; waiting for the current SFTP operation to return before closing."));
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

bool SftpBrowserDialog::beginOperationLease(const QString &description)
{
    if (m_operationLeaseToken || !m_gate)
        return false;
    if (!m_gate->tryAcquire(m_tabId, &m_operationLeaseToken)) {
        m_status->setText(QStringLiteral(
            "Workspace SFTP limit reached (2 active operations). Wait for another tab to finish before retrying."));
        return false;
    }
    m_operationDescription = description;
    return true;
}

SftpBrowserDialog::OperationStartResult SftpBrowserDialog::startOperation(
    const QString &description, const std::function<bool()> &start, OperationKind kind)
{
    if (!beginOperationLease(description))
        return OperationStartResult::LimitReached;
    if (start && start()) {
        if (kind == OperationKind::Listing)
            m_isListing = true;
        else if (kind == OperationKind::Transfer)
            m_transferActive = true;
        return OperationStartResult::Started;
    }
    finishOperationLease();
    return OperationStartResult::BackendRejected;
}

SftpBrowserDialog::OperationStartResult SftpBrowserDialog::startOperationWithId(
    const QString &description, const std::function<quint64()> &start, OperationKind kind)
{
    if (!beginOperationLease(description))
        return OperationStartResult::LimitReached;
    const quint64 operationId = start ? start() : 0;
    if (!operationId) {
        finishOperationLease();
        return OperationStartResult::BackendRejected;
    }
    m_operationId = operationId;
    if (kind == OperationKind::Listing)
        m_isListing = true;
    else if (kind == OperationKind::Transfer)
        m_transferActive = true;
    return OperationStartResult::Started;
}

void SftpBrowserDialog::cancelCurrentOperation()
{
    if (!m_operationId)
        return;
    if (m_cancelOperationHandler)
        m_cancelOperationHandler(m_operationId);
    else if (m_session)
        m_session->cancelOperation(m_operationId);
}

void SftpBrowserDialog::finishOperationLease()
{
    if (!m_operationLeaseToken)
        return;
    if (m_gate)
        m_gate->release(m_tabId, m_operationLeaseToken);
    m_operationLeaseToken = 0;
    m_operationDescription.clear();
}

QString SftpBrowserDialog::displayName(const QByteArray &name)
{
    const QString decoded = QString::fromUtf8(name.constData(), name.size());
    if (decoded.toUtf8() == name)
        return decoded;
    return QStringLiteral("[non-UTF-8 name · %1 bytes · hex: %2]")
        .arg(name.size()).arg(QString::fromLatin1(name.toHex(' ')));
}
