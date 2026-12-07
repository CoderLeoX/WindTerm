#pragma once

#include "SessionCatalogStore.h"
#include "TerminalWidget.h"
#include "WorkspaceTab.h"
#include "SessionWorkspacePolicy.h"
#include "SftpWorkspaceBindings.h"
#include "SessionTreeWidget.h"
#include "SessionTreeOpenController.h"
#include "WorkspaceStatePolicy.h"
#include "WorkspaceStateStore.h"
#include "WorkspaceTabCloseController.h"
#include "TerminalColorSchemeController.h"
#include "SessionTabColor.h"

#include <QMap>
#include <QMainWindow>
#include <QPointer>
#include <memory>
#include <optional>

class QComboBox;
class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class QLineEdit;
class QSpinBox;
class QGroupBox;
class QDialog;
class QTabWidget;
class QCloseEvent;
class SessionCatalogDialog;
class PasteDialog;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void refreshPorts();
    void connectOrDisconnect();
    void sendSerialHexPayload();
    void sendSerialTextPayload();
    void openPasteDialog();
    void togglePayloadLog(bool enabled);
    void updateCounters();
    void updateConnectionSummary();
    void initializeCatalog();
    void initializeWorkspaceState();
    void restoreNextWorkspaceTab();
    bool workspaceStatePersistenceAllowed() const;
    void noteWorkspaceStateUserChange();
    void startWorkspaceStateAutoSaveIfAllowed();
    void scheduleWorkspaceStateSave();
    bool saveWorkspaceState(bool reportFailure, bool forceFailureReport = false);
    void rebuildProfileList(const QString &selectId);
    void onProfileSelectionChanged(int index);
    void applySelectedProfile();
    void applyProfileToForm(const SessionProfile &profile);
    SessionProfile profileFromForm() const;
    const SessionProfile *selectedProfile() const;
    const SessionProfile *profileById(const QString &id) const;
    void markProfileDirty();
    bool saveSelectedProfile();
    void openProfileManager();
    void handleCatalogChanged(const QString &selectedProfileId);
    bool finishDirtySelectionChange();
    bool hasBusySession() const;
    QString describeProfile(const SessionProfile &profile) const;
    void openSftpBrowser();
    void openLocalForwardDialog();
    void updateLocalForwardButton();
    void beginAsyncClose();
    WorkspaceTab *createWorkspaceTab(const SessionProfile &profile);
    void setCurrentWorkspaceTab(int index);
    void closeWorkspaceTab(int index);
    bool closeWorkspaceTabById(const QString &tabId);
    bool setWorkspaceTabColor(const QString &tabId, const QString &colorId);
    bool resetWorkspaceTabColor(const QString &tabId);
    void applyWorkspaceTabColor(const QString &tabId);
    QVector<WorkspaceTabCloseEntry> workspaceCloseEntries() const;
    void drainWorkspaceTabs();
    void handleWorkspaceState(WorkspaceTab *tab, ByteSession *session, const QString &state);
    void handleWorkspaceRetired(WorkspaceTab *tab);
    void refreshSessionTree();
    void beginWorkspaceClose();
    void maybeFinishWorkspaceClose();
    bool workspaceProfileInUse(const QString &profileId) const;

    ByteSession *m_activeSession = nullptr;
    QComboBox *m_transport = nullptr;
    QComboBox *m_profiles = nullptr;
    QGroupBox *m_serialConfig = nullptr;
    QGroupBox *m_tcpConfig = nullptr;
    QGroupBox *m_sshConfig = nullptr;
    QGroupBox *m_localShellConfig = nullptr;
    QComboBox *m_localShell = nullptr;
    QLineEdit *m_localWorkingDirectory = nullptr;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_serialHexInput = nullptr;
    QPushButton *m_serialHexSend = nullptr;
    QWidget *m_serialHexControls = nullptr;
    QWidget *m_serialTextControls = nullptr;
    QLineEdit *m_serialTextInput = nullptr;
    QComboBox *m_serialTextLineEnding = nullptr;
    QPushButton *m_serialTextSend = nullptr;
    QSpinBox *m_tcpPort = nullptr;
    QLineEdit *m_sshUsername = nullptr;
    QComboBox *m_sshAuthMode = nullptr;
    QLineEdit *m_sshKeyPath = nullptr;
    QPushButton *m_sshBrowseKey = nullptr;
    QComboBox *m_port = nullptr;
    QComboBox *m_baud = nullptr;
    QComboBox *m_dataBits = nullptr;
    QComboBox *m_parity = nullptr;
    QComboBox *m_stopBits = nullptr;
    QComboBox *m_flowControl = nullptr;
    QSpinBox *m_autoSaveIntervalMinutes = nullptr;
    QCheckBox *m_payloadLog = nullptr;
    QCheckBox *m_middleClickPaste = nullptr;
    QCheckBox *m_rightClickPaste = nullptr;
    QCheckBox *m_autoScroll = nullptr;
    QComboBox *m_terminalColorScheme = nullptr;
    QCheckBox *m_serialRxHexView = nullptr;
    TerminalWidget *m_terminal = nullptr;
    QTabWidget *m_terminalTabs = nullptr;
    WorkspaceTabCloseController *m_closeRightTabsController = nullptr;
    SessionTreeWidget *m_sessionTree = nullptr;
    SessionTreeOpenController *m_sessionTreeOpenController = nullptr;
    QPushButton *m_paste = nullptr;
    QPushButton *m_connect = nullptr;
    QPushButton *m_cancel = nullptr;
    QPushButton *m_sftpButton = nullptr;
    QPushButton *m_forwardButton = nullptr;
    QPushButton *m_clear = nullptr;
    QPushButton *m_manageProfiles = nullptr;
    QPushButton *m_saveProfile = nullptr;
    QLabel *m_connectionSummary = nullptr;
    QLabel *m_counters = nullptr;
    QTimer *m_rxDrainTimer = nullptr;
    QTimer *m_portPollTimer = nullptr;
    QPointer<SessionCatalogDialog> m_catalogDialog;
    QMap<QString, QString> m_knownPorts;
    SessionCatalogStore m_catalog;
    WorkspaceStateStore m_workspaceStateStore;
    TerminalColorSchemeController m_terminalColorSchemes;
    SessionTabColorController m_sessionTabColors;
    QVector<SessionProfile> m_restoreProfiles;
    QString m_restoreSelectedTabId;
    int m_restoreNextIndex = 0;
    int m_restoreSkippedProfiles = 0;
    int m_restoreSelectedIndex = -1;
    bool m_workspaceStateReady = false;
    bool m_restoringWorkspace = false;
    WorkspaceStateWriteCoordinator m_workspaceStateWriteCoordinator;
    bool m_restoreCreatingTab = false;
    bool m_middleClickPasteEnabled = false;
    bool m_rightClickPasteEnabled = false;
    bool m_restoreSelectionChangedByUser = false;
    bool m_workspaceStateFlushedForClose = false;
    bool m_workspaceStateSaveErrorNotified = false;
    QTimer *m_workspaceAutoSaveTimer = nullptr;
    QTimer *m_workspaceStateSaveTimer = nullptr;
    QString m_selectedProfileId;
    QString m_activeProfileId;
    std::optional<SessionProfile> m_activeProfileSnapshot;
    bool m_portCatalogInitialized = false;
    bool m_catalogReady = false;
    bool m_loadingProfile = false;
    bool m_profileDirty = false;
    bool m_legacyNetworkAvailable = false;
    QString m_legacySerialFallbackNotice;
    QString m_sessionState = QStringLiteral("Disconnected");
    QPointer<QDialog> m_closeProgress;
    QLabel *m_closeProgressText = nullptr;
    bool m_closeRequested = false;
    bool m_closeCommitted = false;
    QVector<WorkspaceTab *> m_workspaceTabs;
    std::shared_ptr<SessionWorkspacePolicy::PausedFrameBudget> m_pausedFrameBudget
        = std::make_shared<SessionWorkspacePolicy::PausedFrameBudget>();
    WorkspaceTab *m_currentWorkspaceTab = nullptr;
    int m_rxRoundRobinStart = 0;
    bool m_workspaceCloseStarted = false;
    SftpWorkspaceBindings m_sftpBindings;
};
