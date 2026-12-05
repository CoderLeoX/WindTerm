#pragma once

#include <QByteArray>
#include <QMutex>
#include <QQueue>
#include <QString>
#include <QThread>
#include <QWaitCondition>

class PayloadLogWorker final : public QThread
{
    Q_OBJECT

public:
    explicit PayloadLogWorker(QObject *parent = nullptr);
    ~PayloadLogWorker() override;

    bool openLog(const QString &path);
    bool appendRecord(const QByteArray &row);
    void closeLog();
    void stopAsync();

signals:
    void logStateChanged(bool open, const QString &message);
    void writeFailed(const QString &message);

protected:
    void run() override;

private:
    struct Item {
        enum class Kind { Open, Record, Close } kind;
        QString path;
        QByteArray row;
    };

    bool enqueue(const Item &item, qsizetype byteCost);

    QMutex m_mutex;
    QWaitCondition m_ready;
    QQueue<Item> m_queue;
    qsizetype m_queuedBytes = 0;
    bool m_stopping = false;
    static constexpr qsizetype MaxQueuedBytes = 2 * 1024 * 1024;
    static constexpr qsizetype MaxQueueItems = 2048;
};
