#include "PasteDialog.h"

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <utility>

PasteDialog::PasteDialog(QString clipboardSnapshot, PasteTargetGuard target,
                         std::function<bool(QObject *, const QString &)> sendSnapshot, QWidget *parent)
    : QDialog(parent), m_snapshot(std::move(clipboardSnapshot)),
      m_target(std::move(target)), m_sendSnapshot(std::move(sendSnapshot))
{
    setWindowTitle(QStringLiteral("Paste preview"));
    setObjectName(QStringLiteral("pastePreviewDialog"));
    resize(620, 420);

    auto *layout = new QVBoxLayout(this);
    qsizetype utf8Bytes = 0;
    m_oversized = m_snapshot.size() > MaximumUtf8Bytes;
    if (!m_oversized) {
        utf8Bytes = m_snapshot.toUtf8().size();
        m_oversized = utf8Bytes > MaximumUtf8Bytes;
    }
    const QString sizeDescription = m_oversized
        ? QStringLiteral("more than %1 UTF-8 bytes").arg(MaximumUtf8Bytes)
        : QStringLiteral("%1 UTF-8 bytes").arg(utf8Bytes);
    auto *summary = new QLabel(QStringLiteral("Clipboard snapshot: %1 (limit %2).\n"
                                               "Control characters are shown as visible symbols; this preview does not alter the pasted text.")
                                   .arg(sizeDescription).arg(MaximumUtf8Bytes), this);
    summary->setWordWrap(true);
    layout->addWidget(summary);

    m_preview = new QPlainTextEdit(this);
    m_preview->setObjectName(QStringLiteral("pasteVisiblePreview"));
    m_preview->setReadOnly(true);
    m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    if (m_oversized) {
        m_preview->setPlainText(QStringLiteral("Preview omitted because the complete clipboard snapshot exceeds the limit. Nothing will be truncated or sent."));
    } else {
        m_preview->setPlainText(visiblePreview(m_snapshot));
    }
    layout->addWidget(m_preview, 1);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("pasteDialogStatus"));
    m_status->setWordWrap(true);
    if (m_oversized)
        m_status->setText(QStringLiteral("Paste rejected: the snapshot exceeds the 64 KiB UTF-8 limit."));
    layout->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(this);
    m_pasteButton = buttons->addButton(QStringLiteral("Paste"), QDialogButtonBox::AcceptRole);
    m_pasteButton->setObjectName(QStringLiteral("confirmPasteButton"));
    m_pasteButton->setEnabled(!m_oversized);
    auto *cancel = buttons->addButton(QDialogButtonBox::Cancel);
    cancel->setObjectName(QStringLiteral("cancelPasteButton"));
    layout->addWidget(buttons);
    connect(m_pasteButton, &QPushButton::clicked, this, &PasteDialog::confirmSnapshot);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
}

QString PasteDialog::visiblePreview(const QString &text)
{
    QString preview;
    preview.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const ushort value = text.at(i).unicode();
        if (value == '\r') {
            preview += QChar(0x240d);
            if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n')) {
                preview += QChar(0x240a);
                ++i;
            }
            preview += QLatin1Char('\n');
        } else if (value == '\n') {
            preview += QChar(0x240a);
            preview += QLatin1Char('\n');
        } else if (value == '\t') {
            preview += QChar(0x21e5);
        } else if (value < 0x20) {
            preview += QChar(static_cast<ushort>(0x2400 + value));
        } else if (value == 0x7f) {
            preview += QChar(0x2421);
        } else if (value >= 0x80 && value <= 0x9f) {
            preview += QStringLiteral("<U+%1>").arg(value, 4, 16, QLatin1Char('0')).toUpper();
        } else {
            preview += text.at(i);
        }
    }
    return preview;
}

void PasteDialog::confirmSnapshot()
{
    if (m_oversized)
        return;
    if (!m_target.isWritableAndCurrent()) {
        m_status->setText(QStringLiteral("Paste cancelled: the original tab is no longer selected and writable."));
        m_pasteButton->setEnabled(false);
        return;
    }
    if (!m_snapshot.isEmpty() && (!m_sendSnapshot || !m_sendSnapshot(m_target.target(), m_snapshot))) {
        m_status->setText(QStringLiteral("Paste cancelled: the original tab is no longer writable."));
        m_pasteButton->setEnabled(false);
        return;
    }
    accept();
}
