#pragma once

#include <QDialog>
#include <QPointer>
#include <QString>

#include <functional>
#include <utility>

class QObject;
class QLabel;
class QPlainTextEdit;
class QPushButton;

class PasteTargetGuard final
{
public:
    using Validator = std::function<bool(QObject *, const QString &)>;
    PasteTargetGuard(QObject *target, QString identity, Validator validator)
        : m_target(target), m_identity(std::move(identity)), m_validator(std::move(validator)) {}
    QObject *target() const { return m_target.data(); }
    bool isWritableAndCurrent() const
    {
        return m_target && !m_identity.isEmpty() && m_validator
            && m_validator(m_target.data(), m_identity);
    }

private:
    QPointer<QObject> m_target;
    QString m_identity;
    Validator m_validator;
};

class PasteDialog final : public QDialog
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumUtf8Bytes = 64 * 1024;

    PasteDialog(QString clipboardSnapshot, PasteTargetGuard target,
                std::function<bool(QObject *, const QString &)> sendSnapshot, QWidget *parent = nullptr);

    static QString visiblePreview(const QString &text);
    QPlainTextEdit *previewEditor() const { return m_preview; }
    QPushButton *pasteButton() const { return m_pasteButton; }
    QString clipboardSnapshot() const { return m_snapshot; }

private:
    void confirmSnapshot();

    QString m_snapshot;
    PasteTargetGuard m_target;
    std::function<bool(QObject *, const QString &)> m_sendSnapshot;
    QPlainTextEdit *m_preview = nullptr;
    QPushButton *m_pasteButton = nullptr;
    QLabel *m_status = nullptr;
    bool m_oversized = false;
};
