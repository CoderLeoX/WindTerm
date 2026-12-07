#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

struct WorkspaceTabCloseEntry
{
    QString instanceId;
    QString profileId;
    bool closing = false;
    bool retired = false;
};

// Captures stable tab instance IDs at invocation time and advances only after
// the current target reports retirement. MainWindow supplies the real async
// close request callback.
class WorkspaceTabCloseController final : public QObject
{
    Q_OBJECT
public:
    using CloseRequest = std::function<bool(const QString &instanceId)>;

    explicit WorkspaceTabCloseController(QObject *parent = nullptr);

    bool isBusy() const { return m_busy; }
    QString waitingForRetirement() const { return m_waitingId; }

    // Returns true when a non-empty batch was accepted. An active close wave,
    // invalid anchor, or empty right-hand side does not start a batch.
    bool closeToRight(const QString &anchorInstanceId,
                      const QVector<WorkspaceTabCloseEntry> &tabs,
                      bool closeWaveActive,
                      CloseRequest request);
    void tabRetired(const QString &instanceId);
    void cancelPending();

signals:
    void batchFinished();

private:
    void dispatchNext();

    QVector<QString> m_pendingIds;
    QString m_waitingId;
    CloseRequest m_request;
    bool m_busy = false;
    bool m_cancelPending = false;
};
