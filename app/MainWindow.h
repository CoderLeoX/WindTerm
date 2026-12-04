#pragma once

#include "SerialSession.h"
#include "TerminalWidget.h"

#include <QMap>
#include <QMainWindow>
#include <memory>

class QComboBox;
class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private:
    void refreshPorts();
    void connectOrDisconnect();
    void togglePayloadLog(bool enabled);
    void drainReceivedBytes();
    void updateCounters();
    void updateConnectionSummary();
    void restoreSettings();
    void saveSettings();

    SerialSession m_session;
    QComboBox *m_port = nullptr;
    QComboBox *m_baud = nullptr;
    QComboBox *m_dataBits = nullptr;
    QComboBox *m_parity = nullptr;
    QComboBox *m_stopBits = nullptr;
    QComboBox *m_flowControl = nullptr;
    QCheckBox *m_payloadLog = nullptr;
    QCheckBox *m_autoScroll = nullptr;
    TerminalWidget *m_terminal = nullptr;
    QPushButton *m_connect = nullptr;
    QPushButton *m_cancel = nullptr;
    QPushButton *m_clear = nullptr;
    QLabel *m_connectionSummary = nullptr;
    QLabel *m_counters = nullptr;
    QTimer *m_rxDrainTimer = nullptr;
    QTimer *m_portPollTimer = nullptr;
    QMap<QString, QString> m_knownPorts;
    bool m_portCatalogInitialized = false;
    bool m_finishTerminalInputPending = false;
    QString m_sessionState = QStringLiteral("Disconnected");
};
