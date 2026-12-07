#pragma once

#include "SessionProfile.h"

#include <QVector>
#include <QWidget>

class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

struct SessionTreeTabEntry
{
    QString id;
    QString name;
    QString state;
    bool closing = false;
};

class SessionTreeWidget final : public QWidget
{
    Q_OBJECT

public:
    enum ItemRole {
        KindRole = Qt::UserRole + 1,
        IdentityRole = Qt::UserRole + 2,
        StateRole = Qt::UserRole + 3
    };

    explicit SessionTreeWidget(QWidget *parent = nullptr);

    void setProfiles(const QVector<SessionProfile> &profiles, const QString &selectedProfileId);
    void setOpenTabs(const QVector<SessionTreeTabEntry> &tabs, const QString &currentTabId);
    void selectProfile(const QString &profileId);
    void setOpenAllowed(bool allowed);

    QTreeWidget *treeWidget() const { return m_tree; }
    QPushButton *openProfileButton() const { return m_openProfile; }
    QTreeWidgetItem *profileItem(const QString &id) const;
    QTreeWidgetItem *tabItem(const QString &id) const;
    QString tabState(const QString &id) const;
    QString selectedProfileId() const { return m_selectedProfileId; }

signals:
    void profileSelected(const QString &profileId);
    void openProfileRequested(const QString &profileId);
    void tabActivated(const QString &tabId);

private:
    void rebuild(const QString &preferredKind, const QString &preferredId);
    void handleCurrentItemChanged(QTreeWidgetItem *current);
    void requestOpenSelectedProfile();
    void updateOpenButton();
    QString currentKind() const;
    QString currentIdentity() const;

    QTreeWidget *m_tree = nullptr;
    QPushButton *m_openProfile = nullptr;
    QVector<SessionProfile> m_profiles;
    QVector<SessionTreeTabEntry> m_tabs;
    QString m_selectedProfileId;
    QString m_currentTabId;
    bool m_openAllowed = false;
};
