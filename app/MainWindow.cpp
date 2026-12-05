#include "MainWindow.h"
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

#include <utility>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_activeSession(&m_session)
{
    setWindowTitle(QStringLiteral("Serial Session"));
    resize(820, 600);

    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);

    m_transport = new QComboBox(central);
    m_transport->addItem(QStringLiteral("Serial"), QStringLiteral("Serial"));
    m_transport->addItem(QStringLiteral("Raw TCP (unencrypted)"), QStringLiteral("TCP"));
    m_transport->addItem(QStringLiteral("Telnet (unencrypted)"), QStringLiteral("Telnet"));
    m_transport->addItem(QStringLiteral("SSH (encrypted; TERM=dumb)"), QStringLiteral("SSH"));
    layout->addWidget(m_transport);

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

    m_connectionSummary = new QLabel(central);
    m_connectionSummary->setWordWrap(true);
    layout->addWidget(m_connectionSummary);

    auto *connectionRow = new QHBoxLayout;
    m_connect = new QPushButton(QStringLiteral("Connect"), central);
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
    connect(m_transport, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::selectTransport);
    connect(m_host, &QLineEdit::textChanged, this, [this] { updateConnectionSummary(); });
    connect(m_tcpPort, qOverload<int>(&QSpinBox::valueChanged), this, [this] { updateConnectionSummary(); });
    connect(m_sshUsername, &QLineEdit::textChanged, this, [this] { updateConnectionSummary(); });
    connect(m_sshAuthMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
        const bool usePrivateKey = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey");
        m_sshKeyPath->setVisible(usePrivateKey);
        m_sshBrowseKey->setVisible(usePrivateKey);
        updateConnectionSummary();
    });
    connect(m_sshKeyPath, &QLineEdit::textChanged, this, [this] { updateConnectionSummary(); });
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
        m_activeSession->sendBytes(bytes);
    });
    connect(m_terminal, &TerminalWidget::parserCountersChanged, this, &MainWindow::updateCounters);
    connect(m_terminal, &TerminalWidget::cellGeometryChanged, this,
            [this](int columns, int rows) {
        m_telnetSession.setWindowSize(columns, rows);
        m_sshSession.setWindowSize(columns, rows);
    });
    connect(m_payloadLog, &QCheckBox::toggled, this, &MainWindow::togglePayloadLog);
    const auto updateSummary = [this] { updateConnectionSummary(); };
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
    connect(&m_session, &ByteSession::errorOccurred, this, [this](const QString &message) {
        QMessageBox::warning(this, QStringLiteral("Serial session"), message);
    });
    connect(&m_tcpSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        QMessageBox::warning(this, QStringLiteral("Raw TCP session"), message);
    });
    connect(&m_telnetSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        QMessageBox::warning(this, QStringLiteral("Telnet session"), message);
    });
    connect(&m_sshSession, &ByteSession::errorOccurred, this, [this](const QString &message) {
        statusBar()->showMessage(QStringLiteral("SSH: %1").arg(message), 12000);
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

    restoreSettings();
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
    saveSettings();
    closeSftpPrompt();
    if (m_sftpDialog)
        m_sftpDialog->close();
    m_sftpSession.shutdown();
    m_session.disconnectPort();
    m_tcpSession.disconnectSession();
    m_telnetSession.disconnectSession();
    m_sshSession.disconnectSession();
    closeSshPrompt();
    m_session.stopPayloadLog();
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
    updateConnectionSummary();
}

void MainWindow::selectTransport(int index)
{
    const QString selected = m_transport->itemData(index).toString();
    if (selected == m_selectedTransport)
        return;
    if (m_finishTerminalInputPending || m_activeSession->bufferedReceiveBytes() > 0) {
        const QSignalBlocker blocker(m_transport);
        m_transport->setCurrentIndex(m_transport->findData(m_selectedTransport));
        statusBar()->showMessage(QStringLiteral("Wait for buffered terminal input to drain before changing transport."));
        return;
    }
    if (m_session.isConnected() || m_session.isOpening() || m_tcpSession.isConnected()
        || m_tcpSession.isOpening() || m_telnetSession.isConnected() || m_telnetSession.isOpening()
        || m_sshSession.isConnected() || m_sshSession.isOpening()
        || m_sshSession.sessionState() == QStringLiteral("Closing")) {
        const QSignalBlocker blocker(m_transport);
        m_transport->setCurrentIndex(m_transport->findData(m_selectedTransport));
        statusBar()->showMessage(QStringLiteral("Disconnect the current session before changing transport."));
        return;
    }
    if (selected == QStringLiteral("TCP"))
        m_activeSession = &m_tcpSession;
    else if (selected == QStringLiteral("Telnet"))
        m_activeSession = &m_telnetSession;
    else if (selected == QStringLiteral("SSH"))
        m_activeSession = &m_sshSession;
    else
        m_activeSession = &m_session;
    m_terminal->resetSession();
    m_selectedTransport = selected;
    m_sessionState = m_activeSession->sessionState();
    statusBar()->showMessage(m_sessionState);
    m_serialConfig->setVisible(m_activeSession == &m_session);
    m_tcpConfig->setVisible(m_activeSession != &m_session);
    m_sshConfig->setVisible(m_activeSession == &m_sshSession);
    m_sftpButton->setVisible(m_activeSession == &m_sshSession);
    m_sftpButton->setEnabled(m_activeSession == &m_sshSession && m_sshSession.isConnected());
    m_finishTerminalInputPending = false;
    updateConnectionSummary();
    updateCounters();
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
    m_connect->setEnabled(!transitioning);
    const bool sshClosing = session == &m_sshSession && state == QStringLiteral("Closing");
    m_cancel->setEnabled((opening && state != QStringLiteral("Cancelling")) || sshClosing);
    m_cancel->setText(state == QStringLiteral("Cancelling")
        ? QStringLiteral("Cancelling…")
        : sshClosing ? QStringLiteral("Close SSH session") : QStringLiteral("Cancel connection"));
    m_transport->setEnabled(!transitioning && state != QStringLiteral("Connected"));
    for (QWidget *control : {static_cast<QWidget *>(m_port), static_cast<QWidget *>(m_baud),
                             static_cast<QWidget *>(m_dataBits), static_cast<QWidget *>(m_parity),
                             static_cast<QWidget *>(m_stopBits), static_cast<QWidget *>(m_flowControl),
                             static_cast<QWidget *>(m_host), static_cast<QWidget *>(m_tcpPort)})
        control->setEnabled(!transitioning && state != QStringLiteral("Connected"));
    for (QWidget *control : {static_cast<QWidget *>(m_sshUsername),
                             static_cast<QWidget *>(m_sshAuthMode),
                             static_cast<QWidget *>(m_sshKeyPath),
                             static_cast<QWidget *>(m_sshBrowseKey)})
        control->setEnabled(!transitioning && state != QStringLiteral("Connected"));
    statusBar()->showMessage(state);
    if (state == QStringLiteral("Connected"))
        m_terminal->setFocus(Qt::OtherFocusReason);
    updateCounters();
}

void MainWindow::openSftpBrowser()
{
    if (!m_sshSession.isConnected()) {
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
            const bool privateKey = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey");
            m_sftpSession.connectToHost(m_host->text(), static_cast<quint16>(m_tcpPort->value()),
                m_sshUsername->text(), privateKey, m_sshKeyPath->text(), knownHosts);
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
    const bool privateKey = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey");
    if (!m_sftpSession.connectToHost(m_host->text(), static_cast<quint16>(m_tcpPort->value()),
                                     m_sshUsername->text(), privateKey,
                                     m_sshKeyPath->text(), knownHosts)) {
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
    m_terminal->resetSession();
    if (m_activeSession == &m_tcpSession) {
        m_tcpSession.connectToHost(m_host->text(), static_cast<quint16>(m_tcpPort->value()));
        return;
    }
    if (m_activeSession == &m_telnetSession) {
        m_telnetSession.setWindowSize(m_terminal->cellColumns(), m_terminal->cellRows());
        m_telnetSession.connectToHost(m_host->text(), static_cast<quint16>(m_tcpPort->value()));
        return;
    }
    if (m_activeSession == &m_sshSession) {
        const bool usePrivateKey = m_sshAuthMode->currentData().toString()
            == QStringLiteral("privateKey");
        m_sshSession.setWindowSize(m_terminal->cellColumns(), m_terminal->cellRows());
        m_sshSession.connectToHost(m_host->text(), static_cast<quint16>(m_tcpPort->value()),
            m_sshUsername->text(), usePrivateKey, m_sshKeyPath->text(),
            m_terminal->cellColumns(), m_terminal->cellRows());
        return;
    }
    if (m_port->currentData().toString().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Serial session"), QStringLiteral("No serial port is selected."));
        return;
    }
    m_session.connectPort(m_port->currentData().toString(), m_baud->currentData().toInt(),
                          static_cast<QSerialPort::DataBits>(m_dataBits->currentData().toInt()),
                          static_cast<QSerialPort::Parity>(m_parity->currentData().toInt()),
                          static_cast<QSerialPort::StopBits>(m_stopBits->currentData().toInt()),
                          static_cast<QSerialPort::FlowControl>(m_flowControl->currentData().toInt()));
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
    const QByteArray bytes = m_activeSession->takeReceivedBytes(64 * 1024);
    if (!bytes.isEmpty())
        m_terminal->feedBytes(bytes);
    if (m_finishTerminalInputPending && m_activeSession->bufferedReceiveBytes() == 0) {
        m_terminal->finishInput();
        m_finishTerminalInputPending = false;
    }
}

void MainWindow::updateCounters()
{
    const TerminalParser::Counters &parser = m_terminal->parserCounters();
    QString transportCounters;
    if (m_activeSession == &m_telnetSession) {
        const TelnetCodec::Counters &telnet = m_telnetSession.telnetCounters();
        transportCounters = QStringLiteral(" · Telnet incomplete frames/subnegotiations: %1/%2 · oversized subnegotiations: %3 · malformed SB/CR: %4/%5 · non-NVT high bytes: %6 · refused options: %7")
            .arg(telnet.incompleteFrames).arg(telnet.incompleteSubnegotiations)
            .arg(telnet.overlongSubnegotiations).arg(telnet.malformedSubnegotiations)
            .arg(telnet.malformedCr).arg(telnet.nonNvtOctets).arg(telnet.refusedNegotiations);
    }
    m_counters->setText(QStringLiteral("%1 · RX: %2 / 1048576 B · RX dropped newest: %3 B · TX abandoned/unconfirmed: %4 B · log dropped: %5 B · TX outstanding: %6 / 1048576 B · invalid UTF-8: %7 · ignored controls: %8 · parser aborts: %9 · overlong CSI/params/ESC/strings: %10/%11/%12/%13 · combining marks dropped: %14")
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
    if (m_activeSession == &m_tcpSession) {
        m_tcpConfig->setTitle(QStringLiteral("Raw TCP connection (unencrypted)"));
        m_connectionSummary->setText(QStringLiteral("Raw TCP · %1:%2 · unencrypted byte stream")
            .arg(m_host->text().trimmed().isEmpty() ? QStringLiteral("(host required)") : m_host->text().trimmed())
            .arg(m_tcpPort->value()));
        return;
    }
    if (m_activeSession == &m_sshSession) {
        const QString auth = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey")
            ? QStringLiteral("private key") : QStringLiteral("password");
        m_tcpConfig->setTitle(QStringLiteral("SSH connection (encrypted)"));
        m_connectionSummary->setText(QStringLiteral("SSH · %1:%2 · user %3 · %4 · TERM=dumb; limited full-screen compatibility; SSH payload logging disabled")
            .arg(m_host->text().trimmed().isEmpty() ? QStringLiteral("(host required)") : m_host->text().trimmed())
            .arg(m_tcpPort->value())
            .arg(m_sshUsername->text().trimmed().isEmpty() ? QStringLiteral("(username required)") : m_sshUsername->text().trimmed())
            .arg(auth));
        return;
    }
    if (m_activeSession == &m_telnetSession) {
        m_tcpConfig->setTitle(QStringLiteral("Telnet connection (unencrypted)"));
        m_connectionSummary->setText(QStringLiteral("Telnet · %1:%2 · unencrypted · limited terminal profile; no terminal type is declared")
            .arg(m_host->text().trimmed().isEmpty() ? QStringLiteral("(host required)") : m_host->text().trimmed())
            .arg(m_tcpPort->value()));
        return;
    }
    const QString port = m_port->currentData().toString().isEmpty()
        ? QStringLiteral("(no device selected)") : m_port->currentData().toString();
    m_connectionSummary->setText(QStringLiteral("Connection summary: %1 · %2 baud · %3 data bits · %4 parity · %5 stop bits · %6 flow control")
        .arg(port, m_baud->currentText(), m_dataBits->currentText(), m_parity->currentText(),
             m_stopBits->currentText(), m_flowControl->currentText()));
}

void MainWindow::restoreSettings()
{
    QSettings settings;
    m_baud->setCurrentIndex(m_baud->findData(settings.value(QStringLiteral("serial/baud"), 115200).toInt()));
    m_dataBits->setCurrentIndex(m_dataBits->findData(settings.value(QStringLiteral("serial/dataBits"), 8).toInt()));
    m_parity->setCurrentIndex(m_parity->findData(settings.value(QStringLiteral("serial/parity"), QSerialPort::NoParity).toInt()));
    m_stopBits->setCurrentIndex(m_stopBits->findData(settings.value(QStringLiteral("serial/stopBits"), QSerialPort::OneStop).toInt()));
    m_flowControl->setCurrentIndex(m_flowControl->findData(settings.value(QStringLiteral("serial/flowControl"), QSerialPort::NoFlowControl).toInt()));
    m_port->setProperty("lastPort", settings.value(QStringLiteral("serial/port")));
    m_host->setText(settings.value(QStringLiteral("tcp/host")).toString());
    m_tcpPort->setValue(settings.value(QStringLiteral("tcp/port"), 0).toInt());
    m_sshUsername->setText(settings.value(QStringLiteral("ssh/username")).toString());
    m_sshAuthMode->setCurrentIndex(m_sshAuthMode->findData(
        settings.value(QStringLiteral("ssh/authMode"), QStringLiteral("password")).toString()));
    m_sshKeyPath->setText(settings.value(QStringLiteral("ssh/privateKeyPath")).toString());
    const bool usePrivateKey = m_sshAuthMode->currentData().toString() == QStringLiteral("privateKey");
    m_sshKeyPath->setVisible(usePrivateKey);
    m_sshBrowseKey->setVisible(usePrivateKey);
}

void MainWindow::saveSettings()
{
    QSettings settings;
    settings.setValue(QStringLiteral("serial/port"), m_port->currentData());
    settings.setValue(QStringLiteral("serial/baud"), m_baud->currentData());
    settings.setValue(QStringLiteral("serial/dataBits"), m_dataBits->currentData());
    settings.setValue(QStringLiteral("serial/parity"), m_parity->currentData());
    settings.setValue(QStringLiteral("serial/stopBits"), m_stopBits->currentData());
    settings.setValue(QStringLiteral("serial/flowControl"), m_flowControl->currentData());
    settings.setValue(QStringLiteral("tcp/host"), m_host->text());
    settings.setValue(QStringLiteral("tcp/port"), m_tcpPort->value());
    settings.setValue(QStringLiteral("ssh/username"), m_sshUsername->text());
    settings.setValue(QStringLiteral("ssh/authMode"), m_sshAuthMode->currentData());
    settings.setValue(QStringLiteral("ssh/privateKeyPath"), m_sshKeyPath->text());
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
