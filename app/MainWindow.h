#pragma once

#include "SerialSession.h"

#include <QMap>
#include <QMainWindow>
#include <memory>

class QComboBox;
class QCheckBox;
class QLineEdit;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QTextDecoder;
class QScrollBar;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private:
    void refreshPorts();
    void connectOrDisconnect();
    void sendInput();
    void togglePayloadLog(bool enabled);
    QByteArray encodedInput(bool *ok) const;
    void drainReceivedBytes();
    void updateCounters();
    void appendBoundedDisplayText(const QString &text);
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
    QComboBox *m_encoding = nullptr;
    QCheckBox *m_appendLf = nullptr;
    QCheckBox *m_payloadLog = nullptr;
    QCheckBox *m_autoScroll = nullptr;
    QLineEdit *m_input = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QPushButton *m_connect = nullptr;
    QPushButton *m_cancel = nullptr;
    QPushButton *m_clear = nullptr;
    QLabel *m_connectionSummary = nullptr;
    QLabel *m_counters = nullptr;
    QTextDecoder *m_decoder = nullptr;
    QTimer *m_rxDrainTimer = nullptr;
    QTimer *m_portPollTimer = nullptr;
    QMap<QString, QString> m_knownPorts;
    bool m_portCatalogInitialized = false;
    qint64 m_displayTrimmedCharacters = 0;
    QString m_sessionState = QStringLiteral("Disconnected");
};
