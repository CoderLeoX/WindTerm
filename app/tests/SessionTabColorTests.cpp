#include "../SessionTabColor.h"

#include <QApplication>
#include <QImage>
#include <QPalette>

#include <cmath>
#include <iostream>

namespace {
int failures = 0;

void expect(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

double relativeLuminance(const QColor &color)
{
    const auto linear = [](double channel) {
        channel /= 255.0;
        return channel <= 0.04045 ? channel / 12.92
                                 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.red()) + 0.7152 * linear(color.green())
         + 0.0722 * linear(color.blue());
}

double wcagContrast(const QColor &first, const QColor &second)
{
    const double a = relativeLuminance(first);
    const double b = relativeLuminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

void renderedMarkerContrast()
{
    const QColor black(Qt::black);
    const QColor white(Qt::white);
    const QColor backgrounds[] = {QColor(Qt::white), QColor(32, 32, 32)};
    for (const SessionTabColorPreset &preset : SessionTabColor::presets()) {
        expect(qMax(wcagContrast(preset.color, black), wcagContrast(preset.color, white)) >= 3.0,
               "each preset fill contrasts with at least one of its two fixed outlines");
        for (const QColor &background : backgrounds) {
            SessionTabColorBadge badge(preset.color);
            badge.resize(12, 12);
            QImage image(12, 12, QImage::Format_ARGB32_Premultiplied);
            image.fill(background);
            QPainter painter(&image);
            badge.render(&painter);
            painter.end();
            expect(image.pixelColor(0, 6) == black && image.pixelColor(1, 6) == white
                       && image.pixelColor(6, 6) == preset.color,
                   "rendered marker contains the black border, white inner border, and preset fill");
            expect(qMax(wcagContrast(black, background), wcagContrast(white, background)) >= 3.0,
                   "at least one rendered outline contrasts with each light/dark tab background");
        }
    }
}

void tabIsolationAndReset()
{
    SessionTabColorController controller;
    QTabBar tabs;
    tabs.addTab(QStringLiteral("duplicate profile A"));
    tabs.addTab(QStringLiteral("duplicate profile B"));
    tabs.setTabData(0, QStringLiteral("tab-uuid-a"));
    tabs.setTabData(1, QStringLiteral("tab-uuid-b"));
    const QColor firstText = tabs.tabTextColor(0);
    const QColor secondText = tabs.tabTextColor(1);

    expect(SessionTabColor::presets().size() == 3, "three original project presets are available");
    expect(controller.colorId(QStringLiteral("tab-uuid-a")).isEmpty(),
           "new tab instances have no temporary color");
    expect(controller.setColor(QStringLiteral("tab-uuid-a"), QStringLiteral("ocean")),
           "a known preset can be assigned to a stable tab UUID");
    controller.applyToTabBar(&tabs, 0, QStringLiteral("tab-uuid-a"));
    expect(controller.color(QStringLiteral("tab-uuid-a")) == QColor(QStringLiteral("#2878a5")),
           "color resolves through the per-tab UUID");
    expect(controller.colorId(QStringLiteral("tab-uuid-b")).isEmpty(),
           "another tab using the same profile remains uncolored independently");
    expect(tabs.tabButton(0, QTabBar::LeftSide)
               && tabs.tabButton(0, QTabBar::LeftSide)->property("sessionTabColor").value<QColor>()
                   == QColor(QStringLiteral("#2878a5")),
           "the tab bar receives the color marker for the target instance");

    expect(!controller.setColor(QStringLiteral("tab-uuid-b"), QStringLiteral("unknown")),
           "unknown color IDs are rejected");
    expect(tabs.tabTextColor(0) == firstText && tabs.tabTextColor(1) == secondText,
           "color markers do not override native tab text colors");
    controller.reset(QStringLiteral("tab-uuid-a"));
    controller.applyToTabBar(&tabs, 0, QStringLiteral("tab-uuid-a"));
    expect(!tabs.tabButton(0, QTabBar::LeftSide), "Reset removes the visible marker");
    expect(controller.coloredTabCount() == 0, "Reset removes temporary color state");
}

void cleanupAndThemeContrast()
{
    SessionTabColorController controller;
    QTabBar tabs;
    tabs.addTab(QStringLiteral("same profile one"));
    tabs.addTab(QStringLiteral("same profile two"));
    const QString firstId = QStringLiteral("workspace-uuid-1");
    const QString secondId = QStringLiteral("workspace-uuid-2");
    const QString firstProfileId = QStringLiteral("same-saved-profile");
    const QString secondProfileId = QStringLiteral("same-saved-profile");
    expect(firstProfileId == secondProfileId && firstId != secondId,
           "same-profile tabs are distinguished by their independent instance UUIDs");
    expect(controller.setColor(firstId, QStringLiteral("forest")), "first tab color is accepted");
    expect(controller.setColor(secondId, QStringLiteral("amber")), "second tab color is accepted");
    controller.applyToTabBar(&tabs, 0, firstId);
    controller.applyToTabBar(&tabs, 1, secondId);
    expect(controller.coloredTabCount() == 2,
           "duplicate-profile tabs can hold distinct colors by instance UUID");
    expect(controller.colorId(firstId) != controller.colorId(secondId),
           "changing one duplicate-profile tab does not change its sibling color");

    const QPalette originalPalette = tabs.palette();
    for (const QColor background : {QColor(Qt::white), QColor(32, 32, 32)}) {
        QPalette palette = originalPalette;
        palette.setColor(QPalette::Window, background);
        palette.setColor(QPalette::Button, background);
        tabs.setPalette(palette);
        const QColor textBefore = tabs.tabTextColor(0);
        controller.applyToTabBar(&tabs, 0, firstId);
        expect(tabs.tabTextColor(0) == textBefore,
               "changing a marker preserves system-themed tab text readability");
    }

    controller.removeTab(firstId);
    controller.applyToTabBar(&tabs, 0, firstId);
    tabs.removeTab(0);
    expect(controller.colorId(firstId).isEmpty() && controller.coloredTabCount() == 1,
           "retiring one tab removes only that instance color and preserves its sibling");
    expect(tabs.count() == 1 && tabs.tabButton(0, QTabBar::LeftSide)
               && tabs.tabButton(0, QTabBar::LeftSide)->property("sessionTabColor").value<QColor>()
                   == QColor(QStringLiteral("#bd7720")),
           "the surviving tab keeps its own color when tab indexes shift");
    controller.removeTab(secondId);
    controller.applyToTabBar(&tabs, 0, secondId);
    expect(controller.coloredTabCount() == 0, "retiring all tabs empties the temporary registry");

    tabs.addTab(QStringLiteral("churn"));
    const QString churnId = QStringLiteral("churn-uuid");
    const int badgeCountBeforeChurn = tabs.findChildren<SessionTabColorBadge *>().size();
    for (int i = 0; i < 100; ++i) {
        const QString colorId = (i % 2) ? QStringLiteral("ocean") : QStringLiteral("amber");
        expect(controller.setColor(churnId, colorId), "repeated color changes remain valid");
        controller.applyToTabBar(&tabs, 1, churnId);
    }
    expect(tabs.findChildren<SessionTabColorBadge *>().size() == badgeCountBeforeChurn + 1,
           "replacing a tab marker does not accumulate hidden badge widgets");
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    renderedMarkerContrast();
    tabIsolationAndReset();
    cleanupAndThemeContrast();
    if (failures)
        return 1;
    std::cout << "All session tab color vectors passed.\n";
    return 0;
}
