#include "PayloadLogWorker.h"

#include <QFile>
#include <QMutexLocker>

PayloadLogWorker::PayloadLogWorker(QObject *parent)
    : QThread(parent)
{
    start();
}

PayloadLogWorker::~PayloadLogWorker()
{
    {
        QMutexLocker lock(&m_mutex);
        m_stopping = true;
        m_ready.wakeAll();
    }
    wait();
}

bool PayloadLogWorker::enqueue(const Item &item, qsizetype byteCost)
{
    QMutexLocker lock(&m_mutex);
    if (m_stopping)
        return false;
    if (item.kind == Item::Kind::Record
        && (m_queue.size() >= MaxQueueItems || m_queuedBytes + byteCost > MaxQueuedBytes))
        return false;
    if (item.kind == Item::Kind::Open) {
        int pendingOpens = 0;
        for (const Item &queued : m_queue)
            pendingOpens += queued.kind == Item::Kind::Open;
        if (pendingOpens >= 16)
            return false;
    }
    m_queue.enqueue(item);
    m_queuedBytes += byteCost;
    m_ready.wakeOne();
    return true;
}

bool PayloadLogWorker::openLog(const QString &path)
{
    if (!isRunning()) {
        {
            QMutexLocker lock(&m_mutex);
            m_stopping = false;
        }
        start();
    }
    Item item;
    item.kind = Item::Kind::Open;
    item.path = path;
    return enqueue(item, 0);
}

bool PayloadLogWorker::appendRecord(const QByteArray &row)
{
    Item item;
    item.kind = Item::Kind::Record;
    item.row = row;
    return enqueue(item, row.size());
}

void PayloadLogWorker::closeLog()
{
    Item item;
    item.kind = Item::Kind::Close;
    QMutexLocker lock(&m_mutex);
    if (m_stopping)
        return;
    if (!m_queue.isEmpty() && m_queue.back().kind == Item::Kind::Close)
        return;
    // Control items have a reserved path and do not consume the bounded record budget.
    m_queue.enqueue(item);
    m_ready.wakeOne();
}

void PayloadLogWorker::stopAsync()
{
    QMutexLocker lock(&m_mutex);
    m_stopping = true;
    m_ready.wakeAll();
}

void PayloadLogWorker::run()
{
    QFile file;
    bool fileFailed = false;
    for (;;) {
        Item item;
        {
            QMutexLocker lock(&m_mutex);
            while (m_queue.isEmpty() && !m_stopping)
                m_ready.wait(&m_mutex);
            if (m_queue.isEmpty() && m_stopping)
                break;
            item = m_queue.dequeue();
            m_queuedBytes -= item.row.size();
        }

        if (item.kind == Item::Kind::Open) {
            if (file.isOpen())
                file.close();
            file.setFileName(item.path);
            const bool ok = file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
            fileFailed = !ok;
            emit logStateChanged(ok, ok ? QString() : file.errorString());
            if (!ok)
                emit writeFailed(QStringLiteral("Could not open payload log: %1").arg(file.errorString()));
        } else if (item.kind == Item::Kind::Close) {
            if (file.isOpen())
                file.close();
            fileFailed = false;
            emit logStateChanged(false, QString());
        } else if (!file.isOpen()) {
            if (!fileFailed) {
                fileFailed = true;
                emit writeFailed(QStringLiteral("Payload log is not open; queued record was discarded."));
            }
        } else {
            qsizetype offset = 0;
            while (offset < item.row.size()) {
                const qint64 written = file.write(item.row.constData() + offset, item.row.size() - offset);
                if (written <= 0) {
                    const QString message = file.errorString();
                    file.close();
                    fileFailed = true;
                    emit logStateChanged(false, message);
                    emit writeFailed(QStringLiteral("Payload log write failed: %1").arg(message));
                    break;
                }
                offset += written;
            }
        }
    }
    if (file.isOpen())
        file.close();
}
