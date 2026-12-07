#pragma once

#include <QColor>
#include <QHash>
#include <QPaintEvent>
#include <QPainter>
#include <QString>
#include <QTabBar>
#include <QVariant>
#include <QVector>
#include <QWidget>

struct SessionTabColorPreset
{
    QString id;
    QString label;
    QColor color;
};

class SessionTabColor final
{
public:
    static QVector<SessionTabColorPreset> presets()
    {
        return {
            {QStringLiteral("ocean"), QStringLiteral("Ocean"), QColor(QStringLiteral("#2878a5"))},
            {QStringLiteral("forest"), QStringLiteral("Forest"), QColor(QStringLiteral("#3f8657"))},
            {QStringLiteral("amber"), QStringLiteral("Amber"), QColor(QStringLiteral("#bd7720"))}
        };
    }

    static const SessionTabColorPreset *preset(const QString &id)
    {
        static const QVector<SessionTabColorPreset> values = presets();
        for (const SessionTabColorPreset &value : values) {
            if (value.id == id)
                return &value;
        }
        return nullptr;
    }

};

// A nested black/white border keeps the color marker visible on either light
// or dark native tab backgrounds without changing the tab text palette.
class SessionTabColorBadge final : public QWidget
{
public:
    explicit SessionTabColorBadge(const QColor &color, QWidget *parent = nullptr)
        : QWidget(parent), m_color(color)
    {
        setFixedSize(12, 12);
        setAccessibleName(QStringLiteral("Session tab color marker"));
        setProperty("sessionTabColor", color);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        painter.fillRect(rect().adjusted(1, 1, -1, -1), Qt::white);
        painter.fillRect(rect().adjusted(2, 2, -2, -2), m_color);
    }

private:
    QColor m_color;
};

class SessionTabColorController final
{
public:
    bool setColor(const QString &tabId, const QString &colorId)
    {
        if (tabId.isEmpty() || !SessionTabColor::preset(colorId))
            return false;
        m_colors.insert(tabId, colorId);
        return true;
    }

    void reset(const QString &tabId) { m_colors.remove(tabId); }
    void removeTab(const QString &tabId) { m_colors.remove(tabId); }
    QString colorId(const QString &tabId) const { return m_colors.value(tabId); }
    QColor color(const QString &tabId) const
    {
        const SessionTabColorPreset *value = SessionTabColor::preset(colorId(tabId));
        return value ? value->color : QColor();
    }
    int coloredTabCount() const { return m_colors.size(); }

    void applyToTabBar(QTabBar *bar, int index, const QString &tabId) const
    {
        if (!bar || index < 0 || index >= bar->count())
            return;
        const QColor marker = color(tabId);
        QWidget *oldButton = bar->tabButton(index, QTabBar::LeftSide);
        if (oldButton) {
            bar->setTabButton(index, QTabBar::LeftSide, nullptr);
            delete oldButton;
        }
        if (marker.isValid())
            bar->setTabButton(index, QTabBar::LeftSide,
                              new SessionTabColorBadge(marker, bar));
    }

private:
    QHash<QString, QString> m_colors;
};
