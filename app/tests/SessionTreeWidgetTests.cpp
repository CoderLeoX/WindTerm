#include "../SessionTreeWidget.h"
#include "../SessionTreeOpenController.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <iostream>
#include <utility>

namespace {
int failures = 0;
void expect(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

void clickItem(SessionTreeWidget &tree, QTreeWidgetItem *item, bool doubleClick = false)
{
    if (!item)
        return;
    QTreeWidget *view = tree.treeWidget();
    view->scrollToItem(item);
    QApplication::processEvents();
    const QPoint point = view->visualItemRect(item).center();
    const auto send = [view, &point](QEvent::Type type, Qt::MouseButton button,
                                    Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &event);
    };
    send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
    if (doubleClick) {
        send(QEvent::MouseButtonDblClick, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
    }
    QApplication::processEvents();
}

SessionProfile profile(QString id, QString name)
{
    SessionProfile result;
    result.id = std::move(id);
    result.name = std::move(name);
    result.transport = SessionTransport::Serial;
    return result;
}

void testOpenController()
{
    const QString invalidId = QStringLiteral("11111111-1111-4111-8111-111111111111");
    const QString validId = QStringLiteral("22222222-2222-4222-8222-222222222222");
    SessionProfile invalid = profile(invalidId, QStringLiteral("Missing port"));
    SessionProfile valid = profile(validId, QStringLiteral("Ready"));
    valid.portName = QStringLiteral("/dev/ttyS0");

    SessionTreeWidget tree;
    tree.setProfiles({invalid, valid}, invalidId);
    tree.setOpenAllowed(true);

    int created = 0;
    QString validationError;
    SessionTreeOpenController controller;
    SessionTreeOpenActions actions;
    actions.findProfile = [&](const QString &id) -> const SessionProfile * {
        if (id == invalid.id) return &invalid;
        if (id == valid.id) return &valid;
        return nullptr;
    };
    actions.prepareSelection = [](const QString &) { return true; };
    actions.canOpen = [] { return true; };
    actions.createWorkspaceTab = [&](const SessionProfile &) { ++created; };
    actions.reportValidationError = [&](const QString &error) { validationError = error; };
    controller.bind(&tree, std::move(actions));

    tree.openProfileButton()->click();
    expect(created == 0 && !validationError.isEmpty(),
           "the production open controller rejects an invalid connectable profile without creating a tab");

    tree.setProfiles({invalid, valid}, validId);
    tree.selectProfile(validId);
    tree.openProfileButton()->click();
    expect(created == 1,
           "the production open controller creates exactly one tab for a valid profile");
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    testOpenController();
    SessionTreeWidget tree;
    tree.resize(420, 360);
    tree.show();

    const SessionProfile alpha = profile(QStringLiteral("profile-alpha"), QStringLiteral("Alpha"));
    const SessionProfile beta = profile(QStringLiteral("profile-beta"), QStringLiteral("Beta"));
    tree.setProfiles({alpha, beta}, QString());
    tree.setOpenTabs({
        {QStringLiteral("tab-opening"), QStringLiteral("Opening tab"), QStringLiteral("Opening"), false},
        {QStringLiteral("tab-disconnected"), QStringLiteral("Idle tab"), QStringLiteral("Disconnected"), false},
        {QStringLiteral("tab-cancelling"), QStringLiteral("Cancelling tab"), QStringLiteral("Cancelling"), false},
        {QStringLiteral("tab-closing"), QStringLiteral("Closing tab"), QStringLiteral("Disconnected"), true}
    }, QStringLiteral("tab-opening"));
    tree.setOpenAllowed(true);

    int profileSelections = 0;
    int openRequests = 0;
    int tabActivations = 0;
    QString selectedProfile;
    QString requestedProfile;
    QString activatedTab;
    QObject::connect(&tree, &SessionTreeWidget::profileSelected, &tree,
                     [&](const QString &id) { ++profileSelections; selectedProfile = id; });
    QObject::connect(&tree, &SessionTreeWidget::openProfileRequested, &tree,
                     [&](const QString &id) { ++openRequests; requestedProfile = id; });
    QObject::connect(&tree, &SessionTreeWidget::tabActivated, &tree,
                     [&](const QString &id) { ++tabActivations; activatedTab = id; });

    clickItem(tree, tree.profileItem(alpha.id));
    expect(profileSelections == 1 && selectedProfile == alpha.id,
           "clicking a saved profile selects its stable ID");
    expect(openRequests == 0, "profile selection alone does not open or connect a session");
    clickItem(tree, tree.profileItem(alpha.id), true);
    expect(openRequests == 0, "double-clicking a saved profile still does not open or connect");
    tree.openProfileButton()->click();
    expect(openRequests == 1 && requestedProfile == alpha.id,
           "explicit Open profile button requests exactly one open for the selected ID");

    clickItem(tree, tree.tabItem(QStringLiteral("tab-opening")));
    expect(tabActivations == 1 && activatedTab == QStringLiteral("tab-opening"),
           "selecting an open-tab row activates that stable tab ID only");
    expect(openRequests == 1, "tab selection does not create or reconnect a profile");
    expect(tree.tabState(QStringLiteral("tab-opening")) == QStringLiteral("Opening")
           && tree.tabState(QStringLiteral("tab-disconnected")) == QStringLiteral("Disconnected")
           && tree.tabState(QStringLiteral("tab-cancelling")) == QStringLiteral("Cancelling")
           && tree.tabState(QStringLiteral("tab-closing")) == QStringLiteral("Closing"),
           "tree exposes opening, disconnected, cancelling, and closing states");
    expect(tree.tabItem(QStringLiteral("tab-closing")) != nullptr,
           "closing row remains present until the owner removes the retired tab");

    tree.setOpenAllowed(false); // MainWindow does this for a close wave or full workspace.
    expect(!tree.openProfileButton()->isEnabled(), "close wave disables explicit profile open");
    tree.openProfileButton()->click();
    expect(openRequests == 1, "disabled close-wave open control dispatches no request");

    tree.setProfiles({beta}, QString()); // The old Alpha item ID is now stale.
    expect(tree.profileItem(alpha.id) == nullptr && !tree.openProfileButton()->isEnabled(),
           "removed profile ID cannot remain as a selectable/openable stale tree item");
    tree.openProfileButton()->click();
    expect(openRequests == 1, "stale profile selection cannot trigger an open callback");

    tree.setOpenAllowed(true);
    tree.setOpenTabs({
        {QStringLiteral("tab-opening"), QStringLiteral("Opening tab"), QStringLiteral("Connected"), false}
    }, QStringLiteral("tab-opening")); // Simulates the retired close-wave rows being removed.
    expect(tree.tabItem(QStringLiteral("tab-closing")) == nullptr,
           "retired tab disappears from the open-tabs group only after model removal");
    return failures == 0 ? 0 : 1;
}
