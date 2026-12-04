#include "MainWindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QSignalBlocker>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Serial Session"));
    resize(820, 600);

    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    auto *form = new QFormLayout;

    m_port = new QComboBox(central);
    auto *refresh = new QPushButton(QStringLiteral("Refresh ports"), central);
    auto *portRow = new QHBoxLayout;
    portRow->addWidget(m_port, 1);
    portRow->addWidget(refresh);
    form->addRow(QStringLiteral("Port"), portRow);

    m_baud = new QComboBox(central);
    for (const int baud : {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400})
        m_baud->addItem(QString::number(baud), baud);
    m_baud->setCurrentIndex(m_baud->findData(115200));

    m_dataBits = new QComboBox(central);
    for (const int bits : {5, 6, 7, 8})
        m_dataBits->addItem(QString::number(bits), bits);
    m_dataBits->setCurrentIndex(m_dataBits->findData(8));

    m_parity = new QComboBox(central);
    m_parity->addItem(QStringLiteral("None"), QSerialPort::NoParity);
    m_parity->addItem(QStringLiteral("Even"), QSerialPort::EvenParity);
    m_parity->addItem(QStringLiteral("Odd"), QSerialPort::OddParity);
    m_parity->addItem(QStringLiteral("Space"), QSerialPort::SpaceParity);
    m_parity->addItem(QStringLiteral("Mark"), QSerialPort::MarkParity);

    m_stopBits = new QComboBox(central);
    m_stopBits->addItem(QStringLiteral("1"), QSerialPort::OneStop);
    m_stopBits->addItem(QStringLiteral("1.5"), QSerialPort::OneAndHalfStop);
    m_stopBits->addItem(QStringLiteral("2"), QSerialPort::TwoStop);

    m_flowControl = new QComboBox(central);
    m_flowControl->addItem(QStringLiteral("None"), QSerialPort::NoFlowControl);
    m_flowControl->addItem(QStringLiteral("Hardware"), QSerialPort::HardwareControl);
    m_flowControl->addItem(QStringLiteral("Software"), QSerialPort::SoftwareControl);

    form->addRow(QStringLiteral("Baud rate"), m_baud);
    form->addRow(QStringLiteral("Data bits"), m_dataBits);
    form->addRow(QStringLiteral("Parity"), m_parity);
    form->addRow(QStringLiteral("Stop bits"), m_stopBits);
    form->addRow(QStringLiteral("Flow control"), m_flowControl);
    layout->addLayout(form);

    m_connectionSummary = new QLabel(central);
    m_connectionSummary->setWordWrap(true);
    layout->addWidget(m_connectionSummary);

    auto *connectionRow = new QHBoxLayout;
    m_connect = new QPushButton(QStringLiteral("Connect"), central);
    m_cancel = new QPushButton(QStringLiteral("Cancel opening"), central);
    m_cancel->setEnabled(false);
    connectionRow->addWidget(m_connect);
    connectionRow->addWidget(m_cancel);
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
    connect(m_cancel, &QPushButton::clicked, &m_session, &SerialSession::cancelOpen);
    connect(m_clear, &QPushButton::clicked, m_terminal, &TerminalWidget::clearScreen);
    connect(m_autoScroll, &QCheckBox::toggled, m_terminal, &TerminalWidget::setAutoScrollEnabled);
    connect(m_terminal, &TerminalWidget::sendRequested, this, [this](const QByteArray &bytes) {
        m_session.sendBytes(bytes);
    });
    connect(m_terminal, &TerminalWidget::parserCountersChanged, this, &MainWindow::updateCounters);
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
    connect(&m_session, &SerialSession::countersChanged, this, &MainWindow::updateCounters);
    connect(&m_session, &SerialSession::stateChanged, this, [this](const QString &state) {
        m_sessionState = state;
        if (state == QStringLiteral("Disconnected") || state == QStringLiteral("Error")
            || state == QStringLiteral("Cancelled"))
            m_finishTerminalInputPending = true;
        if (state == QStringLiteral("Connected"))
            m_connect->setText(QStringLiteral("Disconnect"));
        else if (state == QStringLiteral("Opening"))
            m_connect->setText(QStringLiteral("Opening…"));
        else if (state == QStringLiteral("Cancelling"))
            m_connect->setText(QStringLiteral("Cancelling…"));
        else if (state == QStringLiteral("Closing"))
            m_connect->setText(QStringLiteral("Disconnecting…"));
        else
            m_connect->setText(QStringLiteral("Connect"));
        const bool opening = state == QStringLiteral("Opening") || state == QStringLiteral("Cancelling");
        const bool transitioning = opening || state == QStringLiteral("Closing");
        m_connect->setEnabled(!transitioning);
        m_cancel->setEnabled(state == QStringLiteral("Opening"));
        if (state == QStringLiteral("Cancelling"))
            m_cancel->setText(QStringLiteral("Cancelling…"));
        else
            m_cancel->setText(QStringLiteral("Cancel opening"));
        const bool active = transitioning || state == QStringLiteral("Connected");
        for (QWidget *control : {static_cast<QWidget *>(m_port), static_cast<QWidget *>(m_baud),
                                 static_cast<QWidget *>(m_dataBits), static_cast<QWidget *>(m_parity),
                                 static_cast<QWidget *>(m_stopBits), static_cast<QWidget *>(m_flowControl)})
            control->setEnabled(!active);
        statusBar()->showMessage(state);
        if (state == QStringLiteral("Connected"))
            m_terminal->setFocus(Qt::OtherFocusReason);
        updateCounters();
    });
    connect(&m_session, &SerialSession::errorOccurred, this, [this](const QString &message) {
        QMessageBox::warning(this, QStringLiteral("Serial session"), message);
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
    m_session.disconnectPort();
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

void MainWindow::connectOrDisconnect()
{
    if (m_finishTerminalInputPending) {
        statusBar()->showMessage(QStringLiteral("Finishing received terminal bytes before reconnecting…"));
        return;
    }
    if (m_session.isConnected()) {
        m_session.disconnectPort();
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
    const QByteArray bytes = m_session.takeReceivedBytes(64 * 1024);
    if (!bytes.isEmpty())
        m_terminal->feedBytes(bytes);
    if (m_finishTerminalInputPending && m_session.bufferedReceiveBytes() == 0) {
        m_terminal->finishInput();
        m_finishTerminalInputPending = false;
    }
}

void MainWindow::updateCounters()
{
    const TerminalParser::Counters &parser = m_terminal->parserCounters();
    m_counters->setText(QStringLiteral("%1 · RX: %2 / 1048576 B · RX dropped newest: %3 B · TX abandoned/unconfirmed: %4 B · log dropped: %5 B · TX outstanding: %6 / 1048576 B · invalid UTF-8: %7 · ignored controls: %8 · parser aborts: %9 · overlong CSI/strings: %10/%11 · combining marks dropped: %12")
        .arg(m_sessionState)
        .arg(m_session.bufferedReceiveBytes())
        .arg(m_session.receivedBytesDropped())
        .arg(m_session.txBytesDiscarded())
        .arg(m_session.logBytesDropped())
        .arg(m_session.pendingWriteBytes())
        .arg(parser.invalidUtf8)
        .arg(parser.ignoredControl)
        .arg(parser.parserAbort)
        .arg(parser.overlongCsi)
        .arg(parser.overlongString)
        .arg(m_terminal->discardedCombiningMarks()));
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
}
