#include "SessionTreeWidget.h"

#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {
const QString profileKind = QStringLiteral("profile");
const QString tabKind = QStringLiteral("tab");

QString profileLabel(const SessionProfile &profile)
{
    return QStringLiteral("%1 — %2").arg(profile.name, sessionTransportLabel(profile.transport));
}
}

SessionTreeWidget::SessionTreeWidget(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("sessionTree"));
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    layout->addWidget(m_tree, 1);
    m_openProfile = new QPushButton(QStringLiteral("Open profile"), this);
    m_openProfile->setObjectName(QStringLiteral("openTreeProfileButton"));
    m_openProfile->setEnabled(false);
    layout->addWidget(m_openProfile);

    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *current, QTreeWidgetItem *) {
        handleCurrentItemChanged(current);
    });
    connect(m_openProfile, &QPushButton::clicked,
            this, &SessionTreeWidget::requestOpenSelectedProfile);
}

void SessionTreeWidget::setProfiles(const QVector<SessionProfile> &profiles,
                                    const QString &selectedProfileId)
{
    const QString oldKind = currentKind();
    const QString oldIdentity = currentIdentity();
    m_profiles = profiles;
    const auto selected = std::find_if(m_profiles.cbegin(), m_profiles.cend(),
        [&selectedProfileId](const SessionProfile &profile) { return profile.id == selectedProfileId; });
    m_selectedProfileId = selected == m_profiles.cend() ? QString() : selectedProfileId;
    rebuild(oldKind, oldIdentity);
}

void SessionTreeWidget::setOpenTabs(const QVector<SessionTreeTabEntry> &tabs,
                                    const QString &currentTabId)
{
    const QString oldKind = currentKind();
    const QString oldIdentity = currentIdentity();
    m_tabs = tabs;
    const auto current = std::find_if(m_tabs.cbegin(), m_tabs.cend(),
        [&currentTabId](const SessionTreeTabEntry &tab) { return tab.id == currentTabId; });
    m_currentTabId = current == m_tabs.cend() ? QString() : currentTabId;
    rebuild(oldKind, oldIdentity);
}

void SessionTreeWidget::setOpenAllowed(bool allowed)
{
    m_openAllowed = allowed;
    updateOpenButton();
}

void SessionTreeWidget::selectProfile(const QString &profileId)
{
    if (profileId.isEmpty()) {
        if (currentKind() == profileKind) {
            const QSignalBlocker blocker(m_tree);
            m_tree->setCurrentItem(nullptr);
        }
        m_selectedProfileId.clear();
        updateOpenButton();
        return;
    }
    QTreeWidgetItem *item = profileItem(profileId);
    if (!item)
        return;
    m_selectedProfileId = profileId;
    const QSignalBlocker blocker(m_tree);
    m_tree->setCurrentItem(item);
    updateOpenButton();
}

QTreeWidgetItem *SessionTreeWidget::profileItem(const QString &id) const
{
    for (int root = 0; root < m_tree->topLevelItemCount(); ++root) {
        QTreeWidgetItem *group = m_tree->topLevelItem(root);
        for (int row = 0; row < group->childCount(); ++row) {
            QTreeWidgetItem *item = group->child(row);
            if (item->data(0, KindRole).toString() == profileKind
                && item->data(0, IdentityRole).toString() == id)
                return item;
        }
    }
    return nullptr;
}

QTreeWidgetItem *SessionTreeWidget::tabItem(const QString &id) const
{
    for (int root = 0; root < m_tree->topLevelItemCount(); ++root) {
        QTreeWidgetItem *group = m_tree->topLevelItem(root);
        for (int row = 0; row < group->childCount(); ++row) {
            QTreeWidgetItem *item = group->child(row);
            if (item->data(0, KindRole).toString() == tabKind
                && item->data(0, IdentityRole).toString() == id)
                return item;
        }
    }
    return nullptr;
}

QString SessionTreeWidget::tabState(const QString &id) const
{
    QTreeWidgetItem *item = tabItem(id);
    return item ? item->data(0, StateRole).toString() : QString();
}

void SessionTreeWidget::rebuild(const QString &preferredKind, const QString &preferredId)
{
    const QSignalBlocker blocker(m_tree);
    m_tree->clear();
    auto *profilesRoot = new QTreeWidgetItem(m_tree, {QStringLiteral("Saved profiles")});
    profilesRoot->setFlags(profilesRoot->flags() & ~Qt::ItemIsSelectable);
    auto *tabsRoot = new QTreeWidgetItem(m_tree, {QStringLiteral("Open tabs")});
    tabsRoot->setFlags(tabsRoot->flags() & ~Qt::ItemIsSelectable);

    for (const SessionProfile &profile : m_profiles) {
        auto *item = new QTreeWidgetItem(profilesRoot, {profileLabel(profile)});
        item->setData(0, KindRole, profileKind);
        item->setData(0, IdentityRole, profile.id);
        item->setToolTip(0, QStringLiteral("Profile ID: %1").arg(profile.id));
    }
    for (const SessionTreeTabEntry &tab : m_tabs) {
        const QString state = tab.closing ? QStringLiteral("Closing") : tab.state;
        const QString active = tab.id == m_currentTabId ? QStringLiteral("● ") : QString();
        auto *item = new QTreeWidgetItem(tabsRoot,
            {QStringLiteral("%1%2 — %3").arg(active, tab.name, state)});
        item->setData(0, KindRole, tabKind);
        item->setData(0, IdentityRole, tab.id);
        item->setData(0, StateRole, state);
        item->setToolTip(0, QStringLiteral("Tab ID: %1 · %2").arg(tab.id, state));
    }
    profilesRoot->setExpanded(true);
    tabsRoot->setExpanded(true);

    QTreeWidgetItem *selected = nullptr;
    if (preferredKind == profileKind)
        selected = profileItem(preferredId);
    else if (preferredKind == tabKind)
        selected = tabItem(preferredId);
    if (!selected && !m_selectedProfileId.isEmpty())
        selected = profileItem(m_selectedProfileId);
    if (!selected && !m_currentTabId.isEmpty())
        selected = tabItem(m_currentTabId);
    m_tree->setCurrentItem(selected);
    updateOpenButton();
}

void SessionTreeWidget::handleCurrentItemChanged(QTreeWidgetItem *current)
{
    if (!current) {
        updateOpenButton();
        return;
    }
    const QString kind = current->data(0, KindRole).toString();
    const QString id = current->data(0, IdentityRole).toString();
    if (kind == profileKind && profileItem(id)) {
        m_selectedProfileId = id;
        emit profileSelected(id);
    } else if (kind == tabKind && tabItem(id)) {
        emit tabActivated(id);
    }
    updateOpenButton();
}

void SessionTreeWidget::requestOpenSelectedProfile()
{
    if (!m_openAllowed)
        return;
    QTreeWidgetItem *item = m_tree->currentItem();
    if (!item || item->data(0, KindRole).toString() != profileKind)
        return;
    const QString id = item->data(0, IdentityRole).toString();
    if (id.isEmpty() || !profileItem(id))
        return;
    emit openProfileRequested(id);
}

void SessionTreeWidget::updateOpenButton()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    const bool selectedProfile = item
        && item->data(0, KindRole).toString() == profileKind
        && profileItem(item->data(0, IdentityRole).toString());
    m_openProfile->setEnabled(m_openAllowed && selectedProfile);
}

QString SessionTreeWidget::currentKind() const
{
    return m_tree->currentItem() ? m_tree->currentItem()->data(0, KindRole).toString() : QString();
}

QString SessionTreeWidget::currentIdentity() const
{
    return m_tree->currentItem() ? m_tree->currentItem()->data(0, IdentityRole).toString() : QString();
}
