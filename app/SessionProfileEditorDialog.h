#pragma once

#include "SessionProfile.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QSpinBox;

class SessionProfileEditorDialog final : public QDialog
{
    Q_OBJECT

public:
    explicit SessionProfileEditorDialog(const SessionProfile &profile, QWidget *parent = nullptr);
    SessionProfile profile() const;

private:
    void acceptIfValid();

    SessionProfile m_profile;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_portName = nullptr;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_username = nullptr;
    QLineEdit *m_keyPath = nullptr;
    QComboBox *m_baud = nullptr;
    QComboBox *m_dataBits = nullptr;
    QComboBox *m_parity = nullptr;
    QComboBox *m_stopBits = nullptr;
    QComboBox *m_flowControl = nullptr;
    QComboBox *m_authMode = nullptr;
    QSpinBox *m_port = nullptr;
    QComboBox *m_localShell = nullptr;
    QLineEdit *m_workingDirectory = nullptr;
};
