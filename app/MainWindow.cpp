#include "MainWindow.h"
#include "LegacySerialProfileMigration.h"
#include "SessionCatalogDialog.h"
#include "SftpBrowserDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QInputDialog>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QSignalBlocker>
#include <QSettings>
#include <QStatusBar>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QStandardPaths>
#include <QDir>
#include <QCloseEvent>
#include <QUuid>

#include <utility>
#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

bool setComboData(QComboBox *combo, const QVariant &value)
{
    const int index = combo->findData(value);
    if (index < 0)
        return false;
    combo->setCurrentIndex(index);
    return true;
}

QString parityName(int value)
{
    switch (static_cast<QSerialPort::Parity>(value)) {
    case QSerialPort::NoParity: return QStringLiteral("none");
    case QSerialPort::EvenParity: return QStringLiteral("even");
    case QSerialPort::OddParity: return QStringLiteral("odd");
    case QSerialPort::SpaceParity: return QStringLiteral("space");
    case QSerialPort::MarkParity: return QStringLiteral("mark");
    }
    return {};
}

bool processIsElevated(bool *known = nullptr)
{
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (known) *known = false;
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD bytes = 0;
    const bool queried = GetTokenInformation(token, TokenElevation, &elevation,
                                              sizeof(elevation), &bytes) != 0;
    const bool elevated = queried && elevation.TokenIsElevated != 0;
    CloseHandle(token);
    if (known) *known = queried && bytes == sizeof(elevation);
    return elevated;
#else
    if (known) *known = true;
    return false;
#endif
}

QString stopBitsName(int value)
{
    switch (static_cast<QSerialPort::StopBits>(value)) {
    case QSerialPort::OneStop: return QStringLiteral("1");
    case QSerialPort::OneAndHalfStop: return QStringLiteral("1.5");
    case QSerialPort::TwoStop: return QStringLiteral("2");
    }
    return {};
}

QString flowControlName(int value)
{
    switch (static_cast<QSerialPort::FlowControl>(value)) {
    case QSerialPort::NoFlowControl: return QStringLiteral("none");
    case QSerialPort::HardwareControl: return QStringLiteral("hardware");
    case QSerialPort::SoftwareControl: return QStringLiteral("software");
    }
    return {};
}

int parityValue(const QString &value)
{
    if (value == QStringLiteral("even")) return QSerialPort::EvenParity;
    if (value == QStringLiteral("odd")) return QSerialPort::OddParity;
    if (value == QStringLiteral("space")) return QSerialPort::SpaceParity;
    if (value == QStringLiteral("mark")) return QSerialPort::MarkParity;
    return QSerialPort::NoParity;
}

int stopBitsValue(const QString &value)
{
    if (value == QStringLiteral("1.5")) return QSerialPort::OneAndHalfStop;
    if (value == QStringLiteral("2")) return QSerialPort::TwoStop;
    return QSerialPort::OneStop;
}

int flowControlValue(const QString &value)
{
    if (value == QStringLiteral("hardware")) return QSerialPort::HardwareControl;
    if (value == QStringLiteral("software")) return QSerialPort::SoftwareControl;
    return QSerialPort::NoFlowControl;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Session Catalog"));
    resize(820, 600);

    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);

    m_transport = new QComboBox(central);
    m_transport->addItem(QStringLiteral("Serial"), QStringLiteral("Serial"));
    m_transport->addItem(QStringLiteral("Raw TCP (unencrypted)"), QStringLiteral("TCP"));
    m_transport->addItem(QStringLiteral("Telnet (unencrypted)"), QStringLiteral("Telnet"));
    m_transport->addItem(QStringLiteral("SSH (encrypted; TERM=dumb)"), QStringLiteral("SSH"));
    m_transport->addItem(QStringLiteral("Local Shell (TERM=dumb)"), QStringLiteral("Local Shell"));
    m_transport->setEnabled(false);
    layout->addWidget(m_transport);

    auto *profileRow = new QHBoxLayout;
    m_profiles = new QComboBox(central);
    m_profiles->setMinimumContentsLength(24);
    m_profiles->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_profiles->setObjectName(QStringLiteral("profileSelector"));
    m_profiles->setEnabled(false);
    m_saveProfile = new QPushButton(QStringLiteral("Save profile"), central);
    m_saveProfile->setObjectName(QStringLiteral("saveProfileButton"));
    m_saveProfile->setEnabled(false);
    m_manageProfiles = new QPushButton(QStringLiteral("Manage profiles…"), central);
    m_manageProfiles->setEnabled(false);
    m_manageProfiles->setObjectName(QStringLiteral("manageProfilesButton"));
    profileRow->addWidget(m_profiles, 1);
    profileRow->addWidget(m_saveProfile);
    profileRow->addWidget(m_manageProfiles);
    layout->addLayout(profileRow);

    m_serialConfig = new QGroupBox(QStringLiteral("Serial connection"), central);
    auto *form = new QFormLayout;

    m_port = new QComboBox(m_serialConfig);
    auto *refresh = new QPushButton(QStringLiteral("Refresh ports"), m_serialConfig);
    auto *portRow = new QHBoxLayout;
    portRow->addWidget(m_port, 1);
    portRow->addWidget(refresh);
    form->addRow(QStringLiteral("Port"), portRow);

    m_baud = new QComboBox(m_serialConfig);
    for (const int baud : {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400})
        m_baud->addItem(QString::number(baud), baud);
    m_baud->setCurrentIndex(m_baud->findData(115200));

    m_dataBits = new QComboBox(m_serialConfig);
    for (const int bits : {5, 6, 7, 8})
        m_dataBits->addItem(QString::number(bits), bits);
    m_dataBits->setCurrentIndex(m_dataBits->findData(8));

    m_parity = new QComboBox(m_serialConfig);
    m_parity->addItem(QStringLiteral("None"), QSerialPort::NoParity);
    m_parity->addItem(QStringLiteral("Even"), QSerialPort::EvenParity);
    m_parity->addItem(QStringLiteral("Odd"), QSerialPort::OddParity);
    m_parity->addItem(QStringLiteral("Space"), QSerialPort::SpaceParity);
    m_parity->addItem(QStringLiteral("Mark"), QSerialPort::MarkParity);

    m_stopBits = new QComboBox(m_serialConfig);
    m_stopBits->addItem(QStringLiteral("1"), QSerialPort::OneStop);
    m_stopBits->addItem(QStringLiteral("1.5"), QSerialPort::OneAndHalfStop);
    m_stopBits->addItem(QStringLiteral("2"), QSerialPort::TwoStop);

    m_flowControl = new QComboBox(m_serialConfig);
    m_flowControl->addItem(QStringLiteral("None"), QSerialPort::NoFlowControl);
    m_flowControl->addItem(QStringLiteral("Hardware"), QSerialPort::HardwareControl);
    m_flowControl->addItem(QStringLiteral("Software"), QSerialPort::SoftwareControl);

    form->addRow(QStringLiteral("Baud rate"), m_baud);
    form->addRow(QStringLiteral("Data bits"), m_dataBits);
    form->addRow(QStringLiteral("Parity"), m_parity);
    form->addRow(QStringLiteral("Stop bits"), m_stopBits);
    form->addRow(QStringLiteral("Flow control"), m_flowControl);
    m_serialConfig->setLayout(form);
    layout->addWidget(m_serialConfig);

    m_tcpConfig = new QGroupBox(QStringLiteral("Network connection (unencrypted)"), central);
    auto *tcpForm = new QFormLayout(m_tcpConfig);
    m_host = new QLineEdit(m_tcpConfig);
    m_host->setPlaceholderText(QStringLiteral("Host name, IPv4, or IPv6"));
    m_tcpPort = new QSpinBox(m_tcpConfig);
    m_tcpPort->setRange(0, 65535);
    m_tcpPort->setValue(0);
    m_tcpPort->setSpecialValueText(QStringLiteral("(required: 1–65535)"));
    tcpForm->addRow(QStringLiteral("Host"), m_host);
    tcpForm->addRow(QStringLiteral("Port"), m_tcpPort);
    m_tcpConfig->hide();
    layout->addWidget(m_tcpConfig);

    m_sshConfig = new QGroupBox(QStringLiteral("SSH authentication · TERM=dumb (limited full-screen support)"), central);
    auto *sshForm = new QFormLayout(m_sshConfig);
    m_sshUsername = new QLineEdit(m_sshConfig);
    m_sshUsername->setPlaceholderText(QStringLiteral("Remote account name"));
    sshForm->addRow(QStringLiteral("Username"), m_sshUsername);
    m_sshAuthMode = new QComboBox(m_sshConfig);
    m_sshAuthMode->addItem(QStringLiteral("Password"), QStringLiteral("password"));
    m_sshAuthMode->addItem(QStringLiteral("Private key"), QStringLiteral("privateKey"));
    sshForm->addRow(QStringLiteral("Authentication"), m_sshAuthMode);
    m_sshKeyPath = new QLineEdit(m_sshConfig);
    m_sshKeyPath->setPlaceholderText(QStringLiteral("Path to private-key file"));
    m_sshBrowseKey = new QPushButton(QStringLiteral("Browse…"), m_sshConfig);
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_sshKeyPath, 1);
    keyRow->addWidget(m_sshBrowseKey);
    sshForm->addRow(QStringLiteral("Private key"), keyRow);
    m_sshConfig->hide();
    layout->addWidget(m_sshConfig);

    m_localShellConfig = new QGroupBox(QStringLiteral("Local Shell · TERM=dumb · current user"), central);
    auto *localForm = new QFormLayout(m_localShellConfig);
    m_localShell = new QComboBox(m_localShellConfig);
#ifdef Q_OS_WIN
    m_localShell->addItem(QStringLiteral("Command Prompt"), QStringLiteral("cmd"));
    m_localShell->addItem(QStringLiteral("PowerShell"), QStringLiteral("powershell"));
    m_localShell->addItem(QStringLiteral("PowerShell Core"), QStringLiteral("pwsh"));
#else
    m_localShell->addItem(QStringLiteral("Bash"), QStringLiteral("bash"));
    m_localShell->addItem(QStringLiteral("Zsh"), QStringLiteral("zsh"));
    m_localShell->addItem(QStringLiteral("PowerShell Core"), QStringLiteral("pwsh"));
#endif
    m_localWorkingDirectory = new QLineEdit(m_localShellConfig);
    auto *browseWorkingDirectory = new QPushButton(QStringLiteral("Browse…"), m_localShellConfig);
    auto *workingDirectoryRow = new QHBoxLayout;
    workingDirectoryRow->addWidget(m_localWorkingDirectory, 1);
    workingDirectoryRow->addWidget(browseWorkingDirectory);
    localForm->addRow(QStringLiteral("Shell"), m_localShell);
    localForm->addRow(QStringLiteral("Working directory"), workingDirectoryRow);
    auto *identityNote = new QLabel(QStringLiteral(
        "Runs as the application's current user. If the application is elevated, the shell inherits that identity. No administrator-shell mode is provided."), m_localShellConfig);
    identityNote->setWordWrap(true);
    localForm->addRow(identityNote);
    connect(browseWorkingDirectory, &QPushButton::clicked, this, [this] {
        const QString directory = QFileDialog::getExistingDirectory(this,
            QStringLiteral("Choose working directory"), m_localWorkingDirectory->text());
        if (!directory.isEmpty()) m_localWorkingDirectory->setText(directory);
    });
    connect(m_localShell, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this] { markProfileDirty(); });
    connect(m_localWorkingDirectory, &QLineEdit::textChanged, this,
            [this] { markProfileDirty(); });
    m_localShellConfig->hide();
    layout->addWidget(m_localShellConfig);

    m_connectionSummary = new QLabel(central);
    m_connectionSummary->setWordWrap(true);
    layout->addWidget(m_connectionSummary);

    auto *connectionRow = new QHBoxLayout;
    m_connect = new QPushButton(QStringLiteral("Connect"), central);
    m_connect->setEnabled(false);
    m_cancel = new QPushButton(QStringLiteral("Cancel connection"), central);
    m_cancel->setEnabled(false);
    m_sftpButton = new QPushButton(QStringLiteral("Open SFTP browser"), central);
    m_sftpButton->setEnabled(false);
    m_sftpButton->hide();
    connectionRow->addWidget(m_connect);
    connectionRow->addWidget(m_cancel);
    connectionRow->addWidget(m_sftpButton);
    layout->addLayout(connectionRow);

    m_terminal = new TerminalWidget(central);
    layout->addWidget(m_terminal, 1);

    auto *viewRow = new QHBoxLayout;
    m_clear = new QPushButton(QStringLiteral("Clear screen"), central);
    m_autoScroll = new QCheckBox(QStringLiteral("Auto-scroll"), central);
    m_autoScroll->setChecked(true);
    viewRow->addWidget(m_clear);
    viewRow->addWidget(m_autoScroll);
    viewRow->addStretch(1);
    layout->addLayout(viewRow);

    m_payloadLog = new QCheckBox(QStringLiteral("Enable payload logging (off; TX means Qt-buffer accepted)"), central);
    m_payloadLog->setToolTip(QStringLiteral("TX records indicate bytes accepted into Qt's write buffer, not confirmed physical transmission."));
    layout->addWidget(m_payloadLog);
    m_counters = new QLabel(central);
    layout->addWidget(m_counters);
    setCentralWidget(central);

    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    connect(m_connect, &QPushButton::clicked, this, &MainWindow::connectOrDisconnect);
    connect(m_sftpButton, &QPushButton::clicked, this, &MainWindow::openSftpBrowser);
    connect(m_profiles, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &MainWindow::onProfileSelectionChanged);
    connect(m_saveProfile, &QPushButton::clicked, this, &MainWindow::saveSelectedProfile);
    connect(m_manageProfiles, &QPushButton::clicked, this, &MainWindow::openProfileManager);
    connect(m_host, &QLineEdit::textChanged, this, [this] { markProfileDirty(); });
    connect(m_tcpPort, qOverload<int>(&QSpinBox::valueChanged), this, [this] { markProfileDirty(); });
    connect(m_sshUsername, &QLineEdit::textChanged, this, [this] { markProfileDirty(); });
    connect(m_sshAuthMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
        const bool usePrivateKey = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey");
        m_sshKeyPath->setVisible(usePrivateKey);
        m_sshBrowseKey->setVisible(usePrivateKey);
        markProfileDirty();
    });
    connect(m_sshKeyPath, &QLineEdit::textChanged, this, [this] { markProfileDirty(); });
    connect(m_sshBrowseKey, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Choose SSH private key"),
            m_sshKeyPath->text(), QStringLiteral("All files (*)"));
        if (!path.isEmpty())
            m_sshKeyPath->setText(path);
    });
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        if (m_activeSession == &m_session)
            m_session.cancelOpen();
        else if (m_activeSession == &m_tcpSession)
            m_tcpSession.disconnectSession();
        else if (m_activeSession == &m_telnetSession)
            m_telnetSession.disconnectSession();
        else if (m_activeSession == &m_localShellSession)
            m_localShellSession.disconnectSession();
        else if (m_sshSession.isOpening()) {
            m_sshSession.cancelOpening();
            closeSshPrompt();
        } else {
            m_sshSession.disconnectSession();
        }
    });
    connect(m_clear, &QPushButton::clicked, m_terminal, &TerminalWidget::clearScreen);
    connect(m_autoScroll, &QCheckBox::toggled, m_terminal, &TerminalWidget::setAutoScrollEnabled);
    connect(m_terminal, &TerminalWidget::sendRequested, this, [this](const QByteArray &bytes) {
        if (!m_closeRequested && !m_closeShutdownStarted && m_activeSession)
            m_activeSession->sendBytes(bytes);
    });
    connect(m_terminal, &TerminalWidget::parserCountersChanged, this, &MainWindow::updateCounters);
    connect(m_terminal, &TerminalWidget::cellGeometryChanged, this,
            [this](int columns, int rows) {
        m_telnetSession.setWindowSize(columns, rows);
        m_sshSession.setWindowSize(columns, rows);
        m_localShellSession.resize(columns, rows);
    });
    connect(m_payloadLog, &QCheckBox::toggled, this, &MainWindow::togglePayloadLog);
    const auto updateSummary = [this] { markProfileDirty(); };
    for (QComboBox *box : {m_port, m_baud, m_dataBits, m_parity, m_stopBits, m_flowControl})
        connect(box, qOverload<int>(&QComboBox::currentIndexChanged), this, updateSummary);
    m_rxDrainTimer = new QTimer(this);
    m_rxDrainTimer->setInterval(16);
    connect(m_rxDrainTimer, &QTimer::timeout, this, &MainWindow::drainReceivedBytes);
    m_rxDrainTimer->start();
    auto *counterTimer = new QTimer(this);
    counterTimer->setInterval(250);
    connect(counterTimer, &QTimer::timeout, this, &MainWindow::updateCounters);
    counterTimer->start();
    connect(&m_session, &ByteSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_tcpSession, &ByteSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_telnetSession, &ByteSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_sshSession, &ByteSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_localShellSession, &ByteSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_session, &ByteSession::stateChanged, this, [this](const QString &state) {
        handleSessionState(&m_session, state);
    });
    connect(&m_tcpSession, &ByteSession::stateChanged, this, [this](const QString &state) {
        handleSessionState(&m_tcpSession, state);
    });
    connect(&m_telnetSession, &ByteSession::stateChanged, this, [this](const QString &state) {
        handleSessionState(&m_telnetSession, state);
    });
    connect(&m_sshSession, &ByteSession::stateChanged, this, [this](const QString &state) {
        handleSessionState(&m_sshSession, state);
        if (state != QStringLiteral("Opening") && state != QStringLiteral("Cancelling"))
            closeSshPrompt();
    });
    connect(&m_localShellSession, &ByteSession::stateChanged, this, [this](const QString &state) {
        handleSessionState(&m_localShellSession, state);
    });
    connect(&m_session, &ByteSession::errorOccurred, this, [this](const QString &message) {
        if (m_closeRequested)
            statusBar()->showMessage(QStringLiteral("Serial close: %1").arg(message), 15000);
        else
            QMessageBox::warning(this, QStringLiteral("Serial session"), message);
    });
    connect(&m_tcpSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        if (m_closeRequested)
            statusBar()->showMessage(QStringLiteral("TCP close: %1").arg(message), 15000);
        else
            QMessageBox::warning(this, QStringLiteral("Raw TCP session"), message);
    });
    connect(&m_telnetSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        if (m_closeRequested)
            statusBar()->showMessage(QStringLiteral("Telnet close: %1").arg(message), 15000);
        else
            QMessageBox::warning(this, QStringLiteral("Telnet session"), message);
    });
    connect(&m_sshSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        statusBar()->showMessage(QStringLiteral("SSH: %1").arg(message), 12000);
    });
    connect(&m_localShellSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        statusBar()->showMessage(QStringLiteral("Local Shell: %1").arg(message), 15000);
    });
    connect(&m_sshSession, &SshSession::progressChanged, this, [this](const QString &phase) {
        if (m_activeSession == &m_sshSession)
            statusBar()->showMessage(QStringLiteral("SSH: %1").arg(phase));
    });
    connect(&m_sshSession, &SshSession::hostKeyVerificationRequested,
            this, &MainWindow::showHostKeyPrompt);
    connect(&m_sshSession, &SshSession::credentialsRequested,
            this, &MainWindow::showCredentialsPrompt);
    connect(&m_sftpSession, &SftpSession::hostKeyVerificationRequested,
            this, &MainWindow::showSftpHostKeyPrompt);
    connect(&m_sftpSession, &SftpSession::credentialsRequested,
            this, &MainWindow::showSftpCredentialsPrompt);
    connect(&m_sftpSession, &SftpSession::progressChanged, this,
            [this](quint64, const QString &phase) {
        statusBar()->showMessage(QStringLiteral("SFTP: %1").arg(phase));
    });
    connect(&m_sftpSession, &SftpSession::errorOccurred, this,
            [this](quint64, const QString &message) {
        statusBar()->showMessage(QStringLiteral("SFTP: %1").arg(message), 15000);
    });
    connect(&m_sftpSession, &SftpSession::stateChanged, this,
            [this](quint64 id, const QString &state) {
        if (id == m_sftpSession.requestId() && state != QStringLiteral("Opening")
            && state != QStringLiteral("Cancelling"))
            closeSftpPrompt();
        if (m_sftpButton)
            m_sftpButton->setEnabled(m_sshSession.isConnected()
                                     && (state == QStringLiteral("Disconnected")
                                         || state == QStringLiteral("Error")
                                         || state == QStringLiteral("Cancelled")
                                         || state == QStringLiteral("Connected")));
    });
    connect(&m_session, &ByteSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_session); });
    connect(&m_tcpSession, &ByteSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_tcpSession); });
    connect(&m_telnetSession, &ByteSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_telnetSession); });
    connect(&m_sshSession, &ByteSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_sshSession); });
    connect(&m_localShellSession, &ByteSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_localShellSession); });
    connect(&m_sftpSession, &SftpSession::shutdownFinished, this,
            [this] { handleAsyncShutdownFinished(&m_sftpSession); });
    connect(&m_session, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) { noteRxSealed(&m_session, incomplete); });
    connect(&m_tcpSession, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) { noteRxSealed(&m_tcpSession, incomplete); });
    connect(&m_telnetSession, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) { noteRxSealed(&m_telnetSession, incomplete); });
    connect(&m_sshSession, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) { noteRxSealed(&m_sshSession, incomplete); });
    connect(&m_localShellSession, &ByteSession::rxSealedChanged, this,
            [this](bool incomplete) { noteRxSealed(&m_localShellSession, incomplete); });

    initializeCatalog();
    refreshPorts();
    m_portPollTimer = new QTimer(this);
    m_portPollTimer->setInterval(1000);
    connect(m_portPollTimer, &QTimer::timeout, this, &MainWindow::refreshPorts);
    m_portPollTimer->start();
    updateConnectionSummary();
    updateCounters();
}

MainWindow::~MainWindow()
{
    closeSftpPrompt();
    if (m_sftpDialog)
        m_sftpDialog->close();
    // closeEvent coordinates all worker shutdown asynchronously before the
    // window can be destroyed. These are only safe for an already stopped or
    // idle fallback path; never initiate blocking queued shutdown from UI close.
    closeSshPrompt();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_closeCommitted) {
        event->accept();
        return;
    }
    event->ignore();
    if (!m_closeRequested)
        beginAsyncClose();
}

void MainWindow::beginAsyncClose()
{
    m_closeRequested = true;
    if (!m_closeProgress) {
        auto *dialog = new QDialog(this);
        dialog->setWindowTitle(QStringLiteral("Closing sessions"));
        dialog->setModal(false);
        dialog->setAttribute(Qt::WA_DeleteOnClose, false);
        dialog->setWindowFlag(Qt::WindowCloseButtonHint, false);
        auto *layout = new QVBoxLayout(dialog);
        m_closeProgressText = new QLabel(dialog);
        m_closeProgressText->setWordWrap(true);
        m_closeProgressText->setText(QStringLiteral("Stopping the active session and draining received output…"));
        layout->addWidget(m_closeProgressText);
        auto *stay = new QPushButton(QStringLiteral("Stay in app"), dialog);
        layout->addWidget(stay, 0, Qt::AlignRight);
        connect(stay, &QPushButton::clicked, this, [this] {
            m_closeRequested = false;
            if (m_closeProgressText)
                m_closeProgressText->setText(QStringLiteral("The application will stay open after current session shutdown finishes."));
        });
        m_closeProgress = dialog;
    }
    if (m_closeProgressText)
        m_closeProgressText->setText(QStringLiteral("Stopping the active session and draining received output…"));
    m_closeProgress->show();
    m_closeProgress->raise();
    m_closeProgress->activateWindow();
    m_connect->setEnabled(false);
    m_cancel->setEnabled(false);
    m_transport->setEnabled(false);
    m_profiles->setEnabled(false);
    m_manageProfiles->setEnabled(false);
    m_saveProfile->setEnabled(false);
    m_terminal->setEnabled(false);
    closeSshPrompt();
    closeSftpPrompt();
    if (m_sftpDialog)
        m_sftpDialog->close();
    if (m_activeSession) {
        m_finishTerminalInputPending = m_activeProfileSnapshot.has_value();
        if (!m_activeSession->rxSealed()
            || m_activeSession->sessionState() == QStringLiteral("Connected")
            || m_activeSession->isOpening()
            || m_activeSession->sessionState() == QStringLiteral("Closing"))
            m_activeSession->disconnectSession();
    } else {
        m_closePrimarySealed = true;
    }
    if (m_sftpSession.sessionState() != QStringLiteral("Disconnected")
        && m_sftpSession.sessionState() != QStringLiteral("Error")
        && m_sftpSession.sessionState() != QStringLiteral("Cancelled"))
        m_sftpSession.disconnectSession();
    drainReceivedBytes();
    maybeAdvanceAsyncClose();
}

void MainWindow::maybeAdvanceAsyncClose()
{
    if (!m_closeProgress)
        return;
    if (!m_closePrimarySealed) {
        if (!m_activeSession || (m_activeSession->rxSealed()
            && m_activeSession->bufferedReceiveBytes() == 0)) {
            if (m_finishTerminalInputPending && m_activeSession) {
                if (!m_receiveDrainGate.finish(m_terminalGeneration,
                                               m_activeSession->bufferedReceiveBytes()))
                    return;
                m_terminal->finishInput();
                m_finishTerminalInputPending = false;
            }
            m_closePrimarySealed = true;
        }
    }
    if (!m_closePrimarySealed)
        return;
    if (!m_closeShutdownStarted) {
        m_closeShutdownStarted = true;
        if (m_closeProgressText) {
            const QString tailNote = m_closeRxIncomplete
                ? QStringLiteral(" RX ended incomplete; retained output was drained and known losses are counted.")
                : QString();
            m_closeProgressText->setText(QStringLiteral("Receive queues are sealed and drained. Waiting for transport and file workers to stop safely.%1 DNS lookup, serial drivers, SFTP I/O, or older Windows ConPTY close may take an unknown time; threads will not be force-killed.").arg(tailNote));
        }
        m_pendingShutdowns = {&m_session, &m_tcpSession, &m_telnetSession,
                              &m_sshSession, &m_localShellSession, &m_sftpSession};
        m_session.shutdownAsync();
        m_tcpSession.shutdownAsync();
        m_telnetSession.shutdownAsync();
        m_sshSession.shutdownAsync();
        m_localShellSession.shutdownAsync();
        m_sftpSession.shutdownAsync();
    }
    if (m_pendingShutdowns.isEmpty()) {
        if (m_closeProgress)
            m_closeProgress->hide();
        if (m_closeRequested) {
            m_closeCommitted = true;
            QTimer::singleShot(0, this, &QWidget::close);
        } else {
            statusBar()->showMessage(QStringLiteral("Sessions have closed safely. The application stayed open; start a new connection when ready."), 15000);
            m_profiles->setEnabled(true);
            m_manageProfiles->setEnabled(m_catalogReady);
            m_saveProfile->setEnabled(m_catalogReady);
            m_transport->setEnabled(!hasBusySession());
            m_connect->setEnabled(m_activeSession && !m_activeSession->isOpening());
            m_cancel->setEnabled(false);
            m_terminal->setEnabled(true);
            m_closeShutdownStarted = false;
            m_pendingShutdowns.clear();
        }
    }
}

void MainWindow::handleAsyncShutdownFinished(QObject *owner)
{
    if (!m_closeShutdownStarted)
        return;
    m_pendingShutdowns.remove(owner);
    maybeAdvanceAsyncClose();
}

void MainWindow::noteRxSealed(ByteSession *session, bool incomplete)
{
    if (session == m_activeSession && m_terminalGeneration != 0) {
        m_receiveDrainGate.seal(m_terminalGeneration, incomplete);
        m_closeRxIncomplete = m_closeRxIncomplete || incomplete;
        if (incomplete && m_closeProgressText)
            m_closeProgressText->setText(QStringLiteral("Receive was sealed with known loss or an unmeasurable tail. The final screen will show retained bytes before input finalization; known dropped bytes: %1.")
                .arg(session->receivedBytesDropped()));
    }
    drainReceivedBytes();
}

void MainWindow::refreshPorts()
{
    QMap<QString, QString> available;
    for (const QSerialPortInfo &info : QSerialPortInfo::availablePorts()) {
        const QString label = info.description().isEmpty()
            ? info.portName() : QStringLiteral("%1 — %2").arg(info.portName(), info.description());
        available.insert(info.portName(), label);
    }
    if (m_portCatalogInitialized && available == m_knownPorts)
        return;

    QString previous = m_port->currentData().toString();
    if (previous.isEmpty())
        previous = m_port->property("lastPort").toString();
    m_knownPorts = available;
    m_portCatalogInitialized = true;
    {
        const QSignalBlocker blockPortSignals(m_port);
        m_port->clear();
        for (auto it = available.cbegin(); it != available.cend(); ++it)
            m_port->addItem(it.value(), it.key());

        if (!previous.isEmpty() && !available.contains(previous))
            m_port->addItem(QStringLiteral("%1 (unavailable)").arg(previous), previous);

        const int found = previous.isEmpty() ? -1 : m_port->findData(previous);
        m_port->setCurrentIndex(found);
    }
    m_port->setProperty("lastPort", previous);
    rebuildProfileList(m_selectedProfileId);
    updateConnectionSummary();
}

void MainWindow::initializeCatalog()
{
    const QString appConfig = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (appConfig.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Profile catalog unavailable: application config directory is missing."));
        return;
    }
    QString error;
    const QString directory = QDir(appConfig).filePath(QStringLiteral("session-catalog"));
    if (!m_catalog.open(directory, &error)) {
        statusBar()->showMessage(QStringLiteral("Profile catalog is unavailable; connecting is disabled. %1").arg(error));
        return;
    }

    QSettings legacy;
    m_legacyNetworkAvailable = legacy.contains(QStringLiteral("tcp/host"))
        || legacy.contains(QStringLiteral("tcp/port"))
        || legacy.contains(QStringLiteral("ssh/username"))
        || legacy.contains(QStringLiteral("ssh/authMode"))
        || legacy.contains(QStringLiteral("ssh/privateKeyPath"));

    if (!m_catalog.hasCatalogFile()) {
        if (!m_catalog.isWritable()) {
            statusBar()->showMessage(QStringLiteral("Profile catalog is missing and another instance holds the write lock."));
            return;
        }
        QVariantMap legacySerial;
        for (const QString &key : {QStringLiteral("serial/port"), QStringLiteral("serial/baud"),
                                   QStringLiteral("serial/dataBits"), QStringLiteral("serial/parity"),
                                   QStringLiteral("serial/stopBits"), QStringLiteral("serial/flowControl")}) {
            if (legacy.contains(key))
                legacySerial.insert(key, legacy.value(key));
        }
        LegacySerialProfileMigration migration = migrateLegacySerialProfile(legacySerial);
        SessionProfile serial = migration.profile;
        if (!migration.defaultedFields.isEmpty()) {
            m_legacySerialFallbackNotice = QStringLiteral(
                "Unsupported legacy serial values were not imported: %1. Defaults were used; edit this profile to set the intended values. Original QSettings were kept.")
                .arg(migration.defaultedFields.join(QStringLiteral(", ")));
        }
        SessionCatalogData initial;
        initial.profiles.append(serial);
        initial.selectedProfileId = serial.id;
        initial.legacyNetworkImportPending = m_legacyNetworkAvailable;
        if (!m_catalog.commit(initial, &error)) {
            statusBar()->showMessage(QStringLiteral("Could not create profile catalog; legacy preferences are unchanged. %1").arg(error));
            return;
        }
    }

    m_catalogReady = true;
    m_selectedProfileId = m_catalog.data().selectedProfileId;
    rebuildProfileList(m_selectedProfileId);
    if (const SessionProfile *profile = profileById(m_selectedProfileId)) {
        applyProfileToForm(*profile);
        applySelectedProfile();
    } else {
        m_profiles->setCurrentIndex(0);
        m_saveProfile->setEnabled(false);
        applySelectedProfile();
    }
    m_manageProfiles->setEnabled(true);
    const QString lockNote = m_catalog.isWritable() ? QString() : QStringLiteral(" Catalog is read-only because another instance owns its write lock.");
    statusBar()->showMessage(QStringLiteral("Profile catalog ready.%1%2")
        .arg(lockNote, m_legacySerialFallbackNotice.isEmpty()
            ? QString() : QStringLiteral(" %1").arg(m_legacySerialFallbackNotice)));
    updateConnectionSummary();
}

void MainWindow::rebuildProfileList(const QString &selectId)
{
    const QSignalBlocker blocker(m_profiles);
    m_profiles->clear();
    m_profiles->addItem(QStringLiteral("(No profile selected)"), QString());
    for (const SessionProfile &profile : m_catalog.data().profiles) {
        QString label = QStringLiteral("%1 — %2").arg(profile.name, sessionTransportLabel(profile.transport));
        if (profile.transport == SessionTransport::Serial && !profile.portName.isEmpty()
            && !m_knownPorts.contains(profile.portName))
            label += QStringLiteral(" — unavailable");
        m_profiles->addItem(label, profile.id);
    }
    const int index = selectId.isEmpty() ? 0 : qMax(0, m_profiles->findData(selectId));
    m_profiles->setCurrentIndex(index);
    const bool selected = index > 0 && m_profiles->itemData(index).toString() == selectId;
    const bool writable = m_catalogReady && m_catalog.isWritable();
    m_profiles->setEnabled(m_catalogReady);
    m_saveProfile->setEnabled(writable && selected && m_profileDirty);
    m_manageProfiles->setEnabled(m_catalogReady);
    if (m_connect) {
        const QString state = m_activeSession ? m_activeSession->sessionState() : QStringLiteral("Disconnected");
        const bool connected = state == QStringLiteral("Connected");
        const bool transitional = state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling")
            || state == QStringLiteral("Closing") || m_finishTerminalInputPending;
        m_connect->setEnabled(connected || (!transitional && m_catalogReady && selectedProfile() != nullptr));
    }
}

const SessionProfile *MainWindow::profileById(const QString &id) const
{
    for (const SessionProfile &profile : m_catalog.data().profiles) {
        if (profile.id == id)
            return &profile;
    }
    return nullptr;
}

const SessionProfile *MainWindow::selectedProfile() const
{
    return profileById(m_selectedProfileId);
}

ByteSession *MainWindow::sessionForTransport(SessionTransport transport)
{
    switch (transport) {
    case SessionTransport::Serial: return &m_session;
    case SessionTransport::RawTcp: return &m_tcpSession;
    case SessionTransport::Telnet: return &m_telnetSession;
    case SessionTransport::Ssh: return &m_sshSession;
    case SessionTransport::LocalShell: return &m_localShellSession;
    }
    return nullptr;
}

bool MainWindow::hasBusySession() const
{
    if (!m_activeSession)
        return false;
    const QString state = m_activeSession->sessionState();
    return state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling")
        || state == QStringLiteral("Connected") || state == QStringLiteral("Closing")
        || m_finishTerminalInputPending;
}

void MainWindow::onProfileSelectionChanged(int index)
{
    if (!m_catalogReady || m_loadingProfile)
        return;
    const QString id = m_profiles->itemData(index).toString();
    if (id == m_selectedProfileId)
        return;
    if (!finishDirtySelectionChange()) {
        const QSignalBlocker blocker(m_profiles);
        m_profiles->setCurrentIndex(m_selectedProfileId.isEmpty() ? 0 : m_profiles->findData(m_selectedProfileId));
        return;
    }
    if (!id.isEmpty() && !profileById(id)) {
        statusBar()->showMessage(QStringLiteral("Selected profile no longer exists."));
        rebuildProfileList(m_selectedProfileId);
        return;
    }
    m_selectedProfileId = id;
    m_profileDirty = false;
    if (m_catalog.isWritable()) {
        SessionCatalogData candidate = m_catalog.data();
        candidate.selectedProfileId = id;
        QString error;
        if (!m_catalog.commit(candidate, &error))
            statusBar()->showMessage(QStringLiteral("Selection is active for this run but was not saved: %1").arg(error));
    }
    if (const SessionProfile *profile = selectedProfile())
        applyProfileToForm(*profile);
    applySelectedProfile();
    rebuildProfileList(id);
    updateConnectionSummary();
}

void MainWindow::applyProfileToForm(const SessionProfile &profile)
{
    m_loadingProfile = true;
    const QString transportKey = profile.transport == SessionTransport::Serial ? QStringLiteral("Serial")
        : profile.transport == SessionTransport::RawTcp ? QStringLiteral("TCP")
        : profile.transport == SessionTransport::Telnet ? QStringLiteral("Telnet")
        : profile.transport == SessionTransport::Ssh ? QStringLiteral("SSH") : QStringLiteral("Local Shell");
    setComboData(m_transport, transportKey);
    if (profile.transport == SessionTransport::Serial) {
        if (!profile.portName.isEmpty() && m_port->findData(profile.portName) < 0)
            m_port->addItem(QStringLiteral("%1 (unavailable)").arg(profile.portName), profile.portName);
        setComboData(m_port, profile.portName);
        setComboData(m_baud, profile.baudRate);
        setComboData(m_dataBits, profile.dataBits);
        setComboData(m_parity, parityValue(profile.parity));
        setComboData(m_stopBits, stopBitsValue(profile.stopBits));
        setComboData(m_flowControl, flowControlValue(profile.flowControl));
    } else if (profile.transport == SessionTransport::LocalShell) {
        setComboData(m_localShell, profile.localShell);
        m_localWorkingDirectory->setText(profile.workingDirectory);
    } else {
        m_host->setText(profile.host);
        m_tcpPort->setValue(profile.port);
        if (profile.transport == SessionTransport::Ssh) {
            m_sshUsername->setText(profile.username);
            setComboData(m_sshAuthMode, profile.authMode);
            m_sshKeyPath->setText(profile.privateKeyPath);
            const bool usePrivateKey = profile.authMode == QStringLiteral("privateKey");
            m_sshKeyPath->setVisible(usePrivateKey);
            m_sshBrowseKey->setVisible(usePrivateKey);
        }
    }
    m_serialConfig->setVisible(profile.transport == SessionTransport::Serial);
    m_sshConfig->setVisible(profile.transport == SessionTransport::Ssh);
    m_tcpConfig->setVisible(profile.transport == SessionTransport::RawTcp
                             || profile.transport == SessionTransport::Telnet
                             || profile.transport == SessionTransport::Ssh);
    m_localShellConfig->setVisible(profile.transport == SessionTransport::LocalShell);
    const bool activeSsh = hasBusySession() && m_activeProfileSnapshot
        && m_activeProfileSnapshot->transport == SessionTransport::Ssh;
    m_sftpButton->setVisible(profile.transport == SessionTransport::Ssh || activeSsh);
    m_sftpButton->setEnabled(activeSsh && m_sshSession.isConnected());
    m_profileDirty = false;
    m_loadingProfile = false;
    updateConnectionSummary();
}

void MainWindow::applySelectedProfile()
{
    if (hasBusySession() || (m_activeSession && m_activeSession->bufferedReceiveBytes() > 0))
        return;
    const SessionProfile *profile = selectedProfile();
    if (!profile) {
        m_activeSession = nullptr;
        m_sessionState = QStringLiteral("Disconnected");
        m_sftpButton->setEnabled(false);
        updateCounters();
        updateConnectionSummary();
        return;
    }
    m_activeSession = sessionForTransport(profile->transport);
    m_sessionState = m_activeSession ? m_activeSession->sessionState() : QStringLiteral("Disconnected");
    m_sftpButton->setEnabled(profile->transport == SessionTransport::Ssh && m_sshSession.isConnected());
    updateCounters();
    updateConnectionSummary();
}

SessionProfile MainWindow::profileFromForm() const
{
    SessionProfile profile;
    if (const SessionProfile *selected = selectedProfile())
        profile = *selected;
    if (profile.transport == SessionTransport::Serial) {
        profile.portName = m_port->currentData().toString();
        profile.baudRate = m_baud->currentData().toInt();
        profile.dataBits = m_dataBits->currentData().toInt();
        profile.parity = parityName(m_parity->currentData().toInt());
        profile.stopBits = stopBitsName(m_stopBits->currentData().toInt());
        profile.flowControl = flowControlName(m_flowControl->currentData().toInt());
    } else if (profile.transport == SessionTransport::LocalShell) {
        profile.localShell = m_localShell->currentData().toString();
        profile.workingDirectory = m_localWorkingDirectory->text().trimmed();
    } else {
        profile.host = m_host->text();
        profile.port = m_tcpPort->value();
        if (profile.transport == SessionTransport::Ssh) {
            profile.username = m_sshUsername->text();
            profile.authMode = m_sshAuthMode->currentData().toString();
            profile.privateKeyPath = m_sshKeyPath->text();
        }
    }
    return profile;
}

void MainWindow::markProfileDirty()
{
    updateConnectionSummary();
    if (m_loadingProfile || !m_catalogReady || m_selectedProfileId.isEmpty())
        return;
    m_profileDirty = true;
    m_saveProfile->setEnabled(m_catalog.isWritable());
}

bool MainWindow::saveSelectedProfile()
{
    if (!m_catalogReady || !m_catalog.isWritable() || !selectedProfile())
        return false;
    SessionProfile edited = profileFromForm();
    QString error;
    if (!validateSessionProfile(edited, &error)) {
        QMessageBox::warning(this, QStringLiteral("Profile not saved"), error);
        return false;
    }
    SessionCatalogData candidate = m_catalog.data();
    for (SessionProfile &profile : candidate.profiles) {
        if (profile.id == edited.id) {
            profile = edited;
            break;
        }
    }
    if (!m_catalog.commit(candidate, &error)) {
        QMessageBox::warning(this, QStringLiteral("Profile not saved"), error);
        return false;
    }
    m_profileDirty = false;
    rebuildProfileList(m_selectedProfileId);
    updateConnectionSummary();
    statusBar()->showMessage(QStringLiteral("Profile saved."), 4000);
    return true;
}

bool MainWindow::finishDirtySelectionChange()
{
    if (!m_profileDirty)
        return true;
    const auto answer = QMessageBox::question(this, QStringLiteral("Unsaved profile changes"),
        QStringLiteral("Save changes to the selected profile before switching?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save)
        return saveSelectedProfile();
    m_profileDirty = false;
    return true;
}

QString MainWindow::describeProfile(const SessionProfile &profile) const
{
    if (profile.transport == SessionTransport::Serial)
        return QStringLiteral("Serial %1 · %2 baud · %3 data bits · %4 parity · %5 stop · %6 flow")
            .arg(profile.portName.isEmpty() ? QStringLiteral("(no port)") : profile.portName)
            .arg(profile.baudRate).arg(profile.dataBits).arg(profile.parity, profile.stopBits, profile.flowControl);
    if (profile.transport == SessionTransport::Ssh)
        return QStringLiteral("SSH %1:%2 · %3 · user %4 · TERM=dumb")
            .arg(profile.host).arg(profile.port).arg(profile.authMode, profile.username);
    if (profile.transport == SessionTransport::LocalShell)
        return QStringLiteral("Local Shell · %1 · %2 · TERM=dumb · current user")
            .arg(profile.localShell, profile.workingDirectory.isEmpty()
                 ? QDir::homePath() : profile.workingDirectory);
    return QStringLiteral("%1 %2:%3 · %4")
        .arg(sessionTransportLabel(profile.transport), profile.host).arg(profile.port)
        .arg(profile.transport == SessionTransport::Telnet ? QStringLiteral("unencrypted") : QStringLiteral("unencrypted byte stream"));
}

void MainWindow::openProfileManager()
{
    if (!m_catalogReady || !finishDirtySelectionChange())
        return;
    if (m_catalogDialog) {
        m_catalogDialog->raise();
        m_catalogDialog->activateWindow();
        return;
    }
    auto *dialog = new SessionCatalogDialog(&m_catalog, m_legacyNetworkAvailable,
                                             hasBusySession() ? m_activeProfileId : QString(), this);
    m_catalogDialog = dialog;
    connect(dialog, &SessionCatalogDialog::catalogChanged,
            this, &MainWindow::handleCatalogChanged);
    connect(dialog, &QObject::destroyed, this, [this, dialog] {
        if (m_catalogDialog == dialog)
            m_catalogDialog.clear();
    });
    dialog->open();
}

void MainWindow::handleCatalogChanged(const QString &selectedProfileId)
{
    if (!selectedProfileId.isEmpty() && profileById(selectedProfileId)) {
        m_selectedProfileId = selectedProfileId;
        m_profileDirty = false;
    } else if (!profileById(m_selectedProfileId)) {
        m_selectedProfileId.clear();
        m_profileDirty = false;
    }
    rebuildProfileList(m_selectedProfileId);
    if (const SessionProfile *profile = selectedProfile())
        applyProfileToForm(*profile);
    applySelectedProfile();
    updateConnectionSummary();
}

void MainWindow::handleSessionState(ByteSession *session, const QString &state)
{
    if (session == &m_sshSession) {
        const bool ended = state == QStringLiteral("Disconnected") || state == QStringLiteral("Error")
            || state == QStringLiteral("Cancelled");
        if (ended) {
            closeSftpPrompt();
            if (m_sftpDialog)
                m_sftpDialog->close();
            m_sftpSession.disconnectSession();
        }
        if (m_sftpButton)
            m_sftpButton->setEnabled(m_activeSession == &m_sshSession && state == QStringLiteral("Connected"));
    }
    if (session != m_activeSession)
        return;
    m_sessionState = state;
    if (state == QStringLiteral("Disconnected") || state == QStringLiteral("Error")
        || state == QStringLiteral("Cancelled"))
        m_finishTerminalInputPending = true;
    if (state == QStringLiteral("Connected"))
        m_connect->setText(QStringLiteral("Disconnect"));
    else if (state == QStringLiteral("Opening"))
        m_connect->setText(QStringLiteral("Connecting…"));
    else if (state == QStringLiteral("Cancelling"))
        m_connect->setText(QStringLiteral("Cancelling…"));
    else if (state == QStringLiteral("Closing"))
        m_connect->setText(QStringLiteral("Disconnecting…"));
    else
        m_connect->setText(QStringLiteral("Connect"));
    const bool opening = state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling");
    const bool transitioning = opening || state == QStringLiteral("Closing");
    m_connect->setEnabled(!transitioning && (state == QStringLiteral("Connected")
        || (m_catalogReady && selectedProfile() != nullptr)));
    const bool sshClosing = session == &m_sshSession && state == QStringLiteral("Closing");
    m_cancel->setEnabled((opening && state != QStringLiteral("Cancelling")) || sshClosing);
    m_cancel->setText(state == QStringLiteral("Cancelling")
        ? QStringLiteral("Cancelling…")
        : sshClosing ? QStringLiteral("Close SSH session") : QStringLiteral("Cancel connection"));
    m_transport->setEnabled(false);
    statusBar()->showMessage(state);
    if (state == QStringLiteral("Connected"))
        m_terminal->setFocus(Qt::OtherFocusReason);
    updateCounters();
}

void MainWindow::openSftpBrowser()
{
    if (!m_sshSession.isConnected() || m_activeSession != &m_sshSession
        || !m_activeProfileSnapshot || m_activeProfileSnapshot->transport != SessionTransport::Ssh) {
        statusBar()->showMessage(QStringLiteral("Connect the SSH shell before opening its SFTP browser."));
        return;
    }
    if (m_sftpDialog) {
        m_sftpDialog->show();
        m_sftpDialog->raise();
        m_sftpDialog->activateWindow();
        if (m_sftpSession.sessionState() == QStringLiteral("Disconnected")
            || m_sftpSession.sessionState() == QStringLiteral("Error")
            || m_sftpSession.sessionState() == QStringLiteral("Cancelled")) {
            const QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
            const QString knownHosts = configDirectory.isEmpty()
                ? QString() : QDir(configDirectory).filePath(QStringLiteral("ssh/known_hosts"));
            const SessionProfile &active = *m_activeProfileSnapshot;
            const bool privateKey = active.authMode == QStringLiteral("privateKey");
            m_sftpSession.connectToHost(active.host, static_cast<quint16>(active.port),
                active.username, privateKey, active.privateKeyPath, knownHosts);
        }
        return;
    }
    auto *dialog = new SftpBrowserDialog(&m_sftpSession, this);
    m_sftpDialog = dialog;
    connect(dialog, &QObject::destroyed, this, [this, dialog] {
        if (m_sftpDialog == dialog)
            m_sftpDialog.clear();
    });
    dialog->show();
    if (m_sftpSession.isConnected()) {
        dialog->onSftpConnected();
        return;
    }
    const QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const QString knownHosts = configDirectory.isEmpty()
        ? QString() : QDir(configDirectory).filePath(QStringLiteral("ssh/known_hosts"));
    const SessionProfile &active = *m_activeProfileSnapshot;
    const bool privateKey = active.authMode == QStringLiteral("privateKey");
    if (!m_sftpSession.connectToHost(active.host, static_cast<quint16>(active.port),
                                     active.username, privateKey,
                                     active.privateKeyPath, knownHosts)) {
        statusBar()->showMessage(QStringLiteral("Could not start the independent SFTP connection."), 10000);
    }
}

void MainWindow::connectOrDisconnect()
{
    if (m_finishTerminalInputPending) {
        statusBar()->showMessage(QStringLiteral("Finishing received terminal bytes before reconnecting…"));
        return;
    }
    if (m_activeSession->isConnected()) {
        m_activeSession->disconnectSession();
        return;
    }
    if (!m_catalogReady || !selectedProfile()) {
        statusBar()->showMessage(QStringLiteral("Select a saved profile before connecting."));
        return;
    }
    if (m_profileDirty && !saveSelectedProfile())
        return;
    const SessionProfile *stored = selectedProfile();
    if (!stored)
        return;
    SessionProfile snapshot = *stored;
    QString validationError;
    if (!validateSessionProfile(snapshot, &validationError, true)) {
        QMessageBox::information(this, QStringLiteral("Profile needs attention"), validationError);
        return;
    }
#ifdef Q_OS_WIN
    if (snapshot.transport == SessionTransport::LocalShell) {
        bool elevationKnown = false;
        const bool elevated = processIsElevated(&elevationKnown);
        if (!elevationKnown) {
            QMessageBox::critical(this, QStringLiteral("Could not verify application identity"),
                QStringLiteral("Windows could not confirm whether this application is elevated. Local Shell was not started."));
            return;
        }
        if (elevated) {
            const auto choice = QMessageBox::warning(this, QStringLiteral("Elevated Local Shell"),
                QStringLiteral("This application is running elevated. The Local Shell will inherit that elevated identity. Continue?"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (choice != QMessageBox::Yes)
                return;
        }
    }
#endif
    m_activeProfileSnapshot = snapshot;
    m_activeProfileId = snapshot.id;
    m_activeSession = sessionForTransport(snapshot.transport);
    if (!m_activeSession) {
        m_activeProfileSnapshot.reset();
        m_activeProfileId.clear();
        return;
    }
    m_sessionState = m_activeSession->sessionState();
    m_closePrimarySealed = false;
    m_closeShutdownStarted = false;
    m_closeRxIncomplete = false;
    m_receiveDrainGate.begin(++m_terminalGeneration);
    m_terminal->resetSession();
    bool started = false;
    if (snapshot.transport == SessionTransport::RawTcp) {
        started = m_tcpSession.connectToHost(snapshot.host, static_cast<quint16>(snapshot.port));
    } else if (snapshot.transport == SessionTransport::Telnet) {
        m_telnetSession.setWindowSize(m_terminal->cellColumns(), m_terminal->cellRows());
        started = m_telnetSession.connectToHost(snapshot.host, static_cast<quint16>(snapshot.port));
    } else if (snapshot.transport == SessionTransport::Ssh) {
        const bool usePrivateKey = snapshot.authMode == QStringLiteral("privateKey");
        m_sshSession.setWindowSize(m_terminal->cellColumns(), m_terminal->cellRows());
        started = m_sshSession.connectToHost(snapshot.host, static_cast<quint16>(snapshot.port),
            snapshot.username, usePrivateKey, snapshot.privateKeyPath,
            m_terminal->cellColumns(), m_terminal->cellRows());
    } else if (snapshot.transport == SessionTransport::LocalShell) {
        started = m_localShellSession.start(snapshot.localShell, snapshot.workingDirectory,
            m_terminal->cellColumns(), m_terminal->cellRows());
    } else if (snapshot.transport == SessionTransport::Serial) {
        started = m_session.connectPort(snapshot.portName, snapshot.baudRate,
            static_cast<QSerialPort::DataBits>(snapshot.dataBits),
            static_cast<QSerialPort::Parity>(parityValue(snapshot.parity)),
            static_cast<QSerialPort::StopBits>(stopBitsValue(snapshot.stopBits)),
            static_cast<QSerialPort::FlowControl>(flowControlValue(snapshot.flowControl)));
    } else {
        statusBar()->showMessage(QStringLiteral("Unsupported profile transport; no connection was started."));
    }
    if (!started) {
        m_activeProfileSnapshot.reset();
        m_activeProfileId.clear();
    }
    updateConnectionSummary();
}

void MainWindow::togglePayloadLog(bool enabled)
{
    if (m_activeSession != &m_session) {
        const QSignalBlocker blocker(m_payloadLog);
        m_payloadLog->setChecked(false);
        return;
    }
    if (!enabled) {
        m_session.stopPayloadLog();
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Choose payload log"),
                                                       QString(), QStringLiteral("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty() || !m_session.startPayloadLog(path)) {
        m_payloadLog->setChecked(false);
        return;
    }
    QMessageBox::information(this, QStringLiteral("Payload logging"),
                             QStringLiteral("Payload bytes will be recorded in hexadecimal with TX/RX direction. TX means Qt accepted bytes into its write buffer; it is not hardware confirmation."));
}

void MainWindow::drainReceivedBytes()
{
    if (!m_activeSession)
        return;
    const QByteArray bytes = m_activeSession->takeReceivedBytes(64 * 1024);
    if (!bytes.isEmpty())
        m_terminal->feedBytes(bytes);
    if (m_finishTerminalInputPending && m_activeSession->rxSealed()
        && m_receiveDrainGate.finish(m_terminalGeneration,
                                     m_activeSession->bufferedReceiveBytes())) {
        m_terminal->finishInput();
        m_finishTerminalInputPending = false;
        m_activeProfileSnapshot.reset();
        m_activeProfileId.clear();
        if (!m_closeRequested)
            applySelectedProfile();
    }
    maybeAdvanceAsyncClose();
}

void MainWindow::updateCounters()
{
    if (!m_activeSession) {
        m_counters->setText(QStringLiteral("No active profile · RX/TX counters unavailable"));
        m_payloadLog->setVisible(false);
        return;
    }
    const TerminalParser::Counters &parser = m_terminal->parserCounters();
    QString transportCounters;
    if (m_activeSession == &m_telnetSession) {
        const TelnetCodec::Counters &telnet = m_telnetSession.telnetCounters();
        transportCounters = QStringLiteral(" · Telnet incomplete frames/subnegotiations: %1/%2 · oversized subnegotiations: %3 · malformed SB/CR: %4/%5 · non-NVT high bytes: %6 · refused options: %7")
            .arg(telnet.incompleteFrames).arg(telnet.incompleteSubnegotiations)
            .arg(telnet.overlongSubnegotiations).arg(telnet.malformedSubnegotiations)
            .arg(telnet.malformedCr).arg(telnet.nonNvtOctets).arg(telnet.refusedNegotiations);
    }
    m_counters->setText(QStringLiteral("%1%2 · RX: %3 / 1048576 B · RX dropped newest: %4 B · TX abandoned/unconfirmed: %5 B · log dropped: %6 B · TX outstanding: %7 / 1048576 B · invalid UTF-8: %8 · ignored controls: %9 · parser aborts: %10 · overlong CSI/params/ESC/strings: %11/%12/%13/%14 · combining marks dropped: %15")
        .arg(m_activeSession->incompleteRx() ? QStringLiteral("RX incomplete · ") : QString())
        .arg(m_sessionState)
        .arg(m_activeSession->bufferedReceiveBytes())
        .arg(m_activeSession->receivedBytesDropped())
        .arg(m_activeSession->txBytesDiscarded())
        .arg(m_activeSession->logBytesDropped())
        .arg(m_activeSession->pendingWriteBytes())
        .arg(parser.invalidUtf8)
        .arg(parser.ignoredControl)
        .arg(parser.parserAbort)
        .arg(parser.overlongCsi)
        .arg(parser.overlongCsiParameters)
        .arg(parser.overlongEscape)
        .arg(parser.overlongString)
        .arg(m_terminal->discardedCombiningMarks()) + transportCounters);
    m_payloadLog->setVisible(m_activeSession == &m_session);
    if (m_session.isLogging() && !m_payloadLog->isChecked()) {
        m_payloadLog->setEnabled(false);
        m_payloadLog->setText(QStringLiteral("Closing payload log…"));
    } else {
        m_payloadLog->setEnabled(true);
        m_payloadLog->setText(QStringLiteral("Enable payload logging (off; TX means Qt-buffer accepted)"));
    }
    if (m_payloadLog->isChecked() && !m_session.isLogging())
        m_payloadLog->setChecked(false);
}

void MainWindow::updateConnectionSummary()
{
    const SessionProfile *selected = selectedProfile();
    QString next = QStringLiteral("Next: no profile selected");
    if (selected) {
        SessionProfile pending = m_profileDirty ? profileFromForm() : *selected;
        m_serialConfig->setTitle(QStringLiteral("Serial connection"));
        m_tcpConfig->setTitle(pending.transport == SessionTransport::Telnet
            ? QStringLiteral("Telnet connection (unencrypted)")
            : pending.transport == SessionTransport::Ssh
                ? QStringLiteral("SSH connection (encrypted)")
                : QStringLiteral("Network connection (unencrypted)"));
        next = QStringLiteral("Next: %1 — %2%3")
            .arg(pending.name, describeProfile(pending), m_profileDirty ? QStringLiteral(" · unsaved edits") : QString());
    }
    QString summary;
    if (m_activeProfileSnapshot && hasBusySession()) {
        const QString activeName = m_activeProfileSnapshot->name;
        summary = QStringLiteral("Running: %1 — %2 · %3\n%4")
            .arg(activeName, describeProfile(*m_activeProfileSnapshot), m_sessionState, next);
    } else {
        summary = selected ? next
            : QStringLiteral("No profile selected. Choose a profile before connecting.");
    }
    if (!m_legacySerialFallbackNotice.isEmpty())
        summary += QStringLiteral("\n%1").arg(m_legacySerialFallbackNotice);
    m_connectionSummary->setText(summary);
}

void MainWindow::showHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                                   const QString &keyType, const QString &fingerprint)
{
    if (m_activeSession != &m_sshSession || requestId != m_sshSession.requestId()
        || m_sshSession.sessionState() != QStringLiteral("Opening"))
        return;

    closeSshPrompt();
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(QStringLiteral("Verify SSH host key"));
    auto *layout = new QVBoxLayout(dialog);
    auto *details = new QLabel(QStringLiteral(
        "First connection to this host. Verify this fingerprint through a trusted independent channel before accepting.\n\n"
        "Host: %1\nPort: %2\nKey type: %3\nSHA-256 fingerprint: %4\n\n"
        "Trust once applies only to this connection. Trust and save stores the key in this app's SSH known-hosts file.")
        .arg(host).arg(port).arg(keyType, fingerprint), dialog);
    details->setWordWrap(true);
    layout->addWidget(details);

    auto *buttons = new QHBoxLayout;
    auto *reject = new QPushButton(QStringLiteral("Reject"), dialog);
    auto *trustOnce = new QPushButton(QStringLiteral("Trust once"), dialog);
    auto *trustSave = new QPushButton(QStringLiteral("Trust and save"), dialog);
    buttons->addWidget(reject);
    buttons->addStretch(1);
    buttons->addWidget(trustOnce);
    buttons->addWidget(trustSave);
    layout->addLayout(buttons);

    dialog->setProperty("sshResponseSent", false);
    m_sshPrompt = dialog;
    const auto answer = [this, dialog, requestId](SshSession::HostKeyDecision decision) {
        dialog->setProperty("sshResponseSent", true);
        if (requestId == m_sshSession.requestId()
            && m_sshSession.sessionState() == QStringLiteral("Opening"))
            m_sshSession.answerHostKey(requestId, decision);
        dialog->close();
    };
    connect(reject, &QPushButton::clicked, this, [answer] {
        answer(SshSession::HostKeyDecision::Reject);
    });
    connect(trustOnce, &QPushButton::clicked, this, [answer] {
        answer(SshSession::HostKeyDecision::TrustOnce);
    });
    connect(trustSave, &QPushButton::clicked, this, [answer] {
        answer(SshSession::HostKeyDecision::TrustAndSave);
    });
    connect(dialog, &QDialog::finished, this, [this, dialog, requestId] {
        const bool answered = dialog->property("sshResponseSent").toBool();
        if (!answered && requestId == m_sshSession.requestId()
            && m_sshSession.sessionState() == QStringLiteral("Opening"))
            m_sshSession.answerHostKey(requestId, SshSession::HostKeyDecision::Reject);
        if (m_sshPrompt == dialog)
            m_sshPrompt.clear();
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::showCredentialsPrompt(quint64 requestId, bool privateKey)
{
    if (m_activeSession != &m_sshSession || requestId != m_sshSession.requestId()
        || m_sshSession.sessionState() != QStringLiteral("Opening"))
        return;

    closeSshPrompt();
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(privateKey ? QStringLiteral("Private-key passphrase")
                                     : QStringLiteral("SSH password"));
    auto *layout = new QVBoxLayout(dialog);
    auto *details = new QLabel(privateKey
        ? QStringLiteral("Enter the passphrase for the selected private key. It is used only for this connection and is not saved.")
        : QStringLiteral("Enter the SSH account password. It is used only for this connection and is not saved."), dialog);
    details->setWordWrap(true);
    layout->addWidget(details);
    auto *secret = new QLineEdit(dialog);
    secret->setEchoMode(QLineEdit::Password);
    secret->setPlaceholderText(privateKey ? QStringLiteral("Private-key passphrase")
                                          : QStringLiteral("SSH password"));
    layout->addWidget(secret);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Continue"));
    layout->addWidget(buttons);

    dialog->setProperty("sshResponseSent", false);
    m_sshPrompt = dialog;
    connect(buttons, &QDialogButtonBox::accepted, this, [this, dialog, secret, requestId] {
        dialog->setProperty("sshResponseSent", true);
        if (requestId == m_sshSession.requestId()
            && m_sshSession.sessionState() == QStringLiteral("Opening")) {
            QString temporaryText = secret->text();
            QByteArray temporarySecret = temporaryText.toUtf8();
            temporaryText.fill(QChar(u'\0'));
            secret->clear();
            m_sshSession.provideSecret(requestId, std::move(temporarySecret));
        } else {
            secret->clear();
        }
        dialog->close();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, [this, requestId, dialog] {
        dialog->setProperty("sshResponseSent", true);
        if (requestId == m_sshSession.requestId()
            && m_sshSession.sessionState() == QStringLiteral("Opening"))
            m_sshSession.cancelOpening();
        dialog->close();
    });
    connect(dialog, &QDialog::finished, this, [this, dialog, requestId, secret] {
        secret->clear();
        const bool answered = dialog->property("sshResponseSent").toBool();
        if (!answered && requestId == m_sshSession.requestId()
            && m_sshSession.sessionState() == QStringLiteral("Opening"))
            m_sshSession.cancelOpening();
        if (m_sshPrompt == dialog)
            m_sshPrompt.clear();
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    secret->setFocus(Qt::OtherFocusReason);
}

void MainWindow::closeSshPrompt()
{
    if (!m_sshPrompt)
        return;
    QDialog *dialog = m_sshPrompt.data();
    m_sshPrompt.clear();
    dialog->setProperty("sshResponseSent", true);
    dialog->close();
}

void MainWindow::showSftpHostKeyPrompt(quint64 requestId, const QString &host, quint16 port,
                                       const QString &keyType, const QString &fingerprint)
{
    if (requestId != m_sftpSession.requestId() || !m_sftpSession.isOpening())
        return;
    closeSftpPrompt();
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(QStringLiteral("Verify SFTP SSH host key"));
    auto *layout = new QVBoxLayout(dialog);
    auto *details = new QLabel(QStringLiteral(
        "This SFTP browser opens a second SSH connection. Verify its host key independently before accepting.\n\n"
        "Host: %1\nPort: %2\nKey type: %3\nSHA-256 fingerprint: %4\n\n"
        "Trust once applies only to this SFTP connection. Trust and save stores it in this app's SSH known-hosts file.")
        .arg(host).arg(port).arg(keyType, fingerprint), dialog);
    details->setWordWrap(true);
    layout->addWidget(details);
    auto *buttons = new QHBoxLayout;
    auto *reject = new QPushButton(QStringLiteral("Reject"), dialog);
    auto *once = new QPushButton(QStringLiteral("Trust once"), dialog);
    auto *save = new QPushButton(QStringLiteral("Trust and save"), dialog);
    buttons->addWidget(reject);
    buttons->addStretch(1);
    buttons->addWidget(once);
    buttons->addWidget(save);
    layout->addLayout(buttons);
    dialog->setProperty("sftpResponseSent", false);
    m_sftpPrompt = dialog;
    const auto answer = [this, dialog, requestId](SftpSession::HostKeyDecision decision) {
        dialog->setProperty("sftpResponseSent", true);
        if (requestId == m_sftpSession.requestId() && m_sftpSession.isOpening())
            m_sftpSession.answerHostKey(requestId, decision);
        dialog->close();
    };
    connect(reject, &QPushButton::clicked, this, [answer] { answer(SftpSession::HostKeyDecision::Reject); });
    connect(once, &QPushButton::clicked, this, [answer] { answer(SftpSession::HostKeyDecision::TrustOnce); });
    connect(save, &QPushButton::clicked, this, [answer] { answer(SftpSession::HostKeyDecision::TrustAndSave); });
    connect(dialog, &QDialog::finished, this, [this, dialog, requestId] {
        if (!dialog->property("sftpResponseSent").toBool()
            && requestId == m_sftpSession.requestId() && m_sftpSession.isOpening())
            m_sftpSession.answerHostKey(requestId, SftpSession::HostKeyDecision::Reject);
        if (m_sftpPrompt == dialog)
            m_sftpPrompt.clear();
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::showSftpCredentialsPrompt(quint64 requestId, bool privateKey)
{
    if (requestId != m_sftpSession.requestId() || !m_sftpSession.isOpening())
        return;
    closeSftpPrompt();
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->setWindowTitle(privateKey ? QStringLiteral("SFTP private-key passphrase")
                                     : QStringLiteral("SFTP SSH password"));
    auto *layout = new QVBoxLayout(dialog);
    auto *details = new QLabel(privateKey
        ? QStringLiteral("Enter the key passphrase again for the separate SFTP connection. It is transient and not saved.")
        : QStringLiteral("Enter the account password again for the separate SFTP connection. It is transient and not saved."), dialog);
    details->setWordWrap(true);
    layout->addWidget(details);
    auto *secret = new QLineEdit(dialog);
    secret->setEchoMode(QLineEdit::Password);
    layout->addWidget(secret);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Continue"));
    layout->addWidget(buttons);
    dialog->setProperty("sftpResponseSent", false);
    m_sftpPrompt = dialog;
    connect(buttons, &QDialogButtonBox::accepted, this, [this, dialog, secret, requestId] {
        dialog->setProperty("sftpResponseSent", true);
        if (requestId == m_sftpSession.requestId() && m_sftpSession.isOpening()) {
            QString text = secret->text();
            QByteArray bytes = text.toUtf8();
            text.fill(QChar(u'\0'));
            secret->clear();
            m_sftpSession.provideSecret(requestId, std::move(bytes));
        } else {
            secret->clear();
        }
        dialog->close();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, [this, requestId, dialog] {
        dialog->setProperty("sftpResponseSent", true);
        if (requestId == m_sftpSession.requestId() && m_sftpSession.isOpening())
            m_sftpSession.cancelOpening();
        dialog->close();
    });
    connect(dialog, &QDialog::finished, this, [this, dialog, requestId, secret] {
        secret->clear();
        if (!dialog->property("sftpResponseSent").toBool()
            && requestId == m_sftpSession.requestId() && m_sftpSession.isOpening())
            m_sftpSession.cancelOpening();
        if (m_sftpPrompt == dialog)
            m_sftpPrompt.clear();
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    secret->setFocus(Qt::OtherFocusReason);
}

void MainWindow::closeSftpPrompt()
{
    if (!m_sftpPrompt)
        return;
    QDialog *dialog = m_sftpPrompt.data();
    m_sftpPrompt.clear();
    dialog->setProperty("sftpResponseSent", true);
    dialog->close();
}
