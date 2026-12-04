#include "SftpBrowserDialog.h"

#include "SftpSession.h"

#include <QInputDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <libssh/sftp.h>

namespace {
QByteArray joinRemotePath(const QByteArray &directory, const QByteArray &name)
{
    if (directory.isEmpty())
        return name;
    return directory.endsWith('/') ? directory + name : directory + '/' + name;
}
}

SftpBrowserDialog::SftpBrowserDialog(SftpSession *session, QWidget *parent)
    : QDialog(parent), m_session(session)
{
    setWindowTitle(QStringLiteral("SFTP remote browser"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(680, 440);

    auto *layout = new QVBoxLayout(this);
    auto *pathRow = new QHBoxLayout;
    m_path = new QLineEdit(this);
    m_path->setReadOnly(true);
    m_up = new QPushButton(QStringLiteral("Up"), this);
    m_enterPath = new QPushButton(QStringLiteral("Enter path…"), this);
    m_refresh = new QPushButton(QStringLiteral("Refresh"), this);
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(m_up);
    pathRow->addWidget(m_enterPath);
    pathRow->addWidget(m_refresh);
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
    m_cancelListing = new QPushButton(QStringLiteral("Cancel listing"), this);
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
    connect(m_next, &QPushButton::clicked, this, [this] {
        if (m_session && m_hasMore && m_operationId)
            m_session->loadNextPage(m_operationId);
        m_hasMore = false;
        updateActions();
    });
    connect(m_cancelListing, &QPushButton::clicked, this, [this] {
        if (m_session && m_operationId && m_isListing) {
            m_status->setText(QStringLiteral("Cancellation requested; waiting up to 10 seconds for the current SFTP request to return…"));
            m_session->cancelOperation(m_operationId);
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
                 || state == QStringLiteral("Cancelled"))
            m_status->setText(QStringLiteral("SFTP: %1").arg(state));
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
        if (!ok)
            m_hasMore = false;
        updateActions();
    });
    connect(m_session, &SftpSession::errorOccurred, this,
            [this](quint64 id, const QString &message) {
        if (m_session && id == m_session->requestId())
            m_status->setText(message);
    });
    updatePathLabel();
    updateActions();
}

SftpBrowserDialog::~SftpBrowserDialog()
{
    if (m_session && (m_session->isConnected() || m_session->isOpening()))
        m_session->disconnectSession();
}

void SftpBrowserDialog::onSftpConnected()
{
    if (!m_session || !m_session->isConnected())
        return;
    m_status->setText(QStringLiteral("Connected on a separate SSH session. This browser is read-only in v1a."));
    if (!m_operationId)
        navigate({});
    updateActions();
}

void SftpBrowserDialog::navigate(const QByteArray &path)
{
    if (!m_session || !m_session->isConnected())
        return;
    m_currentPath = path;
    updatePathLabel();
    m_entries->clear();
    m_truncated = false;
    m_hasMore = false;
    m_isListing = true;
    m_status->setText(QStringLiteral("Reading remote directory in 200-entry pages…"));
    m_operationId = m_session->listDirectory(path);
    if (!m_operationId)
        m_status->setText(QStringLiteral("Could not schedule the directory listing."));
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
    m_up->setEnabled(connected && !m_currentPath.isEmpty());
    m_enterPath->setEnabled(connected);
    m_refresh->setEnabled(connected);
    m_next->setEnabled(connected && m_hasMore);
    m_cancelListing->setEnabled(connected && m_isListing);
}

QString SftpBrowserDialog::displayName(const QByteArray &name)
{
    const QString decoded = QString::fromUtf8(name.constData(), name.size());
    if (decoded.toUtf8() == name)
        return decoded;
    return QStringLiteral("[non-UTF-8 name · %1 bytes · hex: %2]")
        .arg(name.size()).arg(QString::fromLatin1(name.toHex(' ')));
}
