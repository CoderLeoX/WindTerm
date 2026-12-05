#pragma once

#include "SessionCatalogStore.h"

#include <QDialog>
#include <functional>

class QListWidget;
class QListWidgetItem;
class QPushButton;

class SessionCatalogDialog final : public QDialog
{
    Q_OBJECT

public:
    SessionCatalogDialog(SessionCatalogStore *store, bool legacyNetworkAvailable,
                         QString activeProfileId, QWidget *parent = nullptr,
                         std::function<bool(const QString &)> profileInUse = {});

signals:
    void catalogChanged(const QString &selectedProfileId);

private:
    QString currentProfileId() const;
    void refreshList(const QString &selectId = QString());
    void updateButtons();
    void createProfile();
    void editProfile();
    void duplicateProfile();
    void deleteProfile();
    void importLegacyNetworkSettings();
    void reportWriteError(const QString &title, const QString &error);

    SessionCatalogStore *m_store = nullptr;
    QListWidget *m_list = nullptr;
    QListWidgetItem *m_currentItem = nullptr;
    QPushButton *m_create = nullptr;
    QPushButton *m_edit = nullptr;
    QPushButton *m_duplicate = nullptr;
    QPushButton *m_delete = nullptr;
    QPushButton *m_import = nullptr;
    QString m_activeProfileId;
    bool m_legacyNetworkAvailable = false;
    std::function<bool(const QString &)> m_profileInUse;
};
