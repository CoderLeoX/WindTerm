#pragma once

#include "SessionProfile.h"

#include <QByteArray>
#include <QLockFile>
#include <QString>
#include <memory>

class SessionCatalogStore final
{
public:
    static constexpr qsizetype MaxCatalogBytes = 1024 * 1024;
    static constexpr int MaxProfiles = 100;

    SessionCatalogStore() = default;
    ~SessionCatalogStore() = default;
    SessionCatalogStore(const SessionCatalogStore &) = delete;
    SessionCatalogStore &operator=(const SessionCatalogStore &) = delete;

    bool open(const QString &directoryPath, QString *error);
    void close();
    bool commit(const SessionCatalogData &candidate, QString *error);
    bool isWritable() const { return m_writable; }
    bool hasCatalogFile() const { return m_hasFile; }
    bool isOpen() const { return m_open; }
    const SessionCatalogData &data() const { return m_data; }
    QString directoryPath() const { return m_directoryPath; }

    static QByteArray encode(const SessionCatalogData &catalog, QString *error);
    static bool decode(const QByteArray &bytes, SessionCatalogData *catalog, QString *error,
                       int *schemaVersion = nullptr);

private:
    bool securePath(const QString &path, bool directory, QString *error) const;

    QString m_directoryPath;
    QString m_catalogPath;
    std::unique_ptr<QLockFile> m_lock;
    SessionCatalogData m_data;
    bool m_open = false;
    bool m_writable = false;
    bool m_hasFile = false;
};
