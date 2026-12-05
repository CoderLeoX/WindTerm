#include "SessionCatalogStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <vector>
#endif

namespace {

bool setAndVerifyCatalogAcl(const QString &path, bool directory)
{
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD tokenBytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &tokenBytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || tokenBytes == 0) {
        CloseHandle(token);
        return false;
    }
    std::vector<BYTE> tokenBuffer(tokenBytes);
    const bool tokenRead = GetTokenInformation(token, TokenUser, tokenBuffer.data(),
                                               tokenBytes, &tokenBytes) != 0;
    CloseHandle(token);
    if (!tokenRead)
        return false;
    const PSID userSid = reinterpret_cast<TOKEN_USER *>(tokenBuffer.data())->User.Sid;

    EXPLICIT_ACCESSW entry{};
    entry.grfAccessPermissions = FILE_ALL_ACCESS;
    entry.grfAccessMode = SET_ACCESS;
    entry.grfInheritance = directory ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_USER;
    entry.Trustee.ptstrName = static_cast<LPWSTR>(userSid);
    PACL acl = nullptr;
    if (SetEntriesInAclW(1, &entry, nullptr, &acl) != ERROR_SUCCESS)
        return false;
    auto *nativePath = const_cast<LPWSTR>(reinterpret_cast<LPCWSTR>(path.utf16()));
    const DWORD setResult = SetNamedSecurityInfoW(nativePath, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        userSid, nullptr, acl, nullptr);
    LocalFree(acl);
    if (setResult != ERROR_SUCCESS)
        return false;

    PSID ownerSid = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(nativePath, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &ownerSid, nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS || !descriptor) {
        if (descriptor) LocalFree(descriptor);
        return false;
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL actualAcl = nullptr;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    bool valid = GetSecurityDescriptorDacl(descriptor, &present, &actualAcl, &defaulted)
        && GetSecurityDescriptorControl(descriptor, &control, &revision)
        && present && actualAcl && !defaulted && revision == SECURITY_DESCRIPTOR_REVISION
        && (control & SE_DACL_PROTECTED) && ownerSid && EqualSid(ownerSid, userSid)
        && actualAcl->AceCount == 1;
    if (valid) {
        void *acePointer = nullptr;
        valid = GetAce(actualAcl, 0, &acePointer) != 0;
        if (valid) {
            const auto *header = static_cast<ACE_HEADER *>(acePointer);
            valid = header->AceType == ACCESS_ALLOWED_ACE_TYPE;
            if (valid) {
                const auto *allow = static_cast<ACCESS_ALLOWED_ACE *>(acePointer);
                const PSID aceSid = const_cast<DWORD *>(&allow->SidStart);
                const BYTE expectedFlags = directory
                    ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : NO_INHERITANCE;
                valid = EqualSid(aceSid, userSid) && allow->Mask == FILE_ALL_ACCESS
                    && header->AceFlags == expectedFlags;
            }
        }
    }
    LocalFree(descriptor);
    return valid;
#else
    const QFileDevice::Permissions expected = directory
        ? (QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)
        : (QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (!QFile::setPermissions(path, expected))
        return false;
    const QFileDevice::Permissions actual = QFileInfo(path).permissions();
    const QFileDevice::Permissions ownerBits = QFileDevice::ReadOwner | QFileDevice::WriteOwner
        | (directory ? QFileDevice::ExeOwner : QFileDevice::Permissions{});
    const QFileDevice::Permissions otherBits = QFileDevice::ReadGroup | QFileDevice::WriteGroup
        | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    return (actual & ownerBits) == ownerBits && !(actual & otherBits);
#endif
}

bool objectHasOnly(const QJsonObject &object, const QStringList &keys, QString *error)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!keys.contains(it.key())) {
            if (error) *error = QStringLiteral("Unknown catalog field: %1").arg(it.key());
            return false;
        }
    }
    return true;
}

} // namespace

bool SessionCatalogStore::open(const QString &directoryPath, QString *error)
{
    if (m_open) {
        if (error) *error = QStringLiteral("Catalog store is already open.");
        return false;
    }
    m_directoryPath = QDir::cleanPath(directoryPath);
    m_catalogPath = QDir(m_directoryPath).filePath(QStringLiteral("profiles.json"));
    if (!QDir().mkpath(m_directoryPath) || QFileInfo(m_directoryPath).isSymLink()
        || !securePath(m_directoryPath, true, error)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Could not create a private catalog directory.");
        return false;
    }

    m_lock = std::make_unique<QLockFile>(QDir(m_directoryPath).filePath(QStringLiteral("catalog.lock")));
    m_lock->setStaleLockTime(30000);
    m_writable = m_lock->tryLock(0);
    QFileInfo catalogInfo(m_catalogPath);
    if (!catalogInfo.exists()) {
        if (!m_writable) {
            if (error) *error = QStringLiteral("Another application instance owns the profile catalog; no catalog is available to open read-only.");
            m_lock.reset();
            return false;
        }
        m_open = true;
        return true;
    }
    if (!catalogInfo.isFile() || catalogInfo.isSymLink() || catalogInfo.size() < 0
        || catalogInfo.size() > MaxCatalogBytes || !securePath(m_catalogPath, false, error)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Catalog file is not a regular private file or exceeds the 1 MiB limit.");
        return false;
    }
    QFile file(m_catalogPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not read the profile catalog: %1").arg(file.errorString());
        return false;
    }
    const QByteArray bytes = file.read(MaxCatalogBytes + 1);
    const QFileDevice::FileError readError = file.error();
    const QString readErrorText = file.errorString();
    file.close();
    int schemaVersion = 0;
    if (readError != QFileDevice::NoError) {
        if (error) *error = QStringLiteral("Could not read the profile catalog: %1").arg(readErrorText);
        return false;
    }
    if (bytes.size() > MaxCatalogBytes) {
        if (error) *error = QStringLiteral("Catalog file exceeds the 1 MiB limit.");
        return false;
    }
    if (!decode(bytes, &m_data, error, &schemaVersion))
        return false;
    m_hasFile = true;
    m_open = true;
    if (schemaVersion == 1) {
        const QString backupPath = m_catalogPath + QStringLiteral(".v1.bak");
        QFile backup(backupPath);
        if (backup.exists()) {
            const QFileInfo backupInfo(backupPath);
            if (!backupInfo.isFile() || backupInfo.isSymLink()) {
                if (error) *error = QStringLiteral("Existing catalog migration backup is not a regular file; migration was stopped.");
                close();
                return false;
            }
            if (!securePath(backupPath, false, error)) {
                close();
                return false;
            }
            if (!backup.open(QIODevice::ReadOnly)) {
                if (error) *error = QStringLiteral("Could not read the existing catalog migration backup: %1")
                    .arg(backup.errorString());
                close();
                return false;
            }
            if (backup.read(MaxCatalogBytes + 1) != bytes) {
                if (error) *error = QStringLiteral("Existing catalog migration backup does not match the original bytes; migration was stopped.");
                close();
                return false;
            }
        } else {
            QSaveFile backupFile(backupPath);
            backupFile.setDirectWriteFallback(false);
            if (!backupFile.open(QIODevice::WriteOnly)
#ifndef Q_OS_WIN
                || !backupFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
#endif
                || backupFile.write(bytes) != bytes.size() || !backupFile.commit()
                || !securePath(backupPath, false, error)) {
                if (error && error->isEmpty())
                    *error = QStringLiteral("Could not create and verify the byte-preserving catalog migration backup.");
                close();
                return false;
            }
            QFile verify(backupPath);
            if (!verify.open(QIODevice::ReadOnly) || verify.read(MaxCatalogBytes + 1) != bytes) {
                if (error) *error = QStringLiteral("Catalog migration backup verification failed; original catalog was retained.");
                close();
                return false;
            }
        }
        const SessionCatalogData original = m_data;
        if (!commit(original, error)) {
            close();
            return false;
        }
    }
    return true;
}

void SessionCatalogStore::close()
{
    m_lock.reset();
    m_open = false;
    m_writable = false;
}

bool SessionCatalogStore::commit(const SessionCatalogData &candidate, QString *error)
{
    if (!m_open || !m_writable) {
        if (error) *error = QStringLiteral("Profile catalog is read-only or unavailable.");
        return false;
    }
    const QByteArray bytes = encode(candidate, error);
    if (bytes.isEmpty() || bytes.size() > MaxCatalogBytes) {
        if (error && error->isEmpty()) *error = QStringLiteral("Encoded catalog exceeds the 1 MiB limit.");
        return false;
    }
    QSaveFile file(m_catalogPath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("Could not open the profile catalog for atomic replacement: %1").arg(file.errorString());
        return false;
    }
#ifndef Q_OS_WIN
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        if (error) *error = QStringLiteral("Could not restrict the temporary profile file to the current user.");
        return false;
    }
#endif
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = QStringLiteral("Could not commit the profile catalog atomically: %1").arg(file.errorString());
        return false;
    }
    if (!securePath(m_catalogPath, false, error)) {
        // The atomic rename already happened. Freeze writes so a retry cannot
        // append a second copy of the same logical operation.
        m_data = candidate;
        m_hasFile = true;
        m_writable = false;
        m_open = false;
        return false;
    }
    m_data = candidate;
    m_hasFile = true;
    return true;
}

QByteArray SessionCatalogStore::encode(const SessionCatalogData &catalog, QString *error)
{
    if (!validateSessionCatalog(catalog, error))
        return {};
    QJsonArray profiles;
    for (const SessionProfile &profile : catalog.profiles)
        profiles.append(sessionProfileToJson(profile));
    QJsonArray imported;
    for (const QString &transport : catalog.legacyImportedTransports)
        imported.append(transport);
    QJsonObject root{{QStringLiteral("schemaVersion"), 2},
                     {QStringLiteral("selectedProfileId"), catalog.selectedProfileId.isEmpty()
                          ? QJsonValue(QJsonValue::Null) : QJsonValue(catalog.selectedProfileId)},
                     {QStringLiteral("legacyNetworkImportPending"), catalog.legacyNetworkImportPending},
                     {QStringLiteral("legacyImportedTransports"), imported},
                     {QStringLiteral("profiles"), profiles}};
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (bytes.size() > MaxCatalogBytes && error)
        *error = QStringLiteral("Encoded catalog exceeds the 1 MiB limit.");
    return bytes.size() <= MaxCatalogBytes ? bytes : QByteArray();
}

bool SessionCatalogStore::decode(const QByteArray &bytes, SessionCatalogData *catalog, QString *error,
                                 int *schemaVersion)
{
    if (bytes.isEmpty() || bytes.size() > MaxCatalogBytes) {
        if (error) *error = QStringLiteral("Catalog must contain 1–1048576 bytes.");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Catalog JSON is malformed: %1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject root = document.object();
    if (!objectHasOnly(root, {QStringLiteral("schemaVersion"), QStringLiteral("selectedProfileId"),
                             QStringLiteral("legacyNetworkImportPending"),
                             QStringLiteral("legacyImportedTransports"), QStringLiteral("profiles")}, error))
        return false;
    const int version = root.value(QStringLiteral("schemaVersion")).toInt(-1);
    if (version != 1 && version != 2) {
        if (error) *error = QStringLiteral("Catalog schema is unsupported; the original file was retained.");
        return false;
    }
    const QJsonValue profileArray = root.value(QStringLiteral("profiles"));
    const QJsonValue pendingValue = root.value(QStringLiteral("legacyNetworkImportPending"));
    const QJsonValue importedValue = root.value(QStringLiteral("legacyImportedTransports"));
    if (!profileArray.isArray() || profileArray.toArray().size() > MaxProfiles
        || !pendingValue.isBool() || !importedValue.isArray()) {
        if (error) *error = QStringLiteral("Catalog root has invalid field types or exceeds the profile limit.");
        return false;
    }

    SessionCatalogData decoded;
    decoded.legacyNetworkImportPending = pendingValue.toBool();
    const QJsonValue selected = root.value(QStringLiteral("selectedProfileId"));
    if (selected.isString())
        decoded.selectedProfileId = selected.toString();
    else if (!selected.isUndefined() && !selected.isNull()) {
        if (error) *error = QStringLiteral("selectedProfileId must be a UUID string or null.");
        return false;
    }
    for (const QJsonValue &value : importedValue.toArray()) {
        if (!value.isString()) {
            if (error) *error = QStringLiteral("Legacy import list contains a non-string value.");
            return false;
        }
        decoded.legacyImportedTransports.append(value.toString());
    }
    for (const QJsonValue &value : profileArray.toArray()) {
        if (!value.isObject()) {
            if (error) *error = QStringLiteral("Catalog profile entry must be an object.");
            return false;
        }
        SessionProfile profile;
        if (!sessionProfileFromJson(value.toObject(), &profile, error))
            return false;
        if (version == 1 && profile.transport == SessionTransport::LocalShell) {
            if (error) *error = QStringLiteral("Schema v1 cannot contain Local Shell profiles.");
            return false;
        }
        decoded.profiles.append(profile);
    }
    QSet<QString> ids;
    for (const SessionProfile &profile : decoded.profiles)
        ids.insert(profile.id);
    if (!decoded.selectedProfileId.isEmpty() && !ids.contains(decoded.selectedProfileId))
        decoded.selectedProfileId.clear();
    if (!validateSessionCatalog(decoded, error))
        return false;
    *catalog = decoded;
    if (schemaVersion)
        *schemaVersion = version;
    return true;
}

bool SessionCatalogStore::securePath(const QString &path, bool directory, QString *error) const
{
    if (!setAndVerifyCatalogAcl(path, directory)) {
        if (error) *error = QStringLiteral("Could not set and verify user-only permissions for the profile catalog path.");
        return false;
    }
    return true;
}
