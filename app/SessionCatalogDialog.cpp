#include "SessionCatalogDialog.h"
#include "SessionProfileEditorDialog.h"

#include <QInputDialog>
#include <QDir>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QUuid>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <algorithm>
#include <utility>

SessionCatalogDialog::SessionCatalogDialog(SessionCatalogStore *store, bool legacyNetworkAvailable,
                                           QString activeProfileId, QWidget *parent,
                                           std::function<bool(const QString &)> profileInUse)
    : QDialog(parent), m_store(store), m_activeProfileId(std::move(activeProfileId)),
      m_legacyNetworkAvailable(legacyNetworkAvailable), m_profileInUse(std::move(profileInUse))
{
    setWindowTitle(QStringLiteral("Manage session profiles"));
    setWindowModality(Qt::WindowModal);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(560, 420);
    auto *layout = new QVBoxLayout(this);
    auto *hint = new QLabel(QStringLiteral("Profiles store connection parameters only. Passwords and private-key passphrases are never part of the catalog."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("sessionCatalogList"));
    layout->addWidget(m_list, 1);
    auto *actions = new QHBoxLayout;
    m_create = new QPushButton(QStringLiteral("New"), this);
    m_edit = new QPushButton(QStringLiteral("Edit"), this);
    m_duplicate = new QPushButton(QStringLiteral("Duplicate"), this);
    m_delete = new QPushButton(QStringLiteral("Delete"), this);
    m_import = new QPushButton(QStringLiteral("Import old network settings…"), this);
    actions->addWidget(m_create);
    actions->addWidget(m_edit);
    actions->addWidget(m_duplicate);
    actions->addWidget(m_delete);
    actions->addStretch(1);
    actions->addWidget(m_import);
    layout->addLayout(actions);
    auto *close = new QPushButton(QStringLiteral("Close"), this);
    layout->addWidget(close, 0, Qt::AlignRight);

    connect(m_list, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *, QListWidgetItem *) { updateButtons(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *) { editProfile(); });
    connect(m_create, &QPushButton::clicked, this, &SessionCatalogDialog::createProfile);
    connect(m_edit, &QPushButton::clicked, this, &SessionCatalogDialog::editProfile);
    connect(m_duplicate, &QPushButton::clicked, this, &SessionCatalogDialog::duplicateProfile);
    connect(m_delete, &QPushButton::clicked, this, &SessionCatalogDialog::deleteProfile);
    connect(m_import, &QPushButton::clicked, this, &SessionCatalogDialog::importLegacyNetworkSettings);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    refreshList(m_store->data().selectedProfileId);
}

QString SessionCatalogDialog::currentProfileId() const
{
    return m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
}

void SessionCatalogDialog::refreshList(const QString &selectId)
{
    m_list->clear();
    for (const SessionProfile &profile : m_store->data().profiles) {
        auto *item = new QListWidgetItem(QStringLiteral("%1 — %2").arg(profile.name, sessionTransportLabel(profile.transport)), m_list);
        item->setData(Qt::UserRole, profile.id);
        if (profile.transport == SessionTransport::Serial && !profile.portName.isEmpty()) {
            item->setToolTip(QStringLiteral("Port name: %1 (saved exactly; unavailable devices are not substituted)").arg(profile.portName));
        }
    }
    if (!selectId.isEmpty()) {
        for (int i = 0; i < m_list->count(); ++i) {
            if (m_list->item(i)->data(Qt::UserRole).toString() == selectId) {
                m_list->setCurrentRow(i);
                break;
            }
        }
    }
    updateButtons();
}

void SessionCatalogDialog::updateButtons()
{
    const bool writable = m_store && m_store->isWritable();
    const bool selected = !currentProfileId().isEmpty();
    const bool capacity = m_store && m_store->data().profiles.size() < SessionCatalogStore::MaxProfiles;
    m_create->setEnabled(writable && capacity);
    m_edit->setEnabled(writable && selected);
    m_duplicate->setEnabled(writable && selected && capacity);
    const QString id = currentProfileId();
    const bool inUse = !id.isEmpty() && (id == m_activeProfileId
        || (m_profileInUse && m_profileInUse(id)));
    m_delete->setEnabled(writable && selected && !inUse);
    const bool anyLegacy = m_legacyNetworkAvailable || (m_store && m_store->data().legacyNetworkImportPending);
    m_import->setVisible(anyLegacy);
    m_import->setEnabled(writable && anyLegacy);
}

void SessionCatalogDialog::createProfile()
{
    if (!m_store || !m_store->isWritable() || m_store->data().profiles.size() >= SessionCatalogStore::MaxProfiles)
        return;
    const QStringList labels{QStringLiteral("Serial"), QStringLiteral("Raw TCP"), QStringLiteral("Telnet"),
                             QStringLiteral("SSH"), QStringLiteral("Local Shell")};
    bool ok = false;
    const QString label = QInputDialog::getItem(this, QStringLiteral("New profile"), QStringLiteral("Transport"), labels, 0, false, &ok);
    if (!ok) return;
    SessionProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    profile.name = label;
    if (label == QStringLiteral("Raw TCP")) profile.transport = SessionTransport::RawTcp;
    else if (label == QStringLiteral("Telnet")) profile.transport = SessionTransport::Telnet;
    else if (label == QStringLiteral("SSH")) profile.transport = SessionTransport::Ssh;
    else if (label == QStringLiteral("Local Shell")) {
        profile.transport = SessionTransport::LocalShell;
#ifdef Q_OS_WIN
        profile.localShell = QStringLiteral("powershell");
#else
        profile.localShell = QStringLiteral("bash");
#endif
        profile.workingDirectory = QDir::homePath();
    }
    SessionProfileEditorDialog editor(profile, this);
    if (editor.exec() != QDialog::Accepted) return;
    profile = editor.profile();
    SessionCatalogData candidate = m_store->data();
    candidate.profiles.append(profile);
    candidate.selectedProfileId = profile.id;
    QString error;
    if (!m_store->commit(candidate, &error)) {
        reportWriteError(QStringLiteral("Profile not created"), error);
        return;
    }
    refreshList(profile.id);
    emit catalogChanged(profile.id);
}

void SessionCatalogDialog::editProfile()
{
    if (!m_store || !m_store->isWritable()) return;
    const QString id = currentProfileId();
    auto it = std::find_if(m_store->data().profiles.cbegin(), m_store->data().profiles.cend(),
        [&id](const SessionProfile &profile) { return profile.id == id; });
    if (it == m_store->data().profiles.cend()) return;
    SessionProfileEditorDialog editor(*it, this);
    if (editor.exec() != QDialog::Accepted) return;
    const SessionProfile edited = editor.profile();
    SessionCatalogData candidate = m_store->data();
    for (SessionProfile &profile : candidate.profiles)
        if (profile.id == id) profile = edited;
    QString error;
    if (!m_store->commit(candidate, &error)) {
        reportWriteError(QStringLiteral("Profile not saved"), error);
        return;
    }
    refreshList(id);
    emit catalogChanged(candidate.selectedProfileId);
}

void SessionCatalogDialog::duplicateProfile()
{
    if (!m_store || !m_store->isWritable() || m_store->data().profiles.size() >= SessionCatalogStore::MaxProfiles)
        return;
    const QString id = currentProfileId();
    auto it = std::find_if(m_store->data().profiles.cbegin(), m_store->data().profiles.cend(),
        [&id](const SessionProfile &profile) { return profile.id == id; });
    if (it == m_store->data().profiles.cend()) return;
    SessionProfile duplicate = *it;
    duplicate.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    duplicate.name = QStringLiteral("Copy of %1").arg(it->name);
    SessionProfileEditorDialog editor(duplicate, this);
    if (editor.exec() != QDialog::Accepted) return;
    duplicate = editor.profile();
    SessionCatalogData candidate = m_store->data();
    candidate.profiles.append(duplicate);
    candidate.selectedProfileId = duplicate.id;
    QString error;
    if (!m_store->commit(candidate, &error)) {
        reportWriteError(QStringLiteral("Profile not duplicated"), error);
        return;
    }
    refreshList(duplicate.id);
    emit catalogChanged(duplicate.id);
}

void SessionCatalogDialog::deleteProfile()
{
    if (!m_store || !m_store->isWritable()) return;
    const QString id = currentProfileId();
    if (id.isEmpty() || id == m_activeProfileId || (m_profileInUse && m_profileInUse(id))) return;
    if (QMessageBox::question(this, QStringLiteral("Delete profile"),
            QStringLiteral("Delete the selected profile? This does not affect any running session."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    SessionCatalogData candidate = m_store->data();
    candidate.profiles.erase(std::remove_if(candidate.profiles.begin(), candidate.profiles.end(),
        [&id](const SessionProfile &profile) { return profile.id == id; }), candidate.profiles.end());
    if (candidate.selectedProfileId == id)
        candidate.selectedProfileId.clear();
    QString error;
    if (!m_store->commit(candidate, &error)) {
        reportWriteError(QStringLiteral("Profile not deleted"), error);
        return;
    }
    refreshList(candidate.selectedProfileId);
    emit catalogChanged(candidate.selectedProfileId);
}

void SessionCatalogDialog::importLegacyNetworkSettings()
{
    if (!m_store || !m_store->isWritable()) return;
    SessionCatalogData candidate = m_store->data();
    QStringList ids;
    QStringList labels;
    for (SessionTransport transport : {SessionTransport::RawTcp, SessionTransport::Telnet, SessionTransport::Ssh}) {
        const QString id = sessionTransportId(transport);
        if (!candidate.legacyImportedTransports.contains(id)) {
            ids.append(id);
            labels.append(sessionTransportLabel(transport));
        }
    }
    if (ids.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Legacy settings"),
            QStringLiteral("All three network transports have already been imported. The original QSettings values remain unchanged."));
        return;
    }
    bool ok = false;
    const QString label = QInputDialog::getItem(this, QStringLiteral("Import old network settings"),
        QStringLiteral("The old host and port did not record a protocol. Choose one explicitly."), labels, 0, false, &ok);
    if (!ok) return;
    const int index = labels.indexOf(label);
    if (index < 0) return;

    QSettings legacy;
    SessionProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    profile.name = QStringLiteral("Imported %1").arg(label);
    parseSessionTransport(ids.at(index), &profile.transport);
    profile.host = legacy.value(QStringLiteral("tcp/host")).toString();
    bool portOk = true;
    profile.port = legacy.contains(QStringLiteral("tcp/port"))
        ? legacy.value(QStringLiteral("tcp/port")).toInt(&portOk) : 0;
    if (!portOk) {
        QMessageBox::warning(this, QStringLiteral("Legacy import not completed"),
            QStringLiteral("The legacy port is invalid. It remains in QSettings and was not imported."));
        return;
    }
    if (profile.transport == SessionTransport::Ssh) {
        profile.username = legacy.value(QStringLiteral("ssh/username")).toString();
        profile.authMode = legacy.value(QStringLiteral("ssh/authMode"), QStringLiteral("password")).toString();
        profile.privateKeyPath = legacy.value(QStringLiteral("ssh/privateKeyPath")).toString();
    }
    QString error;
    if (!validateSessionProfile(profile, &error)) {
        QMessageBox::warning(this, QStringLiteral("Legacy import not completed"), error);
        return;
    }
    candidate.profiles.append(profile);
    candidate.selectedProfileId = profile.id;
    candidate.legacyImportedTransports.append(ids.at(index));
    if (candidate.legacyImportedTransports.size() == 3)
        candidate.legacyNetworkImportPending = false;
    if (!m_store->commit(candidate, &error)) {
        reportWriteError(QStringLiteral("Legacy import not saved"),
            QStringLiteral("Legacy QSettings remain unchanged and the import can be retried. %1").arg(error));
        return;
    }
    refreshList(profile.id);
    emit catalogChanged(profile.id);
}

void SessionCatalogDialog::reportWriteError(const QString &title, const QString &error)
{
    QMessageBox::warning(this, title, error);
}
