#include "MainWindow.h"
#include "LegacySerialProfileMigration.h"
#include "SerialBaudRateOptions.h"
#include "SerialHexPayload.h"
#include "SerialTextPayload.h"
#include "SessionCatalogDialog.h"
#include "SftpBrowserDialog.h"
#include "WorkspaceTab.h"
#include "PasteDialog.h"
#include "TerminalMiddleClickPaste.h"
#include "TerminalRightClickPaste.h"

#include <QCheckBox>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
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
#include <QTabWidget>
#include <QTabBar>
#include <QMenu>
#include <QStandardPaths>
#include <QDir>
#include <QCloseEvent>
#include <QUuid>
#include <QElapsedTimer>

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
    connect(&m_sftpBindings, &SftpWorkspaceBindings::statusMessage, this,
            [this](const QString &message) { statusBar()->showMessage(message, 15000); });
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

    auto *recoveryRow = new QHBoxLayout;
    recoveryRow->addWidget(new QLabel(QStringLiteral("Autosave open sessions every"), central));
    m_autoSaveIntervalMinutes = new QSpinBox(central);
    m_autoSaveIntervalMinutes->setObjectName(QStringLiteral("workspaceAutoSaveIntervalMinutes"));
    m_autoSaveIntervalMinutes->setRange(WorkspaceStateStore::MinimumAutoSaveIntervalMinutes,
                                        WorkspaceStateStore::MaximumAutoSaveIntervalMinutes);
    m_autoSaveIntervalMinutes->setValue(WorkspaceStateStore::DefaultAutoSaveIntervalMinutes);
    m_autoSaveIntervalMinutes->setSuffix(QStringLiteral(" min"));
    m_autoSaveIntervalMinutes->setToolTip(QStringLiteral(
        "This project saves the open profile references and selected tab. It does not save terminal output or credentials."));
    recoveryRow->addWidget(m_autoSaveIntervalMinutes);
    recoveryRow->addStretch(1);
    layout->addLayout(recoveryRow);

    m_serialConfig = new QGroupBox(QStringLiteral("Serial connection"), central);
    auto *form = new QFormLayout;

    m_port = new QComboBox(m_serialConfig);
    auto *refresh = new QPushButton(QStringLiteral("Refresh ports"), m_serialConfig);
    auto *portRow = new QHBoxLayout;
    portRow->addWidget(m_port, 1);
    portRow->addWidget(refresh);
    form->addRow(QStringLiteral("Port"), portRow);

    m_baud = new QComboBox(m_serialConfig);
    SerialBaudRateOptions::configure(m_baud);
    SerialBaudRateOptions::select(m_baud, 115200);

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
    m_forwardButton = new QPushButton(QStringLiteral("Local Forward…"), central);
    m_forwardButton->setEnabled(false);
    m_forwardButton->hide();
    m_paste = new QPushButton(QStringLiteral("Paste…"), central);
    m_paste->setObjectName(QStringLiteral("pastePreviewButton"));
    m_paste->setEnabled(false);
    connectionRow->addWidget(m_connect);
    connectionRow->addWidget(m_paste);
    connectionRow->addWidget(m_cancel);
    connectionRow->addWidget(m_sftpButton);
    connectionRow->addWidget(m_forwardButton);
    layout->addLayout(connectionRow);

    m_terminalTabs = new QTabWidget(central);
    m_terminalTabs->setTabsClosable(true);
    m_terminalTabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_terminalTabs, 1);

    m_serialHexControls = new QWidget(central);
    auto *serialHexRow = new QHBoxLayout(m_serialHexControls);
    auto *serialHexLabel = new QLabel(QStringLiteral("Serial hex TX"), m_serialHexControls);
    m_serialHexInput = new QLineEdit(m_serialHexControls);
    m_serialHexInput->setPlaceholderText(QStringLiteral("e.g. 01 03 00 00 00 02 C4 0B"));
    m_serialHexInput->setMaxLength(static_cast<int>(SerialHexPayload::MaximumBytes * 3));
    m_serialHexInput->setToolTip(QStringLiteral(
        "Enter hexadecimal byte pairs separated by optional spaces. No line ending is appended; up to 4096 bytes per send."));
    m_serialHexSend = new QPushButton(QStringLiteral("Send hex bytes"), m_serialHexControls);
    m_serialHexControls->hide();
    m_serialHexInput->setEnabled(false);
    m_serialHexSend->setEnabled(false);
    serialHexRow->addWidget(serialHexLabel);
    serialHexRow->addWidget(m_serialHexInput, 1);
    serialHexRow->addWidget(m_serialHexSend);
    layout->addWidget(m_serialHexControls);

    m_serialTextControls = new QWidget(central);
    auto *serialTextRow = new QHBoxLayout(m_serialTextControls);
    auto *serialTextLabel = new QLabel(QStringLiteral("Serial text TX"), m_serialTextControls);
    m_serialTextInput = new QLineEdit(m_serialTextControls);
    m_serialTextInput->setObjectName(QStringLiteral("serialTextPayload"));
    m_serialTextInput->setMaxLength(static_cast<int>(SerialTextPayload::MaximumBytes));
    m_serialTextInput->setPlaceholderText(QStringLiteral("e.g. AT+VERSION?"));
    m_serialTextLineEnding = new QComboBox(m_serialTextControls);
    m_serialTextLineEnding->setObjectName(QStringLiteral("serialTextLineEnding"));
    m_serialTextLineEnding->addItem(QStringLiteral("No ending"), static_cast<int>(SerialTextPayload::LineEnding::None));
    m_serialTextLineEnding->addItem(QStringLiteral("CR"), static_cast<int>(SerialTextPayload::LineEnding::CR));
    m_serialTextLineEnding->addItem(QStringLiteral("LF"), static_cast<int>(SerialTextPayload::LineEnding::LF));
    m_serialTextLineEnding->addItem(QStringLiteral("CRLF"), static_cast<int>(SerialTextPayload::LineEnding::CRLF));
    m_serialTextLineEnding->setCurrentIndex(3);
    m_serialTextSend = new QPushButton(QStringLiteral("Send text"), m_serialTextControls);
    m_serialTextControls->hide();
    m_serialTextInput->setEnabled(false);
    m_serialTextLineEnding->setEnabled(false);
    m_serialTextSend->setEnabled(false);
    serialTextRow->addWidget(serialTextLabel);
    serialTextRow->addWidget(m_serialTextInput, 1);
    serialTextRow->addWidget(m_serialTextLineEnding);
    serialTextRow->addWidget(m_serialTextSend);
    layout->addWidget(m_serialTextControls);

    auto *viewRow = new QHBoxLayout;
    m_clear = new QPushButton(QStringLiteral("Clear screen"), central);
    m_autoScroll = new QCheckBox(QStringLiteral("Auto-scroll"), central);
    m_autoScroll->setChecked(true);
    m_middleClickPaste = new QCheckBox(QStringLiteral("Middle-click paste"), central);
    m_middleClickPaste->setObjectName(QStringLiteral("middleClickPasteToggle"));
    {
        QSettings settings;
        m_middleClickPasteEnabled = TerminalMiddleClickPaste::loadEnabled(settings);
    }
    m_middleClickPaste->setChecked(m_middleClickPasteEnabled);
    m_rightClickPaste = new QCheckBox(QStringLiteral("Right-click paste"), central);
    m_rightClickPaste->setObjectName(QStringLiteral("rightClickPasteToggle"));
    {
        QSettings settings;
        m_rightClickPasteEnabled = TerminalRightClickPaste::loadEnabled(settings);
    }
    m_rightClickPaste->setChecked(m_rightClickPasteEnabled);
    auto *colorSchemeLabel = new QLabel(QStringLiteral("Terminal colors"), central);
    m_terminalColorScheme = new QComboBox(central);
    m_terminalColorScheme->setObjectName(QStringLiteral("terminalColorScheme"));
    for (const TerminalColorScheme &scheme : TerminalColorScheme::builtins())
        m_terminalColorScheme->addItem(scheme.name, scheme.id);
    const QString storedColorScheme = m_terminalColorSchemes.load();
    m_terminalColorScheme->setCurrentIndex(m_terminalColorScheme->findData(storedColorScheme));
    m_serialRxHexView = new QCheckBox(QStringLiteral("Serial RX Hex"), central);
    m_serialRxHexView->setObjectName(QStringLiteral("serialRxHexViewToggle"));
    m_serialRxHexView->setToolTip(QStringLiteral(
        "Inspect incoming serial bytes as offset-addressed hex and ASCII. Switching views clears the local terminal display; received bytes are not sent to the terminal parser while hex view is active."));
    m_serialRxHexView->hide();
    viewRow->addWidget(m_clear);
    viewRow->addWidget(m_autoScroll);
    viewRow->addWidget(m_middleClickPaste);
    viewRow->addWidget(m_rightClickPaste);
    viewRow->addWidget(colorSchemeLabel);
    viewRow->addWidget(m_terminalColorScheme);
    viewRow->addWidget(m_serialRxHexView);
    viewRow->addStretch(1);
    layout->addLayout(viewRow);

    m_payloadLog = new QCheckBox(QStringLiteral("Enable payload logging (off; TX means Qt-buffer accepted)"), central);
    m_payloadLog->setToolTip(QStringLiteral("TX records indicate bytes accepted into Qt's write buffer, not confirmed physical transmission."));
    layout->addWidget(m_payloadLog);
    m_counters = new QLabel(central);
    layout->addWidget(m_counters);
    setCentralWidget(central);

    auto *sessionDock = new QDockWidget(QStringLiteral("Session Tree"), this);
    sessionDock->setObjectName(QStringLiteral("sessionTreeDock"));
    sessionDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    m_sessionTree = new SessionTreeWidget(sessionDock);
    sessionDock->setWidget(m_sessionTree);
    addDockWidget(Qt::LeftDockWidgetArea, sessionDock);

    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    connect(m_connect, &QPushButton::clicked, this, &MainWindow::connectOrDisconnect);
    connect(m_serialHexSend, &QPushButton::clicked, this, &MainWindow::sendSerialHexPayload);
    connect(m_serialHexInput, &QLineEdit::returnPressed, m_serialHexSend, &QPushButton::click);
    connect(m_serialTextSend, &QPushButton::clicked, this, &MainWindow::sendSerialTextPayload);
    connect(m_serialTextInput, &QLineEdit::returnPressed, m_serialTextSend, &QPushButton::click);
    connect(m_sessionTree, &SessionTreeWidget::profileSelected, this, [this](const QString &id) {
        const int index = m_profiles->findData(id);
        if (index < 0) {
            statusBar()->showMessage(QStringLiteral("Selected profile no longer exists."), 5000);
            refreshSessionTree();
            return;
        }
        if (m_profiles->currentIndex() != index)
            m_profiles->setCurrentIndex(index);
    });
    m_sessionTreeOpenController = new SessionTreeOpenController(this);
    SessionTreeOpenActions treeOpenActions;
    treeOpenActions.findProfile = [this](const QString &id) { return profileById(id); };
    treeOpenActions.prepareSelection = [this](const QString &id) {
        const int index = m_profiles->findData(id);
        if (index < 0) {
            statusBar()->showMessage(QStringLiteral("That saved profile is no longer available."), 5000);
            refreshSessionTree();
            return false;
        }
        if (m_profiles->currentIndex() != index)
            m_profiles->setCurrentIndex(index);
        if (m_selectedProfileId != id)
            return false; // Unsaved-change handling may have rejected this selection.
        return !m_profileDirty || saveSelectedProfile();
    };
    treeOpenActions.canOpen = [this] {
        return m_catalogReady && !m_closeRequested && !m_workspaceCloseStarted;
    };
    treeOpenActions.createWorkspaceTab = [this](const SessionProfile &profile) {
        createWorkspaceTab(profile);
    };
    treeOpenActions.reportValidationError = [this](const QString &error) {
        statusBar()->showMessage(error, 8000);
    };
    m_sessionTreeOpenController->bind(m_sessionTree, std::move(treeOpenActions));
    connect(m_sessionTree, &SessionTreeWidget::tabActivated, this, [this](const QString &id) {
        for (int index = 0; index < m_workspaceTabs.size(); ++index) {
            WorkspaceTab *tab = m_workspaceTabs.at(index);
            if (tab->id() != id || tab->isRetired())
                continue;
            m_terminalTabs->setCurrentIndex(index);
            return;
        }
        statusBar()->showMessage(QStringLiteral("That session tab has already retired."), 5000);
        refreshSessionTree();
    });
    connect(m_terminalTabs, &QTabWidget::currentChanged,
            this, &MainWindow::setCurrentWorkspaceTab);
    connect(m_terminalTabs, &QTabWidget::tabCloseRequested,
            this, &MainWindow::closeWorkspaceTab);
    m_closeRightTabsController = new WorkspaceTabCloseController(this);
    connect(m_terminalTabs->tabBar(), &QWidget::customContextMenuRequested,
            this, [this](const QPoint &position) {
        if (!m_terminalTabs || !m_closeRightTabsController)
            return;
        const int colorTargetIndex = m_terminalTabs->tabBar()->tabAt(position);
        QString colorTargetId;
        bool colorTargetWritable = false;
        if (colorTargetIndex >= 0 && colorTargetIndex < m_workspaceTabs.size()) {
            WorkspaceTab *colorTarget = m_workspaceTabs.at(colorTargetIndex);
            colorTargetId = colorTarget->id();
            colorTargetWritable = !colorTarget->isClosing() && !colorTarget->isRetired()
                && !m_closeRequested && !m_workspaceCloseStarted;
        }
        const int anchorIndex = m_terminalTabs->currentIndex();
        if (anchorIndex < 0 || anchorIndex >= m_workspaceTabs.size())
            return;
        const QString anchorId = m_workspaceTabs.at(anchorIndex)->id();
        QMenu menu(m_terminalTabs->tabBar());
        if (!colorTargetId.isEmpty()) {
            QMenu *colorMenu = menu.addMenu(QStringLiteral("Tab Color"));
            for (const SessionTabColorPreset &preset : SessionTabColor::presets()) {
                QAction *setColor = colorMenu->addAction(preset.label);
                setColor->setEnabled(colorTargetWritable);
                connect(setColor, &QAction::triggered, &menu,
                        [this, colorTargetId, colorId = preset.id] {
                    setWorkspaceTabColor(colorTargetId, colorId);
                });
            }
            colorMenu->addSeparator();
            QAction *resetColor = colorMenu->addAction(QStringLiteral("Reset Tab Color"));
            resetColor->setEnabled(colorTargetWritable
                                   && !m_sessionTabColors.colorId(colorTargetId).isEmpty());
            connect(resetColor, &QAction::triggered, &menu, [this, colorTargetId] {
                resetWorkspaceTabColor(colorTargetId);
            });
            menu.addSeparator();
        }
        QAction *closeRight = menu.addAction(QStringLiteral("Close Tabs to the Right"));
        bool hasOpenTarget = false;
        for (int i = anchorIndex + 1; i < m_workspaceTabs.size(); ++i) {
            if (!m_workspaceTabs.at(i)->isClosing() && !m_workspaceTabs.at(i)->isRetired()) {
                hasOpenTarget = true;
                break;
            }
        }
        const WorkspaceTab *anchorTab = m_workspaceTabs.at(anchorIndex);
        closeRight->setEnabled(hasOpenTarget && !anchorTab->isClosing() && !anchorTab->isRetired()
                               && !m_closeRightTabsController->isBusy()
                               && !m_closeRequested && !m_workspaceCloseStarted);
        connect(closeRight, &QAction::triggered, &menu, [this, anchorId] {
            if (!m_closeRightTabsController)
                return;
            const bool accepted = m_closeRightTabsController->closeToRight(
                anchorId, workspaceCloseEntries(), m_closeRequested || m_workspaceCloseStarted,
                [this](const QString &tabId) { return closeWorkspaceTabById(tabId); });
            if (accepted)
                statusBar()->showMessage(QStringLiteral("Closing tabs to the right; each tab will retire after its receive data and workers finish."), 8000);
            else if (!m_closeRequested && !m_workspaceCloseStarted)
                statusBar()->showMessage(QStringLiteral("There are no open tabs to the right of the selected tab."), 5000);
        });
        menu.exec(m_terminalTabs->tabBar()->mapToGlobal(position));
    });
    connect(m_sftpButton, &QPushButton::clicked, this, &MainWindow::openSftpBrowser);
    connect(m_forwardButton, &QPushButton::clicked, this, &MainWindow::openLocalForwardDialog);
    connect(m_paste, &QPushButton::clicked, this, &MainWindow::openPasteDialog);
    connect(m_profiles, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &MainWindow::onProfileSelectionChanged);
    connect(m_autoSaveIntervalMinutes, qOverload<int>(&QSpinBox::valueChanged), this, [this](int minutes) {
        QSettings settings;
        settings.setValue(QStringLiteral("application.autoSaveHistoryInterval"), minutes);
        if (m_workspaceAutoSaveTimer && m_workspaceStateStore.isWritable())
            m_workspaceAutoSaveTimer->setInterval(minutes * 60 * 1000);
    });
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
        if (m_currentWorkspaceTab) m_currentWorkspaceTab->cancelOpening();
    });
    connect(m_clear, &QPushButton::clicked, this, [this] {
        if (m_currentWorkspaceTab && m_currentWorkspaceTab->serialRxHexViewEnabled())
            m_currentWorkspaceTab->clearSerialRxHexView();
        else if (m_terminal)
            m_terminal->clearScreen();
    });
    connect(m_serialRxHexView, &QCheckBox::toggled, this, [this](bool enabled) {
        if (m_currentWorkspaceTab)
            m_currentWorkspaceTab->setSerialRxHexViewEnabled(enabled);
    });
    connect(m_autoScroll, &QCheckBox::toggled, this, [this](bool enabled) {
        if (m_terminal && !m_terminal->setAutoScrollEnabled(enabled)) {
            const QSignalBlocker blocker(m_autoScroll);
            m_autoScroll->setChecked(true);
            statusBar()->showMessage(QStringLiteral(
                "Could not pause this terminal: paused-frame memory is limited to 8 MiB per tab and 32 MiB for the workspace."), 10000);
        }
    });
    connect(m_middleClickPaste, &QCheckBox::toggled, this, [this](bool enabled) {
        QSettings settings;
        if (!TerminalMiddleClickPaste::saveEnabled(settings, enabled)) {
            const QSignalBlocker blocker(m_middleClickPaste);
            m_middleClickPaste->setChecked(m_middleClickPasteEnabled);
            statusBar()->showMessage(QStringLiteral(
                "Could not save the middle-click paste preference; the previous setting remains active."), 8000);
            return;
        }
        m_middleClickPasteEnabled = enabled;
        for (WorkspaceTab *tab : m_workspaceTabs)
            tab->terminal()->setMiddleClickPasteEnabled(enabled);
    });
    connect(m_rightClickPaste, &QCheckBox::toggled, this, [this](bool enabled) {
        QSettings settings;
        if (!TerminalRightClickPaste::saveEnabled(settings, enabled)) {
            const QSignalBlocker blocker(m_rightClickPaste);
            m_rightClickPaste->setChecked(m_rightClickPasteEnabled);
            statusBar()->showMessage(QStringLiteral(
                "Could not save the right-click paste preference; the previous setting remains active."), 8000);
            return;
        }
        m_rightClickPasteEnabled = enabled;
        for (WorkspaceTab *tab : m_workspaceTabs)
            tab->terminal()->setRightClickPasteEnabled(enabled);
    });
    connect(m_terminalColorScheme, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index) {
        if (index < 0)
            return;
        const QString requested = m_terminalColorScheme->itemData(index).toString();
        if (!m_terminalColorSchemes.setSchemeId(requested)) {
            const QSignalBlocker blocker(m_terminalColorScheme);
            m_terminalColorScheme->setCurrentIndex(
                m_terminalColorScheme->findData(m_terminalColorSchemes.schemeId()));
            statusBar()->showMessage(QStringLiteral(
                "Could not save the terminal color scheme setting; the previous scheme remains active."), 10000);
            return;
        }
        statusBar()->showMessage(QStringLiteral("Terminal color scheme changed."), 3000);
    });
    connect(m_payloadLog, &QCheckBox::toggled, this, &MainWindow::togglePayloadLog);
    const auto updateSummary = [this] { markProfileDirty(); };
    for (QComboBox *box : {m_port, m_baud, m_dataBits, m_parity, m_stopBits, m_flowControl})
        connect(box, qOverload<int>(&QComboBox::currentIndexChanged), this, updateSummary);
    connect(m_baud->lineEdit(), &QLineEdit::textChanged, this, updateSummary);
    m_workspaceAutoSaveTimer = new QTimer(this);
    connect(m_workspaceAutoSaveTimer, &QTimer::timeout, this, [this] {
        if (!m_workspaceCloseStarted && !m_closeRequested && !m_restoringWorkspace
            && workspaceStatePersistenceAllowed()) {
            saveWorkspaceState(true);
        }
    });
    m_workspaceStateSaveTimer = new QTimer(this);
    m_workspaceStateSaveTimer->setSingleShot(true);
    m_workspaceStateSaveTimer->setInterval(250);
    connect(m_workspaceStateSaveTimer, &QTimer::timeout, this, [this] {
        if (!m_workspaceCloseStarted && !m_closeRequested && !m_restoringWorkspace
            && workspaceStatePersistenceAllowed()) {
            saveWorkspaceState(true);
        }
    });
    m_rxDrainTimer = new QTimer(this);
    m_rxDrainTimer->setInterval(16);
    connect(m_rxDrainTimer, &QTimer::timeout, this, &MainWindow::drainWorkspaceTabs);
    m_rxDrainTimer->start();
    auto *counterTimer = new QTimer(this);
    counterTimer->setInterval(250);
    connect(counterTimer, &QTimer::timeout, this, &MainWindow::updateCounters);
    counterTimer->start();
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
    m_sftpBindings.closeAll();
    // closeEvent coordinates all worker shutdown asynchronously before the
    // window can be destroyed. These are only safe for an already stopped or
    // idle fallback path; never initiate blocking queued shutdown from UI close.
}

WorkspaceTab *MainWindow::createWorkspaceTab(const SessionProfile &profile)
{
    if (m_restoringWorkspace && !m_restoreCreatingTab) {
        statusBar()->showMessage(QStringLiteral(
            "Last-session restore is in progress; wait for it to finish before opening another tab."), 8000);
        return nullptr;
    }
    if (!SessionWorkspacePolicy::canOpenTab(
            m_workspaceTabs.size(), m_closeRequested || m_workspaceCloseStarted)) {
        statusBar()->showMessage(m_workspaceCloseStarted || m_closeRequested
            ? QStringLiteral("A session close wave is active; new tabs are disabled until it finishes.")
            : QStringLiteral("The workspace is limited to 8 session tabs."), 8000);
        return nullptr;
    }
    auto *tab = new WorkspaceTab(profile, m_terminalTabs, m_pausedFrameBudget, this);
    m_terminalColorSchemes.registerTerminal(tab->terminal());
    tab->terminal()->setMiddleClickPasteEnabled(m_middleClickPasteEnabled);
    tab->terminal()->setRightClickPasteEnabled(m_rightClickPasteEnabled);
    if (!m_restoreCreatingTab)
        noteWorkspaceStateUserChange();
    m_sftpBindings.bindTab(tab);
    m_workspaceTabs.push_back(tab);
    const QString label = profile.name.isEmpty() ? sessionTransportLabel(profile.transport) : profile.name;
    const int index = m_terminalTabs->addTab(tab->page(), label);
    m_terminalTabs->setCurrentIndex(index);
    connect(tab, &WorkspaceTab::stateChanged, this, &MainWindow::handleWorkspaceState);
    connect(tab, &WorkspaceTab::errorOccurred, this, [this](WorkspaceTab *owner, const QString &message) {
        statusBar()->showMessage(QStringLiteral("%1: %2").arg(owner->profile().name, message), 15000);
    });
    connect(tab, &WorkspaceTab::countersChanged, this, [this](WorkspaceTab *owner) {
        if (owner == m_currentWorkspaceTab) updateCounters();
    });
    connect(tab, &WorkspaceTab::receiveSealed, this, [this](WorkspaceTab *owner, bool incomplete) {
        if (owner == m_currentWorkspaceTab)
            updateCounters();
        Q_UNUSED(incomplete);
        drainWorkspaceTabs();
    });
    connect(tab, &WorkspaceTab::retired, this, &MainWindow::handleWorkspaceRetired);
    if (SshSession *ssh = tab->sshSession()) {
        connect(ssh, &SshSession::localForwardStarted, this,
                [this, tab](quint64, quint16 port) {
            if (tab == m_currentWorkspaceTab) updateLocalForwardButton();
            statusBar()->showMessage(QStringLiteral("Local forward listening on 127.0.0.1:%1")
                                         .arg(port), 10000);
        });
        connect(ssh, &SshSession::localForwardStopped, this,
                [this, tab](quint64) {
            if (tab == m_currentWorkspaceTab) updateLocalForwardButton();
            statusBar()->showMessage(QStringLiteral("SSH local forward stopped."), 5000);
        });
        connect(ssh, &SshSession::localForwardError, this,
                [this, tab](quint64, const QString &message) {
            if (tab == m_currentWorkspaceTab) updateLocalForwardButton();
            statusBar()->showMessage(QStringLiteral("SSH local forward: %1").arg(message), 12000);
        });
    }
    connect(tab->terminal(), &TerminalWidget::parserCountersChanged, this,
            [this, tab] { if (tab == m_currentWorkspaceTab) updateCounters(); });
    connect(tab->terminal(), &TerminalWidget::cellGeometryChanged, this,
            [this, tab](int columns, int rows) {
        if (tab == m_currentWorkspaceTab) tab->resizeTerminal(columns, rows);
    });
    connect(tab, &WorkspaceTab::sshHostKeyRequested, this,
            [this](WorkspaceTab *owner, quint64 requestId, const QString &host, quint16 port,
                   const QString &type, const QString &fingerprint) {
        auto *dialog = new QDialog(owner->terminal());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setModal(false);
        dialog->setWindowTitle(QStringLiteral("Verify SSH host key"));
        auto *layout = new QVBoxLayout(dialog);
        auto *details = new QLabel(QStringLiteral("Verify this fingerprint independently before accepting.\n\nHost: %1\nPort: %2\nKey type: %3\nSHA-256: %4").arg(host).arg(port).arg(type, fingerprint), dialog);
        details->setWordWrap(true); layout->addWidget(details);
        auto *buttons = new QDialogButtonBox(dialog);
        auto *reject = buttons->addButton(QStringLiteral("Reject"), QDialogButtonBox::RejectRole);
        auto *once = buttons->addButton(QStringLiteral("Trust once"), QDialogButtonBox::AcceptRole);
        auto *save = buttons->addButton(QStringLiteral("Trust and save"), QDialogButtonBox::AcceptRole);
        layout->addWidget(buttons);
        auto answered = std::make_shared<bool>(false);
        const auto answer = [owner, requestId, dialog, answered](SshSession::HostKeyDecision decision) {
            *answered = true;
            if (!owner->isRetired() && owner->sshSession()->requestId() == requestId
                && owner->sshSession()->isOpening())
                owner->sshSession()->answerHostKey(requestId, decision);
            dialog->close();
        };
        connect(reject, &QPushButton::clicked, dialog, [answer] { answer(SshSession::HostKeyDecision::Reject); });
        connect(once, &QPushButton::clicked, dialog, [answer] { answer(SshSession::HostKeyDecision::TrustOnce); });
        connect(save, &QPushButton::clicked, dialog, [answer] { answer(SshSession::HostKeyDecision::TrustAndSave); });
        connect(dialog, &QDialog::finished, dialog, [owner, requestId, answered] {
            if (!*answered && !owner->isRetired() && owner->sshSession()->requestId() == requestId
                && owner->sshSession()->isOpening())
                owner->sshSession()->answerHostKey(requestId, SshSession::HostKeyDecision::Reject);
        });
        dialog->show();
    });
    connect(tab, &WorkspaceTab::sshCredentialsRequested, this,
            [this](WorkspaceTab *owner, quint64 requestId, bool privateKey) {
        auto *dialog = new QDialog(owner->terminal()); dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->setModal(false);
        dialog->setWindowTitle(privateKey ? QStringLiteral("Private-key passphrase") : QStringLiteral("SSH password"));
        auto *layout = new QVBoxLayout(dialog);
        auto *secret = new QLineEdit(dialog); secret->setEchoMode(QLineEdit::Password); layout->addWidget(secret);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
        buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Continue")); layout->addWidget(buttons);
        auto answered = std::make_shared<bool>(false);
        connect(buttons, &QDialogButtonBox::accepted, dialog, [owner, requestId, dialog, secret, answered] {
            *answered = true;
            if (!owner->isRetired() && owner->sshSession()->requestId() == requestId
                && owner->sshSession()->isOpening()) {
                QString value = secret->text(); QByteArray bytes = value.toUtf8();
                value.fill(QChar(u'\0')); secret->clear(); owner->sshSession()->provideSecret(requestId, std::move(bytes));
            }
            dialog->close();
        });
        connect(buttons, &QDialogButtonBox::rejected, dialog, [owner, requestId, dialog, secret, answered] {
            *answered = true; secret->clear();
            if (!owner->isRetired() && owner->sshSession()->requestId() == requestId)
                owner->sshSession()->cancelOpening();
            dialog->close();
        });
        connect(dialog, &QDialog::finished, dialog, [owner, requestId, secret, answered] {
            secret->clear();
            if (!*answered && !owner->isRetired() && owner->sshSession()->requestId() == requestId
                && owner->sshSession()->isOpening()) owner->sshSession()->cancelOpening();
        });
        dialog->show();
    });
    tab->start();
    setCurrentWorkspaceTab(index);
    refreshSessionTree();
    return tab;
}

void MainWindow::setCurrentWorkspaceTab(int index)
{
    if (m_restoringWorkspace && !m_restoreCreatingTab) {
        m_restoreSelectionChangedByUser = true;
        if (m_workspaceStateWriteCoordinator.noteSelectionChange())
            startWorkspaceStateAutoSaveIfAllowed();
    } else if (!m_restoreCreatingTab && !m_workspaceCloseStarted && !m_closeRequested) {
        noteWorkspaceStateUserChange();
    }
    for (WorkspaceTab *tab : m_workspaceTabs)
        tab->setInputActive(tab == (index >= 0 && index < m_workspaceTabs.size()
                                    ? m_workspaceTabs.at(index) : nullptr));
    m_currentWorkspaceTab = index >= 0 && index < m_workspaceTabs.size()
        ? m_workspaceTabs.at(index) : nullptr;
    m_terminal = m_currentWorkspaceTab ? m_currentWorkspaceTab->terminal() : nullptr;
    m_activeSession = m_currentWorkspaceTab ? m_currentWorkspaceTab->session() : nullptr;
    if (m_currentWorkspaceTab) {
        m_activeProfileSnapshot = m_currentWorkspaceTab->profile();
        m_activeProfileId = m_currentWorkspaceTab->profile().id;
        m_sessionState = m_currentWorkspaceTab->state();
        m_terminal->setEnabled(!m_currentWorkspaceTab->isClosing());
        if (m_autoScroll && !m_terminal->setAutoScrollEnabled(m_autoScroll->isChecked())) {
            const QSignalBlocker blocker(m_autoScroll);
            m_autoScroll->setChecked(true);
            m_terminal->setAutoScrollEnabled(true);
            statusBar()->showMessage(QStringLiteral(
                "Paused-frame memory is full; this tab resumed auto-scroll."), 10000);
        }
    } else {
        m_activeProfileSnapshot.reset(); m_activeProfileId.clear();
        m_sessionState = QStringLiteral("Disconnected");
    }
    const bool ssh = m_currentWorkspaceTab && m_currentWorkspaceTab->profile().transport == SessionTransport::Ssh;
    m_sftpButton->setVisible(ssh);
    m_sftpButton->setEnabled(ssh && m_currentWorkspaceTab->sshSession()->isConnected());
    m_forwardButton->setVisible(ssh);
    updateLocalForwardButton();
    m_paste->setEnabled(m_currentWorkspaceTab && m_currentWorkspaceTab->canAcceptUserInput()
                        && !m_workspaceCloseStarted);
    m_connect->setText(m_activeSession && m_activeSession->isConnected()
        ? QStringLiteral("Disconnect") : QStringLiteral("Connect"));
    m_connect->setEnabled(m_currentWorkspaceTab && !m_currentWorkspaceTab->isClosing());
    if (m_workspaceCloseStarted) m_connect->setEnabled(false);
    refreshSessionTree();
    updateCounters(); updateConnectionSummary();
    scheduleWorkspaceStateSave();
}

void MainWindow::closeWorkspaceTab(int index)
{
    if (index < 0 || index >= m_workspaceTabs.size()) return;
    WorkspaceTab *tab = m_workspaceTabs.at(index);
    if (!m_workspaceCloseStarted && !m_closeRequested)
        noteWorkspaceStateUserChange();
    const auto prompts = tab->terminal()->findChildren<QDialog *>();
    for (QDialog *prompt : prompts) prompt->close();
    m_sftpBindings.closeTab(tab);
    tab->requestClose();
    scheduleWorkspaceStateSave();
    refreshSessionTree();
    if (tab == m_currentWorkspaceTab)
        m_paste->setEnabled(false);
    statusBar()->showMessage(QStringLiteral("Closing %1; received bytes will be drained before the tab is retired.")
                                 .arg(tab->profile().name), 8000);
}

bool MainWindow::closeWorkspaceTabById(const QString &tabId)
{
    if (m_closeRequested || m_workspaceCloseStarted)
        return false;
    for (int index = 0; index < m_workspaceTabs.size(); ++index) {
        WorkspaceTab *tab = m_workspaceTabs.at(index);
        if (tab->id() != tabId || tab->isRetired() || tab->isClosing())
            continue;
        closeWorkspaceTab(index);
        return true;
    }
    return false;
}

bool MainWindow::setWorkspaceTabColor(const QString &tabId, const QString &colorId)
{
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs)) {
        if (tab->id() != tabId || tab->isClosing() || tab->isRetired()
            || m_closeRequested || m_workspaceCloseStarted)
            continue;
        if (!m_sessionTabColors.setColor(tabId, colorId))
            return false;
        applyWorkspaceTabColor(tabId);
        const SessionTabColorPreset *preset = SessionTabColor::preset(colorId);
        statusBar()->showMessage(QStringLiteral("Tab color set to %1 for this open session.")
                                     .arg(preset->label), 5000);
        return true;
    }
    return false;
}

bool MainWindow::resetWorkspaceTabColor(const QString &tabId)
{
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs)) {
        if (tab->id() != tabId || tab->isClosing() || tab->isRetired()
            || m_closeRequested || m_workspaceCloseStarted)
            continue;
        m_sessionTabColors.reset(tabId);
        applyWorkspaceTabColor(tabId);
        statusBar()->showMessage(QStringLiteral("Tab color reset for this open session."), 5000);
        return true;
    }
    return false;
}

void MainWindow::applyWorkspaceTabColor(const QString &tabId)
{
    for (int index = 0; index < m_workspaceTabs.size(); ++index) {
        if (m_workspaceTabs.at(index)->id() == tabId) {
            m_sessionTabColors.applyToTabBar(m_terminalTabs->tabBar(), index, tabId);
            return;
        }
    }
}

QVector<WorkspaceTabCloseEntry> MainWindow::workspaceCloseEntries() const
{
    QVector<WorkspaceTabCloseEntry> entries;
    entries.reserve(m_workspaceTabs.size());
    for (WorkspaceTab *tab : m_workspaceTabs)
        entries.push_back({tab->id(), tab->profile().id, tab->isClosing(), tab->isRetired()});
    return entries;
}

void MainWindow::handleWorkspaceRetired(WorkspaceTab *tab)
{
    const int index = m_workspaceTabs.indexOf(tab);
    if (index < 0) return;
    QWidget *page = m_terminalTabs->widget(index);
    m_sessionTabColors.removeTab(tab->id());
    m_sessionTabColors.applyToTabBar(m_terminalTabs->tabBar(), index, tab->id());
    m_terminalTabs->removeTab(index);
    m_workspaceTabs.removeAt(index);
    if (m_closeRightTabsController)
        m_closeRightTabsController->tabRetired(tab->id());
    m_sftpBindings.forget(tab);
    if (page) page->deleteLater();
    if (m_currentWorkspaceTab == tab) m_currentWorkspaceTab = nullptr;
    tab->deleteLater();
    setCurrentWorkspaceTab(m_terminalTabs->currentIndex());
    scheduleWorkspaceStateSave();
    refreshSessionTree();
    if (m_workspaceCloseStarted) maybeFinishWorkspaceClose();
}

void MainWindow::handleWorkspaceState(WorkspaceTab *tab, ByteSession *session, const QString &state)
{
    refreshSessionTree();
    if (tab != m_currentWorkspaceTab) return;
    m_activeSession = session; m_sessionState = state;
    m_connect->setText(state == QStringLiteral("Connected") ? QStringLiteral("Disconnect")
        : state == QStringLiteral("Opening") ? QStringLiteral("Connecting…")
        : state == QStringLiteral("Cancelling") ? QStringLiteral("Cancelling…") : QStringLiteral("Connect"));
    m_connect->setEnabled(!m_workspaceCloseStarted && !tab->isClosing()
        && state != QStringLiteral("Opening")
        && state != QStringLiteral("Cancelling") && state != QStringLiteral("Closing"));
    m_cancel->setEnabled(state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling"));
    m_sftpButton->setEnabled(tab->profile().transport == SessionTransport::Ssh
                             && tab->sshSession()->isConnected());
    updateLocalForwardButton();
    m_paste->setEnabled(tab == m_currentWorkspaceTab && tab->canAcceptUserInput()
                        && !m_workspaceCloseStarted);
    statusBar()->showMessage(QStringLiteral("%1 · %2").arg(tab->profile().name, state));
    if (state == QStringLiteral("Connected")) m_terminal->setFocus(Qt::OtherFocusReason);
    updateCounters(); updateConnectionSummary();
}

void MainWindow::drainWorkspaceTabs()
{
    if (m_workspaceTabs.isEmpty()) { maybeFinishWorkspaceClose(); return; }
    QVector<int> queued; queued.reserve(m_workspaceTabs.size());
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs))
        queued.push_back(tab->bufferedReceiveBytes());
    const auto slices = SessionWorkspacePolicy::planRxDrain(queued, m_rxRoundRobinStart);
    QElapsedTimer budget;
    budget.start();
    for (const auto &slice : slices) {
        if (budget.elapsed() >= SessionWorkspacePolicy::SoftBudgetMilliseconds)
            break;
        if (slice.tabIndex < 0 || slice.tabIndex >= m_workspaceTabs.size()) continue;
        m_workspaceTabs.at(slice.tabIndex)->takeReceivedBytes(slice.bytes);
    }
    m_rxRoundRobinStart = SessionWorkspacePolicy::nextStartIndex(m_rxRoundRobinStart, m_workspaceTabs.size());
    if (m_closeRequested) maybeFinishWorkspaceClose();
}

bool MainWindow::workspaceProfileInUse(const QString &profileId) const
{
    QVector<QString> ids;
    QVector<bool> retired;
    ids.reserve(m_workspaceTabs.size()); retired.reserve(m_workspaceTabs.size());
    for (WorkspaceTab *tab : m_workspaceTabs) {
        ids.push_back(tab->profile().id);
        retired.push_back(tab->isRetired());
    }
    return !SessionWorkspacePolicy::profileCanBeDeleted(ids, retired, profileId);
}

void MainWindow::refreshSessionTree()
{
    if (!m_sessionTree)
        return;
    m_sessionTree->setProfiles(m_catalogReady ? m_catalog.data().profiles : QVector<SessionProfile>{},
                               m_catalogReady ? m_selectedProfileId : QString());
    QVector<SessionTreeTabEntry> tabs;
    tabs.reserve(m_workspaceTabs.size());
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs)) {
        tabs.push_back({tab->id(), tab->profile().name,
                        tab->isClosing() ? QStringLiteral("Closing") : tab->state(),
                        tab->isClosing()});
    }
    m_sessionTree->setOpenTabs(tabs, m_currentWorkspaceTab ? m_currentWorkspaceTab->id() : QString());
    const bool canOpen = m_catalogReady && !m_closeRequested && !m_workspaceCloseStarted
        && m_workspaceTabs.size() < SessionWorkspacePolicy::MaxTabs && selectedProfile();
    m_sessionTree->setOpenAllowed(canOpen);
}

void MainWindow::beginWorkspaceClose()
{
    if (m_workspaceCloseStarted) return;
    m_workspaceCloseStarted = true;
    if (m_closeRightTabsController)
        m_closeRightTabsController->cancelPending();
    if (m_restoringWorkspace) {
        // Retire the restore transaction synchronously with the close wave.
        // A later Stay action must not inherit selection or write-arming state
        // from the incomplete restore.
        m_restoringWorkspace = false;
        m_workspaceStateWriteCoordinator.interruptRestore();
        m_restoreSelectionChangedByUser = false;
        m_restoreProfiles.clear();
        m_restoreNextIndex = 0;
        m_restoreSelectedIndex = -1;
        m_restoreSelectedTabId.clear();
    }
    refreshSessionTree();
    m_sftpBindings.closeAll();
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs)) {
        const auto prompts = tab->terminal()->findChildren<QDialog *>();
        for (QDialog *prompt : prompts) prompt->close();
        tab->requestClose();
    }
    maybeFinishWorkspaceClose();
}

void MainWindow::maybeFinishWorkspaceClose()
{
    if (!m_workspaceCloseStarted || !m_workspaceTabs.isEmpty()) return;
    if (m_closeProgress) m_closeProgress->hide();
    if (m_closeRequested) {
        m_closeCommitted = true;
        QTimer::singleShot(0, this, &QWidget::close);
    } else {
        m_workspaceCloseStarted = false;
        refreshSessionTree();
        m_workspaceStateFlushedForClose = false;
        statusBar()->showMessage(QStringLiteral("Closing sessions finished; the application stayed open."), 10000);
        saveWorkspaceState(true);
        m_transport->setEnabled(false);
        m_profiles->setEnabled(m_catalogReady);
        m_manageProfiles->setEnabled(m_catalogReady);
        m_connect->setEnabled(!m_workspaceCloseStarted && m_catalogReady && selectedProfile());
        if (m_terminal) m_terminal->setEnabled(true);
    }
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
    bool workspaceStateFlushed = true;
    if (!m_workspaceStateFlushedForClose) {
        workspaceStateFlushed = saveWorkspaceState(true, true);
        m_workspaceStateFlushedForClose = true;
    }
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
        m_closeProgressText->setText(workspaceStateFlushed
            ? QStringLiteral("Stopping all session tabs and draining retained output…")
            : QStringLiteral("Open-session state could not be saved; the previous state file remains unchanged. "
                             "Stopping all session tabs and draining retained output…"));
        layout->addWidget(m_closeProgressText);
        auto *stay = new QPushButton(QStringLiteral("Stay in app"), dialog);
        layout->addWidget(stay, 0, Qt::AlignRight);
        connect(stay, &QPushButton::clicked, this, [this] {
            m_closeRequested = false;
            m_workspaceStateFlushedForClose = false;
            refreshSessionTree();
            m_connect->setEnabled(false);
            if (m_closeProgressText)
                m_closeProgressText->setText(QStringLiteral("The application will stay open after sessions already closing finish."));
        });
        m_closeProgress = dialog;
    }
    if (m_closeProgressText && workspaceStateFlushed)
        m_closeProgressText->setText(QStringLiteral("Stopping all session tabs and draining retained output…"));
    m_closeProgress->show();
    m_closeProgress->raise();
    m_closeProgress->activateWindow();
    m_connect->setEnabled(false);
    refreshSessionTree();
    m_paste->setEnabled(false);
    m_cancel->setEnabled(false);
    m_transport->setEnabled(false);
    m_profiles->setEnabled(false);
    m_manageProfiles->setEnabled(false);
    m_saveProfile->setEnabled(false);
    if (m_terminal) m_terminal->setEnabled(false);
    m_sftpBindings.closeAll();
    beginWorkspaceClose();
    drainWorkspaceTabs();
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
    refreshSessionTree();
    const QString lockNote = m_catalog.isWritable() ? QString() : QStringLiteral(" Catalog is read-only because another instance owns its write lock.");
    statusBar()->showMessage(QStringLiteral("Profile catalog ready.%1%2")
        .arg(lockNote, m_legacySerialFallbackNotice.isEmpty()
            ? QString() : QStringLiteral(" %1").arg(m_legacySerialFallbackNotice)));
    updateConnectionSummary();
    initializeWorkspaceState();
}

void MainWindow::initializeWorkspaceState()
{
    QSettings settings;
    bool intervalOk = false;
    const int configuredInterval = settings.value(QStringLiteral("application.autoSaveHistoryInterval"),
        WorkspaceStateStore::DefaultAutoSaveIntervalMinutes).toInt(&intervalOk);
    const int interval = intervalOk
        ? qBound(WorkspaceStateStore::MinimumAutoSaveIntervalMinutes,
                 configuredInterval, WorkspaceStateStore::MaximumAutoSaveIntervalMinutes)
        : WorkspaceStateStore::DefaultAutoSaveIntervalMinutes;
    m_autoSaveIntervalMinutes->setValue(interval);

    QString error;
    if (!m_workspaceStateStore.open(m_catalog.directoryPath(), &error)) {
        statusBar()->showMessage(QStringLiteral(
            "Open-session restore is unavailable; the saved state was left unchanged. %1").arg(error), 15000);
        return;
    }
    m_workspaceStateReady = true;
    if (m_workspaceStateStore.isWritable()) {
        m_workspaceAutoSaveTimer->setInterval(interval * 60 * 1000);
    } else {
        statusBar()->showMessage(QStringLiteral(
            "Open sessions were read, but autosave is disabled because another application instance owns the state lock."), 12000);
    }

    const WorkspaceState saved = m_workspaceStateStore.state();
    const QString startupSessions = settings.value(QStringLiteral("editor.startupSessions"),
                                                   QStringLiteral("LastSessions")).toString().trimmed();
    if (startupSessions.compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
        m_workspaceStateWriteCoordinator.interruptRestore();
        return;
    }
    if (!WorkspaceStatePolicy::shouldRestoreLastSessions(startupSessions)) {
        statusBar()->showMessage(QStringLiteral(
            "Open-session restore was skipped because editor.startupSessions uses an unsupported value: %1. "
            "Supported values are LastSessions and None.").arg(startupSessions), 15000);
        m_workspaceStateWriteCoordinator.interruptRestore();
        return;
    }
    if (saved.openProfileIds.isEmpty()) {
        m_workspaceStateWriteCoordinator.completeRestore();
        startWorkspaceStateAutoSaveIfAllowed();
        return;
    }
    const WorkspaceStatePolicy::RestorePlan plan =
        WorkspaceStatePolicy::resolve(saved, m_catalog.data().profiles);
    m_restoreProfiles = plan.profilesInOrder;
    m_restoreSelectedIndex = plan.selectedIndex;
    m_restoreSkippedProfiles = plan.missingProfileIds.size();
    m_restoreNextIndex = 0;
    m_restoreSelectedTabId.clear();
    m_restoreSelectionChangedByUser = false;
    m_restoringWorkspace = true;
    m_workspaceStateWriteCoordinator.beginRestore();
    QTimer::singleShot(0, this, &MainWindow::restoreNextWorkspaceTab);
}

void MainWindow::restoreNextWorkspaceTab()
{
    if (!m_restoringWorkspace)
        return;
    if (m_closeRequested || m_workspaceCloseStarted) {
        m_restoringWorkspace = false;
        m_workspaceStateWriteCoordinator.interruptRestore();
        m_restoreSelectionChangedByUser = false;
        m_restoreProfiles.clear();
        return;
    }
    if (m_restoreNextIndex < m_restoreProfiles.size()) {
        const int restoreIndex = m_restoreNextIndex++;
        const SessionProfile profile = m_restoreProfiles.at(restoreIndex);
        QString validationError;
        if (!validateSessionProfile(profile, &validationError, true)) {
            ++m_restoreSkippedProfiles;
            QTimer::singleShot(0, this, &MainWindow::restoreNextWorkspaceTab);
            return;
        }
        m_restoreCreatingTab = true;
        WorkspaceTab *tab = createWorkspaceTab(profile);
        m_restoreCreatingTab = false;
        if (!tab) {
            ++m_restoreSkippedProfiles;
        } else if (restoreIndex == m_restoreSelectedIndex) {
            m_restoreSelectedTabId = tab->id();
        }
        // Create and begin each transport on a separate event-loop turn. The
        // transport startup itself remains asynchronous and uses normal prompts.
        QTimer::singleShot(0, this, &MainWindow::restoreNextWorkspaceTab);
        return;
    }

    m_restoringWorkspace = false;
    m_workspaceStateWriteCoordinator.completeRestore();
    startWorkspaceStateAutoSaveIfAllowed();
    int selected = -1;
    for (int index = 0; index < m_workspaceTabs.size(); ++index) {
        if (!m_restoreSelectedTabId.isEmpty()
            && m_workspaceTabs.at(index)->id() == m_restoreSelectedTabId) {
            selected = index;
            break;
        }
    }
    if (selected < 0 && !m_workspaceTabs.isEmpty())
        selected = 0;
    if (!m_restoreSelectionChangedByUser && selected >= 0)
        m_terminalTabs->setCurrentIndex(selected);
    if (m_restoreSkippedProfiles > 0) {
        statusBar()->showMessage(QStringLiteral(
            "Restored %1 session tab(s); skipped %2 missing or invalid profile reference(s).")
            .arg(m_workspaceTabs.size()).arg(m_restoreSkippedProfiles), 15000);
    } else if (!m_workspaceTabs.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Restored %1 session tab(s). Credentials and host-key prompts follow the normal connection flow.")
            .arg(m_workspaceTabs.size()), 10000);
    }
    saveWorkspaceState(true);
    m_restoreProfiles.clear();
    m_restoreNextIndex = 0;
    m_restoreSelectedIndex = -1;
    m_restoreSelectedTabId.clear();
    m_restoreSelectionChangedByUser = false;
}

bool MainWindow::workspaceStatePersistenceAllowed() const
{
    return m_workspaceStateWriteCoordinator.mayPersist();
}

void MainWindow::noteWorkspaceStateUserChange()
{
    m_workspaceStateWriteCoordinator.noteExplicitTabChange();
    startWorkspaceStateAutoSaveIfAllowed();
    scheduleWorkspaceStateSave();
}

void MainWindow::startWorkspaceStateAutoSaveIfAllowed()
{
    if (m_workspaceStateReady && m_workspaceStateStore.isWritable()
        && workspaceStatePersistenceAllowed() && m_workspaceAutoSaveTimer
        && !m_workspaceAutoSaveTimer->isActive())
        m_workspaceAutoSaveTimer->start();
}

void MainWindow::scheduleWorkspaceStateSave()
{
    if (!m_workspaceStateReady || m_restoringWorkspace || m_workspaceCloseStarted || m_closeRequested
        || !m_workspaceStateStore.isWritable() || !workspaceStatePersistenceAllowed()
        || !m_workspaceStateSaveTimer)
        return;
    m_workspaceStateSaveTimer->start();
}

bool MainWindow::saveWorkspaceState(bool reportFailure, bool forceFailureReport)
{
    if (!m_workspaceStateReady)
        return false;
    if (!m_workspaceStateStore.isWritable())
        return false;
    QVector<WorkspaceStatePolicy::TabSnapshotRef> tabs;
    tabs.reserve(m_workspaceTabs.size());
    for (WorkspaceTab *tab : std::as_const(m_workspaceTabs)) {
        if (!tab)
            continue;
        tabs.push_back({tab->id(), tab->profile().id, tab->isClosing(), tab->isRetired()});
    }
    QString error;
    const WorkspaceState state = WorkspaceStatePolicy::captureLiveTabs(
        tabs, m_currentWorkspaceTab ? m_currentWorkspaceTab->id() : QString(), &error);
    if (!error.isEmpty() || !m_workspaceStateWriteCoordinator.saveIfAllowed(
            m_workspaceStateStore, state, &error)) {
        if (reportFailure && (forceFailureReport || !m_workspaceStateSaveErrorNotified)) {
            statusBar()->showMessage(QStringLiteral("Open-session state was not saved; the previous file remains in place. %1")
                                         .arg(error), 15000);
            m_workspaceStateSaveErrorNotified = true;
        }
        return false;
    }
    m_workspaceStateSaveErrorNotified = false;
    return true;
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
    refreshSessionTree();
    if (m_connect) {
        const QString state = m_activeSession ? m_activeSession->sessionState() : QStringLiteral("Disconnected");
        const bool connected = state == QStringLiteral("Connected");
        const bool transitional = state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling")
            || state == QStringLiteral("Closing");
        m_connect->setEnabled(!m_workspaceCloseStarted
            && (connected || (!transitional && m_catalogReady && selectedProfile() != nullptr)));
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

bool MainWindow::hasBusySession() const
{
    for (WorkspaceTab *tab : m_workspaceTabs) {
        const QString state = tab->state();
        if (state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling")
            || state == QStringLiteral("Connected") || state == QStringLiteral("Closing"))
            return true;
    }
    return false;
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
        refreshSessionTree();
        if (m_sessionTree)
            m_sessionTree->selectProfile(m_selectedProfileId);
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
    if (m_sessionTree)
        m_sessionTree->selectProfile(id);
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
        SerialBaudRateOptions::select(m_baud, profile.baudRate);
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
    const bool activeSsh = m_currentWorkspaceTab
        && m_currentWorkspaceTab->profile().transport == SessionTransport::Ssh
        && m_currentWorkspaceTab->sshSession()->isConnected();
    m_sftpButton->setVisible(profile.transport == SessionTransport::Ssh || activeSsh);
    m_sftpButton->setEnabled(activeSsh);
    m_profileDirty = false;
    m_loadingProfile = false;
    updateConnectionSummary();
}

void MainWindow::applySelectedProfile()
{
    if (m_currentWorkspaceTab) {
        m_activeSession = m_currentWorkspaceTab->session();
        m_sessionState = m_currentWorkspaceTab->state();
    } else {
        m_activeSession = nullptr;
        m_sessionState = QStringLiteral("Disconnected");
    }
    updateCounters(); updateConnectionSummary();
}

SessionProfile MainWindow::profileFromForm() const
{
    SessionProfile profile;
    if (const SessionProfile *selected = selectedProfile())
        profile = *selected;
    if (profile.transport == SessionTransport::Serial) {
        profile.portName = m_port->currentData().toString();
        profile.baudRate = SerialBaudRateOptions::value(m_baud);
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
    if (m_sessionTree && !m_selectedProfileId.isEmpty())
        m_sessionTree->selectProfile(m_selectedProfileId);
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
                                             hasBusySession() ? m_activeProfileId : QString(), this,
                                             [this](const QString &id) { return workspaceProfileInUse(id); });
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
    if (m_sessionTree)
        m_sessionTree->selectProfile(m_selectedProfileId);
    if (const SessionProfile *profile = selectedProfile())
        applyProfileToForm(*profile);
    applySelectedProfile();
    updateConnectionSummary();
}

void MainWindow::openSftpBrowser()
{
    if (!m_currentWorkspaceTab)
        return;
    const auto connectSftp = [](WorkspaceTab *tab, SftpSession *sftp) {
        const QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        const QString knownHosts = configDirectory.isEmpty()
            ? QString() : QDir(configDirectory).filePath(QStringLiteral("ssh/known_hosts"));
        const SessionProfile &active = tab->profile();
        const bool privateKey = active.authMode == QStringLiteral("privateKey");
        return sftp->connectToHost(active.host, static_cast<quint16>(active.port),
                                   active.username, privateKey,
                                   active.privateKeyPath, knownHosts);
    };
    m_sftpBindings.openBrowser(m_currentWorkspaceTab, connectSftp);
}

void MainWindow::updateLocalForwardButton()
{
    if (!m_forwardButton)
        return;
    SshSession *ssh = m_currentWorkspaceTab ? m_currentWorkspaceTab->sshSession() : nullptr;
    const bool connected = ssh && ssh->isConnected() && !m_currentWorkspaceTab->isClosing()
        && !m_workspaceCloseStarted;
    if (ssh && ssh->hasLocalForward()) {
        m_forwardButton->setText(ssh->localForwardActive()
            ? QStringLiteral("Stop 127.0.0.1:%1").arg(ssh->localForwardPort())
            : QStringLiteral("Starting local forward…"));
        m_forwardButton->setEnabled(connected && ssh->localForwardActive());
    } else {
        m_forwardButton->setText(QStringLiteral("Local Forward…"));
        m_forwardButton->setEnabled(connected);
    }
}

void MainWindow::openLocalForwardDialog()
{
    WorkspaceTab *tab = m_currentWorkspaceTab;
    SshSession *ssh = tab ? tab->sshSession() : nullptr;
    if (!ssh || !ssh->isConnected() || tab->isClosing() || m_workspaceCloseStarted)
        return;
    if (ssh->hasLocalForward()) {
        ssh->stopLocalForward();
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("SSH Local TCP Forward"));
    auto *layout = new QFormLayout(&dialog);
    auto *localPort = new QSpinBox(&dialog);
    localPort->setRange(0, 65535);
    localPort->setValue(0);
    localPort->setSpecialValueText(QStringLiteral("Automatic (0)"));
    auto *remoteHost = new QLineEdit(QStringLiteral("127.0.0.1"), &dialog);
    remoteHost->setMaxLength(253);
    auto *remotePort = new QSpinBox(&dialog);
    remotePort->setRange(1, 65535);
    remotePort->setValue(80);
    layout->addRow(QStringLiteral("Local loopback port"), localPort);
    layout->addRow(QStringLiteral("SSH-reachable host"), remoteHost);
    layout->addRow(QStringLiteral("Remote port"), remotePort);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Start"));
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || tab != m_currentWorkspaceTab
        || tab->isClosing() || !ssh->isConnected())
        return;
    ssh->startLocalForward(static_cast<quint16>(localPort->value()), remoteHost->text(),
                           static_cast<quint16>(remotePort->value()));
    updateLocalForwardButton();
}

void MainWindow::openPasteDialog()
{
    WorkspaceTab *const target = m_currentWorkspaceTab;
    if (!target || !target->canAcceptUserInput() || m_workspaceCloseStarted)
        return;

    const QString targetId = target->id();
    const QPointer<WorkspaceTab> targetGuard(target);
    const QString clipboardSnapshot = QApplication::clipboard()->text();
    PasteTargetGuard targetBinding(targetGuard, targetId,
        [this](QObject *object, const QString &identity) {
            auto *tab = qobject_cast<WorkspaceTab *>(object);
            return tab && tab->id() == identity && m_currentWorkspaceTab == tab
                && m_workspaceTabs.contains(tab) && tab->canAcceptUserInput();
        });
    auto *dialog = new PasteDialog(clipboardSnapshot, std::move(targetBinding),
        [](QObject *object, const QString &text) {
            if (auto *tab = qobject_cast<WorkspaceTab *>(object))
                return tab->sendPasteText(text);
            return false;
        }, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->show();
}

void MainWindow::connectOrDisconnect()
{
    if (m_closeRequested || m_workspaceCloseStarted) return;
    if (m_currentWorkspaceTab && m_activeSession && m_activeSession->isConnected()) {
        m_currentWorkspaceTab->requestDisconnect();
        return;
    }
    if (m_currentWorkspaceTab && m_activeSession && m_activeSession->isOpening()) {
        m_currentWorkspaceTab->cancelOpening();
        return;
    }
    if (!m_catalogReady || (!m_currentWorkspaceTab && !selectedProfile())) {
        statusBar()->showMessage(QStringLiteral("Select a saved profile before connecting."));
        return;
    }
    if (!m_currentWorkspaceTab && m_profileDirty && !saveSelectedProfile()) return;
    SessionProfile snapshot = m_currentWorkspaceTab ? m_currentWorkspaceTab->profile() : *selectedProfile();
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
    if (!m_currentWorkspaceTab)
        createWorkspaceTab(snapshot);
    else if (!m_currentWorkspaceTab->start())
        statusBar()->showMessage(QStringLiteral("The tab is still draining or closing; reconnect is not yet available."), 8000);
}

void MainWindow::sendSerialHexPayload()
{
    if (!m_currentWorkspaceTab
        || m_currentWorkspaceTab->profile().transport != SessionTransport::Serial
        || !m_currentWorkspaceTab->serialSession()) {
        statusBar()->showMessage(QStringLiteral("Select a serial session tab before sending hex bytes."), 8000);
        return;
    }

    qsizetype queuedBytes = 0;
    QString error;
    if (!SerialHexPayload::send(m_currentWorkspaceTab->serialSession(),
                                m_serialHexInput->text(), &queuedBytes, &error)) {
        statusBar()->showMessage(QStringLiteral("Hex payload not sent: %1").arg(error), 10000);
        return;
    }
    statusBar()->showMessage(QStringLiteral(
        "Queued %1 serial byte(s); a later close/error may abandon them, and wire delivery is not confirmed.")
        .arg(queuedBytes), 8000);
}

void MainWindow::sendSerialTextPayload()
{
    if (!m_currentWorkspaceTab
        || m_currentWorkspaceTab->profile().transport != SessionTransport::Serial
        || !m_currentWorkspaceTab->serialSession()) {
        statusBar()->showMessage(QStringLiteral("Select a serial session tab before sending text."), 8000);
        return;
    }

    qsizetype queuedBytes = 0;
    QString error;
    const auto ending = static_cast<SerialTextPayload::LineEnding>(m_serialTextLineEnding->currentData().toInt());
    if (!SerialTextPayload::send(m_currentWorkspaceTab->serialSession(), m_serialTextInput->text(),
                                 ending, &queuedBytes, &error)) {
        statusBar()->showMessage(QStringLiteral("Text payload not sent: %1").arg(error), 10000);
        return;
    }
    statusBar()->showMessage(QStringLiteral(
        "Queued %1 serial byte(s); a later close/error may abandon them, and wire delivery is not confirmed.")
        .arg(queuedBytes), 8000);
}

void MainWindow::togglePayloadLog(bool enabled)
{
    if (!m_currentWorkspaceTab || !m_currentWorkspaceTab->serialSession()->isConnected()) {
        const QSignalBlocker blocker(m_payloadLog);
        m_payloadLog->setChecked(false);
        return;
    }
    if (!enabled) {
        m_currentWorkspaceTab->serialSession()->stopPayloadLog();
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Choose payload log"),
                                                       QString(), QStringLiteral("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty() || !m_currentWorkspaceTab->serialSession()->startPayloadLog(path)) {
        m_payloadLog->setChecked(false);
        return;
    }
    QMessageBox::information(this, QStringLiteral("Payload logging"),
                             QStringLiteral("Payload bytes will be recorded in hexadecimal with TX/RX direction. TX means Qt accepted bytes into its write buffer; it is not hardware confirmation."));
}

void MainWindow::updateCounters()
{
    if (!m_currentWorkspaceTab || !m_activeSession || !m_terminal) {
        m_counters->setText(QStringLiteral("No active profile · RX/TX counters unavailable"));
        m_payloadLog->setVisible(false);
        m_serialHexControls->setVisible(false);
        m_serialTextControls->setVisible(false);
        m_serialHexInput->setEnabled(false);
        m_serialHexSend->setEnabled(false);
        m_serialTextInput->setEnabled(false);
        m_serialTextLineEnding->setEnabled(false);
        m_serialTextSend->setEnabled(false);
        m_serialRxHexView->setVisible(false);
        m_serialRxHexView->setEnabled(false);
        {
            const QSignalBlocker blocker(m_serialRxHexView);
            m_serialRxHexView->setChecked(false);
        }
        return;
    }
    const TerminalParser::Counters &parser = m_terminal->parserCounters();
    QString transportCounters;
    if (m_currentWorkspaceTab->profile().transport == SessionTransport::Telnet) {
        const TelnetCodec::Counters &telnet = m_currentWorkspaceTab->telnetSession()->telnetCounters();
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
    const bool serialActive = m_currentWorkspaceTab->profile().transport == SessionTransport::Serial;
    m_serialHexControls->setVisible(serialActive);
    m_serialHexInput->setEnabled(serialActive && m_currentWorkspaceTab->serialSession()->isConnected());
    m_serialHexSend->setEnabled(serialActive && m_currentWorkspaceTab->serialSession()->isConnected());
    m_serialTextControls->setVisible(serialActive);
    m_serialTextInput->setEnabled(serialActive && m_currentWorkspaceTab->serialSession()->isConnected());
    m_serialTextLineEnding->setEnabled(serialActive && m_currentWorkspaceTab->serialSession()->isConnected());
    m_serialTextSend->setEnabled(serialActive && m_currentWorkspaceTab->serialSession()->isConnected());
    m_serialRxHexView->setVisible(serialActive);
    m_serialRxHexView->setEnabled(serialActive && !m_currentWorkspaceTab->isClosing());
    {
        const QSignalBlocker blocker(m_serialRxHexView);
        m_serialRxHexView->setChecked(serialActive && m_currentWorkspaceTab->serialRxHexViewEnabled());
    }
    m_payloadLog->setVisible(serialActive);
    if (serialActive && m_currentWorkspaceTab->serialSession()->isLogging() && !m_payloadLog->isChecked()) {
        m_payloadLog->setEnabled(false);
        m_payloadLog->setText(QStringLiteral("Closing payload log…"));
    } else {
        m_payloadLog->setEnabled(true);
        m_payloadLog->setText(QStringLiteral("Enable payload logging (off; TX means Qt-buffer accepted)"));
    }
    if (m_payloadLog->isChecked() && (!serialActive || !m_currentWorkspaceTab->serialSession()->isLogging()))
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
    if (m_activeProfileSnapshot && m_currentWorkspaceTab && hasBusySession()
        && (m_sessionState == QStringLiteral("Opening") || m_sessionState == QStringLiteral("Connected")
            || m_sessionState == QStringLiteral("Closing"))) {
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
