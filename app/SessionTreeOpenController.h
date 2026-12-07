#pragma once

#include "SessionProfile.h"

#include <QObject>
#include <functional>

class SessionTreeWidget;

struct SessionTreeOpenActions
{
    std::function<const SessionProfile *(const QString &)> findProfile;
    std::function<bool(const QString &)> prepareSelection;
    std::function<bool()> canOpen;
    std::function<void(const SessionProfile &)> createWorkspaceTab;
    std::function<void(const QString &)> reportValidationError;
};

class SessionTreeOpenController final : public QObject
{
    Q_OBJECT

public:
    explicit SessionTreeOpenController(QObject *parent = nullptr) : QObject(parent) {}

    void bind(SessionTreeWidget *tree, SessionTreeOpenActions actions);
    bool openProfile(const QString &profileId);

private:
    SessionTreeOpenActions m_actions;
};
