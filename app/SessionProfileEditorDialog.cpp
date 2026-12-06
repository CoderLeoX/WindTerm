#include "SessionProfileEditorDialog.h"
#include "SerialBaudRateOptions.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QDir>
#include <QFileDialog>

SessionProfileEditorDialog::SessionProfileEditorDialog(const SessionProfile &profile, QWidget *parent)
    : QDialog(parent), m_profile(profile)
{
    setWindowTitle(QStringLiteral("Edit %1 profile").arg(sessionTransportLabel(profile.transport)));
    setModal(true);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    m_name = new QLineEdit(profile.name, this);
    m_name->setObjectName(QStringLiteral("profileName"));
    form->addRow(QStringLiteral("Name"), m_name);

    if (profile.transport == SessionTransport::Serial) {
        m_portName = new QLineEdit(profile.portName, this);
        m_portName->setObjectName(QStringLiteral("profileSerialPort"));
        m_baud = new QComboBox(this);
        SerialBaudRateOptions::configure(m_baud);
        m_baud->setObjectName(QStringLiteral("profileSerialBaudRate"));
        m_dataBits = new QComboBox(this);
        for (int bits : {5, 6, 7, 8})
            m_dataBits->addItem(QString::number(bits), bits);
        m_parity = new QComboBox(this);
        for (const auto &entry : {qMakePair(QStringLiteral("None"), QStringLiteral("none")),
                                  qMakePair(QStringLiteral("Even"), QStringLiteral("even")),
                                  qMakePair(QStringLiteral("Odd"), QStringLiteral("odd")),
                                  qMakePair(QStringLiteral("Space"), QStringLiteral("space")),
                                  qMakePair(QStringLiteral("Mark"), QStringLiteral("mark"))})
            m_parity->addItem(entry.first, entry.second);
        m_stopBits = new QComboBox(this);
        m_stopBits->addItem(QStringLiteral("1"), QStringLiteral("1"));
        m_stopBits->addItem(QStringLiteral("1.5"), QStringLiteral("1.5"));
        m_stopBits->addItem(QStringLiteral("2"), QStringLiteral("2"));
        m_flowControl = new QComboBox(this);
        m_flowControl->addItem(QStringLiteral("None"), QStringLiteral("none"));
        m_flowControl->addItem(QStringLiteral("Hardware"), QStringLiteral("hardware"));
        m_flowControl->addItem(QStringLiteral("Software"), QStringLiteral("software"));
        SerialBaudRateOptions::select(m_baud, profile.baudRate);
        m_dataBits->setCurrentIndex(m_dataBits->findData(profile.dataBits));
        m_parity->setCurrentIndex(m_parity->findData(profile.parity));
        m_stopBits->setCurrentIndex(m_stopBits->findData(profile.stopBits));
        m_flowControl->setCurrentIndex(m_flowControl->findData(profile.flowControl));
        form->addRow(QStringLiteral("Port name"), m_portName);
        form->addRow(QStringLiteral("Baud rate"), m_baud);
        form->addRow(QStringLiteral("Data bits"), m_dataBits);
        form->addRow(QStringLiteral("Parity"), m_parity);
        form->addRow(QStringLiteral("Stop bits"), m_stopBits);
        form->addRow(QStringLiteral("Flow control"), m_flowControl);
    } else if (profile.transport == SessionTransport::LocalShell) {
        m_localShell = new QComboBox(this);
#ifdef Q_OS_WIN
        m_localShell->addItem(QStringLiteral("Command Prompt"), QStringLiteral("cmd"));
        m_localShell->addItem(QStringLiteral("PowerShell"), QStringLiteral("powershell"));
        m_localShell->addItem(QStringLiteral("PowerShell Core"), QStringLiteral("pwsh"));
#else
        m_localShell->addItem(QStringLiteral("Bash"), QStringLiteral("bash"));
        m_localShell->addItem(QStringLiteral("Zsh"), QStringLiteral("zsh"));
        m_localShell->addItem(QStringLiteral("PowerShell Core"), QStringLiteral("pwsh"));
#endif
        int shellIndex = m_localShell->findData(profile.localShell);
        if (shellIndex < 0)
            shellIndex = m_localShell->findData(
#ifdef Q_OS_WIN
                QStringLiteral("powershell")
#else
                QStringLiteral("bash")
#endif
            );
        m_localShell->setCurrentIndex(shellIndex);
        m_workingDirectory = new QLineEdit(profile.workingDirectory, this);
        auto *browse = new QPushButton(QStringLiteral("Browse…"), this);
        auto *row = new QHBoxLayout;
        row->addWidget(m_workingDirectory, 1);
        row->addWidget(browse);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString directory = QFileDialog::getExistingDirectory(this,
                QStringLiteral("Choose working directory"), m_workingDirectory->text());
            if (!directory.isEmpty()) m_workingDirectory->setText(directory);
        });
        form->addRow(QStringLiteral("Shell"), m_localShell);
        form->addRow(QStringLiteral("Working directory"), row);
        auto *notice = new QLabel(QStringLiteral(
            "Runs with the application's current user identity and inherited environment; TERM is set to dumb. No administrator shell is provided."), this);
        notice->setWordWrap(true);
        form->addRow(notice);
    } else {
        m_host = new QLineEdit(profile.host, this);
        m_host->setObjectName(QStringLiteral("profileHost"));
        m_port = new QSpinBox(this);
        m_port->setRange(0, 65535);
        m_port->setSpecialValueText(QStringLiteral("(not set)"));
        m_port->setValue(profile.port);
        form->addRow(QStringLiteral("Host"), m_host);
        form->addRow(QStringLiteral("Port"), m_port);
        if (profile.transport == SessionTransport::Ssh) {
            m_username = new QLineEdit(profile.username, this);
            m_authMode = new QComboBox(this);
            m_authMode->addItem(QStringLiteral("Password (prompt when connecting)"), QStringLiteral("password"));
            m_authMode->addItem(QStringLiteral("Private key"), QStringLiteral("privateKey"));
            m_keyPath = new QLineEdit(profile.privateKeyPath, this);
            auto *browse = new QPushButton(QStringLiteral("Browse…"), this);
            auto *keyRow = new QHBoxLayout;
            keyRow->addWidget(m_keyPath, 1);
            keyRow->addWidget(browse);
            m_authMode->setCurrentIndex(m_authMode->findData(profile.authMode));
            m_keyPath->setVisible(profile.authMode == QStringLiteral("privateKey"));
            browse->setVisible(profile.authMode == QStringLiteral("privateKey"));
            connect(m_authMode, qOverload<int>(&QComboBox::currentIndexChanged), this,
                    [this, browse] {
                const bool visible = m_authMode->currentData().toString() == QStringLiteral("privateKey");
                m_keyPath->setVisible(visible);
                browse->setVisible(visible);
            });
            connect(browse, &QPushButton::clicked, this, [this] {
                const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Choose private key"),
                    m_keyPath->text(), QStringLiteral("All files (*)"));
                if (!path.isEmpty()) m_keyPath->setText(path);
            });
            form->addRow(QStringLiteral("Username"), m_username);
            form->addRow(QStringLiteral("Authentication"), m_authMode);
            form->addRow(QStringLiteral("Private key path"), keyRow);
            auto *notice = new QLabel(QStringLiteral("Password and private-key passphrase are requested only when connecting and are never stored in this profile."), this);
            notice->setWordWrap(true);
            form->addRow(notice);
        }
    }
    layout->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SessionProfileEditorDialog::acceptIfValid);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

SessionProfile SessionProfileEditorDialog::profile() const
{
    SessionProfile result = m_profile;
    result.name = m_name->text().trimmed();
    if (result.transport == SessionTransport::Serial) {
        result.portName = m_portName->text();
        result.baudRate = SerialBaudRateOptions::value(m_baud);
        result.dataBits = m_dataBits->currentData().toInt();
        result.parity = m_parity->currentData().toString();
        result.stopBits = m_stopBits->currentData().toString();
        result.flowControl = m_flowControl->currentData().toString();
    } else if (result.transport == SessionTransport::LocalShell) {
        result.localShell = m_localShell->currentData().toString();
        result.workingDirectory = m_workingDirectory->text().trimmed();
    } else {
        result.host = m_host->text();
        result.port = m_port->value();
        if (result.transport == SessionTransport::Ssh) {
            result.username = m_username->text();
            result.authMode = m_authMode->currentData().toString();
            result.privateKeyPath = m_keyPath->text();
        }
    }
    return result;
}

void SessionProfileEditorDialog::acceptIfValid()
{
    QString error;
    if (!validateSessionProfile(profile(), &error)) {
        QMessageBox::warning(this, QStringLiteral("Profile is not valid"), error);
        return;
    }
    accept();
}
