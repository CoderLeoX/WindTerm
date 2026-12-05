#include "SftpWorker.h"
#include "SftpTransferPaths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#endif

namespace {
bool hasPosixRename(sftp_session sftp)
{
    if (!sftp || sftp_server_version(sftp) != 3)
        return false;
    for (unsigned int i = 0; i < sftp_extensions_get_count(sftp); ++i) {
        const char *name = sftp_extensions_get_name(sftp, i);
        const char *version = sftp_extensions_get_data(sftp, i);
        if (name && version && std::strcmp(name, "posix-rename@openssh.com") == 0
            && std::strcmp(version, "1") == 0)
            return true;
    }
    return false;
}

void eraseBytes(QByteArray *bytes)
{
    if (!bytes || bytes->isEmpty())
        return;
    bytes->detach();
    volatile char *p = bytes->data();
    for (qsizetype i = 0; i < bytes->size(); ++i)
        p[i] = '\0';
    bytes->clear();
    bytes->squeeze();
}

QString sshError(ssh_session session)
{
    const char *detail = session ? ssh_get_error(session) : nullptr;
    return detail ? QString::fromUtf8(detail) : QStringLiteral("unknown libssh error");
}

#ifdef Q_OS_WIN
bool setAndVerifyCurrentUserAcl(const QString &path, bool directory)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) {
        CloseHandle(token);
        return false;
    }
    std::vector<BYTE> tokenData(bytes);
    const bool read = GetTokenInformation(token, TokenUser, tokenData.data(), bytes, &bytes) != 0;
    CloseHandle(token);
    if (!read)
        return false;
    const PSID sid = reinterpret_cast<TOKEN_USER *>(tokenData.data())->User.Sid;
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = FILE_ALL_ACCESS;
    access.grfAccessMode = SET_ACCESS;
    access.grfInheritance = directory ? CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE : NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = static_cast<LPWSTR>(sid);
    PACL newDacl = nullptr;
    if (SetEntriesInAclW(1, &access, nullptr, &newDacl) != ERROR_SUCCESS)
        return false;
    const auto *nativePath = reinterpret_cast<LPCWSTR>(path.utf16());
    const DWORD set = SetNamedSecurityInfoW(const_cast<LPWSTR>(nativePath), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        sid, nullptr, newDacl, nullptr);
    LocalFree(newDacl);
    if (set != ERROR_SUCCESS)
        return false;
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD get = GetNamedSecurityInfoW(const_cast<LPWSTR>(nativePath), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, nullptr, nullptr, nullptr, &descriptor);
    if (get != ERROR_SUCCESS || !descriptor) {
        if (descriptor) LocalFree(descriptor);
        return false;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    const BOOL gotDacl = GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted);
    const BOOL gotControl = GetSecurityDescriptorControl(descriptor, &control, &revision);
    bool valid = gotDacl && gotControl && present && dacl && !defaulted
        && revision == SECURITY_DESCRIPTOR_REVISION && (control & SE_DACL_PROTECTED)
        && owner && EqualSid(owner, sid) && dacl->AceCount == 1;
    if (valid) {
        void *ace = nullptr;
        valid = GetAce(dacl, 0, &ace) != 0;
        if (valid) {
            const auto *header = static_cast<ACE_HEADER *>(ace);
            valid = header->AceType == ACCESS_ALLOWED_ACE_TYPE;
            if (valid) {
                const auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
                const BYTE flags = directory ? CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE : NO_INHERITANCE;
                valid = EqualSid(const_cast<DWORD *>(&allowed->SidStart), sid)
                    && allowed->Mask == FILE_ALL_ACCESS && header->AceFlags == flags;
            }
        }
    }
    LocalFree(descriptor);
    return valid;
}
#endif

void freeLocalDirectory(sftp_dir *dir)
{
    if (!dir || !*dir)
        return;
    std::free((*dir)->name);
    if ((*dir)->handle) ssh_string_free((*dir)->handle);
    if ((*dir)->buffer) ssh_buffer_free((*dir)->buffer);
    std::free(*dir);
    *dir = nullptr;
}
}

void SftpWorker::markCancelled(quint64 requestId, quint64 operationId)
{
    if (operationId) {
        m_cancelledOperationId.store(operationId, std::memory_order_release);
    } else {
        m_cancelledRequestId.store(requestId, std::memory_order_release);
    }
}

void SftpWorker::initialize()
{
    Q_ASSERT(QThread::currentThread() == thread());
    // The long-lived SSH worker owns libssh's process-wide init/finalize lifetime.
    // This linked function is also a runtime guard that the required source patch was built.
    m_initialized = sftp_packet_size_limit() == 8u * 1024u * 1024u;
    m_timer = new QTimer(this);
    m_timer->setInterval(10);
    connect(m_timer, &QTimer::timeout, this, &SftpWorker::processPending);
    m_timer->start();
}

void SftpWorker::connectToHost(quint64 requestId, const QString &host, quint16 port,
                               const QString &username, bool usePrivateKey,
                               const QString &privateKeyPath, const QString &knownHostsPath)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_shuttingDown || requestId < m_requestId)
        return;
    clearHandles(false);
    m_requestId = requestId;
    m_operationId = 0;
    m_host = host.trimmed();
    m_username = username.trimmed();
    m_privateKeyPath = usePrivateKey ? privateKeyPath.trimmed() : QString();
    m_knownHostsPath = knownHostsPath;
    if (!m_initialized) {
        failConnection(QStringLiteral("The shared libssh runtime lacks the required SFTP support or 8 MiB packet-limit patch."), false);
        return;
    }
    QString storageError;
    if (!prepareKnownHosts(m_knownHostsPath, &storageError)) {
        failConnection(storageError, false);
        return;
    }
    m_session = ssh_new();
    if (!m_session) {
        failConnection(QStringLiteral("Could not allocate the independent SFTP SSH session."), false);
        return;
    }
    const QByteArray hostBytes = m_host.toUtf8();
    const QByteArray userBytes = m_username.toUtf8();
    const QByteArray knownHostsBytes = QFile::encodeName(m_knownHostsPath);
    const int portValue = port;
    const int verbosity = SSH_LOG_NOLOG;
    const bool processConfig = false;
    const long idleTimeoutSeconds = IdleReadTimeoutSeconds;
    if (ssh_options_set(m_session, SSH_OPTIONS_HOST, hostBytes.constData()) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_PORT, &portValue) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_USER, userBytes.constData()) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_KNOWNHOSTS, knownHostsBytes.constData()) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_PROCESS_CONFIG, &processConfig) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity) != SSH_OK
        || ssh_options_set(m_session, SSH_OPTIONS_TIMEOUT, &idleTimeoutSeconds) != SSH_OK) {
        failConnection(QStringLiteral("Could not configure the separate SFTP SSH session: %1").arg(sshError(m_session)), false);
        return;
    }
    m_port = port;
    m_connectDeadline.start();
    m_phase = Phase::Connecting;
    ssh_set_blocking(m_session, 0);
    setState(QStringLiteral("Opening"));
    setProgress(QStringLiteral("Opening a separate SSH connection for SFTP…"));
}

void SftpWorker::answerHostKey(quint64 requestId, int decision)
{
    if (!requestStillActive(requestId) || m_phase != Phase::WaitingForHostKey)
        return;
    if (decision == 0) {
        beginAuthentication();
        return;
    }
    if (decision != 1) {
        failConnection(QStringLiteral("The SFTP host key was rejected. No credentials were sent."), false);
        return;
    }
    if (ssh_session_update_known_hosts(m_session) != SSH_OK) {
        failConnection(QStringLiteral("Could not save the host key in the app-specific known-hosts file. No credentials were sent."), false);
        return;
    }
    beginAuthentication();
}

void SftpWorker::provideSecret(quint64 requestId, QByteArray secret)
{
    if (!requestStillActive(requestId) || m_phase != Phase::WaitingForCredentials) {
        eraseBytes(&secret);
        return;
    }
    wipeSecret();
    m_secret = std::move(secret);
    if (m_privateKeyPath.isEmpty()) {
        m_phase = Phase::AuthenticatingPassword;
    } else {
        const QByteArray path = QFile::encodeName(m_privateKeyPath);
        if (ssh_pki_import_privkey_file(path.constData(), m_secret.constData(), nullptr,
                                        nullptr, &m_privateKey) != SSH_OK) {
            wipeSecret();
            failConnection(QStringLiteral("Could not read or decrypt the selected private key."), false);
            return;
        }
        wipeSecret();
        m_phase = Phase::AuthenticatingKey;
    }
    m_connectDeadline.restart();
}

void SftpWorker::listDirectory(quint64 requestId, quint64 operationId, QByteArray path)
{
    if (!requestStillActive(requestId) || m_phase != Phase::Ready)
        return;
    QString reason;
    if (!validRemotePath(path, &reason)) {
        emit operationFinished(requestId, operationId, false, reason);
        return;
    }
    closeHealthyDirectory();
    if (m_phase == Phase::Idle)
        return;
    beginListing(path, operationId);
}

void SftpWorker::loadNextPage(quint64 requestId, quint64 operationId)
{
    if (!requestStillActive(requestId) || operationId != m_operationId
        || !m_listingActive || !m_listingWaitingForNextPage)
        return;
    m_listingWaitingForNextPage = false;
}

void SftpWorker::uploadFile(quint64 requestId, quint64 operationId, QString localPath,
                            QByteArray remotePath)
{
    if (!requestStillActive(requestId) || m_phase != Phase::Ready || m_listingActive
        || m_transferKind != TransferKind::None || operationId == 0)
        return;
    QString reason;
    const qsizetype slash = remotePath.lastIndexOf('/');
    const QByteArray leaf = slash < 0 ? remotePath : remotePath.mid(slash + 1);
    if (!validRemotePath(remotePath, &reason) || !validRemoteLeaf(leaf, &reason)) {
        emit transferFinished(requestId, operationId, false, reason, false);
        return;
    }
    m_operationId = operationId;
    m_transferKind = TransferKind::Upload;
    m_transferLocalPath = std::move(localPath);
    m_transferRemotePath = std::move(remotePath);
    m_transferFinalPath = m_transferRemotePath;
    m_transferReplace = false;
    m_transferAwaitingOverwrite = false;
    m_transferTotal = 0;
    m_transferCompleted = 0;
    m_transferDeadline.start();
    m_progressThrottle.invalidate();

    sftp_attributes target = sftp_lstat(m_sftp, m_transferFinalPath.constData());
    if (target) {
        const bool regularTarget = target->type == SSH_FILEXFER_TYPE_REGULAR;
        sftp_attributes_free(target);
        if (!regularTarget) {
            finishTransfer(false, QStringLiteral("The remote destination exists but is not a regular file; upload was refused."), false, false);
            return;
        }
        if (!hasPosixRename(m_sftp)) {
            finishTransfer(false, QStringLiteral("The remote destination exists, but this server lacks the SFTP v3 POSIX rename extension required for safe overwrite. The old file was left untouched."), false, false);
            return;
        }
        if (!m_transferReplace) {
            m_transferAwaitingOverwrite = true;
            emit overwriteConfirmationRequested(requestId, operationId,
                                                QString::fromUtf8(m_transferFinalPath.toHex(' ')));
            return;
        }
        if (sftp_server_version(m_sftp) != 3 || !hasPosixRename(m_sftp)) {
            finishTransfer(false, QStringLiteral("The server does not support the SFTP v3 POSIX replace extension; the existing remote file was left untouched."), false, false);
            return;
        }
    } else if (ssh_get_error_code(m_session) != SSH_REQUEST_DENIED
               || sftp_get_error(m_sftp) != SSH_FX_NO_SUCH_FILE) {
        const QString message = QStringLiteral("Could not inspect the remote upload target: %1. The SFTP connection was discarded because the response could not be classified as a complete not-found status.").arg(sshError(m_session));
        finishTransfer(false, message, false, true);
        return;
    }
    runUpload();
}

void SftpWorker::downloadFile(quint64 requestId, quint64 operationId, QByteArray remotePath,
                              QString localPath, bool replaceConfirmed)
{
    if (!requestStillActive(requestId) || m_phase != Phase::Ready || m_listingActive
        || m_transferKind != TransferKind::None || operationId == 0)
        return;
    QString reason;
    const qsizetype slash = remotePath.lastIndexOf('/');
    const QByteArray leaf = slash < 0 ? remotePath : remotePath.mid(slash + 1);
    if (!validRemotePath(remotePath, &reason) || !validRemoteLeaf(leaf, &reason)) {
        emit transferFinished(requestId, operationId, false, reason, false);
        return;
    }
    const QFileInfo localInfo(localPath);
    if ((localInfo.exists() || localInfo.isSymLink()) && !replaceConfirmed) {
        emit transferFinished(requestId, operationId, false,
                              QStringLiteral("The local destination exists and requires explicit overwrite confirmation."), false);
        return;
    }
    sftp_attributes attrs = sftp_lstat(m_sftp, remotePath.constData());
    if (!attrs) {
        const bool completeStatus = ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
        const QString message = QStringLiteral("Could not inspect the remote download source: %1%2")
            .arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded because the response may be incomplete."));
        emit transferFinished(requestId, operationId, false, message, false);
        if (!completeStatus)
            failConnection(message, true);
        return;
    }
    if (attrs->type != SSH_FILEXFER_TYPE_REGULAR
        || (attrs->flags & SSH_FILEXFER_ATTR_SIZE) == 0) {
        sftp_attributes_free(attrs);
        emit transferFinished(requestId, operationId, false,
                              QStringLiteral("Download requires a regular remote file with a known size."), false);
        return;
    }
    const quint64 size = attrs->size;
    sftp_attributes_free(attrs);
    if (size > MaxTransferBytes) {
        emit transferFinished(requestId, operationId, false,
                              QStringLiteral("Remote files are limited to 8 GiB."), false);
        return;
    }
    m_operationId = operationId;
    m_transferKind = TransferKind::Download;
    m_transferLocalPath = std::move(localPath);
    m_transferRemotePath = std::move(remotePath);
    m_transferFinalPath.clear();
    m_transferReplace = replaceConfirmed;
    m_transferAwaitingOverwrite = false;
    m_transferTotal = size;
    m_transferCompleted = 0;
    m_transferDeadline.start();
    m_progressThrottle.invalidate();
    runDownload();
}

void SftpWorker::answerOverwrite(quint64 requestId, quint64 operationId, bool replace)
{
    if (!requestStillActive(requestId) || operationId != m_operationId
        || m_transferKind != TransferKind::Upload || !m_transferAwaitingOverwrite)
        return;
    m_transferAwaitingOverwrite = false;
    if (!replace) {
        finishTransfer(false, QStringLiteral("Upload cancelled; the existing remote file was not changed."), false, false);
        return;
    }
    if (sftp_server_version(m_sftp) != 3 || !hasPosixRename(m_sftp)) {
        finishTransfer(false, QStringLiteral("Overwrite is unavailable because the server does not advertise SFTP v3 POSIX rename; the existing remote file was left untouched."), false, false);
        return;
    }
    m_transferReplace = true;
    runUpload();
}

bool SftpWorker::transferCancelled() const
{
    return m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId
        || m_cancelledOperationId.load(std::memory_order_acquire) == m_operationId;
}

bool SftpWorker::transferDeadlineExpired() const
{
    return m_transferDeadline.isValid()
        && m_transferDeadline.elapsed() >= MaxTransferDurationMs;
}

void SftpWorker::emitTransferProgress(bool force)
{
    if (!force && m_progressThrottle.isValid() && m_progressThrottle.elapsed() < 200)
        return;
    m_progressThrottle.restart();
    emit transferProgress(m_requestId, m_operationId, m_transferCompleted, m_transferTotal);
}

bool SftpWorker::validRemoteLeaf(const QByteArray &name, QString *reason) const
{
    if (name.isEmpty() || name.size() > MaxNameBytes || name == "." || name == ".."
        || name.contains('\0') || name.contains('/') || name.contains('\\')) {
        if (reason)
            *reason = QStringLiteral("Remote file names must be 1–4096 raw bytes and cannot contain NUL, '.', '..', or path separators.");
        return false;
    }
    return true;
}

void SftpWorker::runUpload()
{
    QFile local(m_transferLocalPath);
    if (!local.open(QIODevice::ReadOnly)) {
        finishTransfer(false, QStringLiteral("Could not open the local upload source: %1").arg(local.errorString()), false, false);
        return;
    }
    const QFileInfo info(local);
    if (!info.isFile() || info.isSymLink() || local.size() < 0
        || static_cast<quint64>(local.size()) > MaxTransferBytes) {
        finishTransfer(false, QStringLiteral("Upload requires a regular local file no larger than 8 GiB."), false, false);
        return;
    }
    const quint64 expectedSize = static_cast<quint64>(local.size());
    m_transferTotal = expectedSize;
    m_transferCompleted = 0;
    emitTransferProgress(true);
    if (transferCancelled() || transferDeadlineExpired()) {
        finishTransfer(false, transferCancelled() ? QStringLiteral("Upload cancelled before opening the remote temporary file.")
                                                  : QStringLiteral("Upload exceeded its 24-hour total time limit."), false, false);
        return;
    }

    const QByteArray random = QByteArray::number(QRandomGenerator::system()->generate64(), 16)
        + QByteArray::number(QRandomGenerator::system()->generate64(), 16);
    const QByteArray leaf = QByteArray(".client-upload-") + random + QByteArray(".tmp");
    m_transferTemporaryPath = SftpTransferPaths::temporaryPathForTarget(m_transferFinalPath, leaf);
    if (!SftpTransferPaths::isWithinRemotePathLimit(m_transferTemporaryPath)) {
        finishTransfer(false, QStringLiteral("The remote upload directory leaves no room for a bounded temporary name."), false, false);
        return;
    }
    // From this point an unanswered OPEN may have created the remote file even
    // if the reply is lost. Never unlink on an ambiguous open result.
    m_transferTempMayExist = true;
    m_transferFile = sftp_open(m_sftp, m_transferTemporaryPath.constData(),
                               O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (!m_transferFile) {
        const bool completeStatus = ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
        if (completeStatus)
            m_transferTempMayExist = false;
        const QString message = QStringLiteral("Could not create an exclusive remote upload temporary file: %1%2")
            .arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded because the response may be incomplete."));
        finishTransfer(false, message, !completeStatus, !completeStatus);
        return;
    }
    m_transferTempCreated = true;

    QByteArray block(TransferChunkBytes, Qt::Uninitialized);
    while (m_transferCompleted < expectedSize) {
        if (transferCancelled() || transferDeadlineExpired()) {
            finishTransfer(false, transferCancelled() ? QStringLiteral("Upload cancelled after the current SFTP request returned.")
                                                      : QStringLiteral("Upload exceeded its 24-hour total time limit."), true, false);
            return;
        }
        const qint64 want = static_cast<qint64>(qMin<quint64>(TransferChunkBytes,
                                                              expectedSize - m_transferCompleted));
        const qint64 got = local.read(block.data(), want);
        if (got <= 0) {
            finishTransfer(false, got < 0 ? QStringLiteral("Local upload read failed: %1").arg(local.errorString())
                                          : QStringLiteral("The local source shrank while it was being uploaded."), true, false);
            return;
        }
        qint64 offset = 0;
        while (offset < got) {
            if (transferCancelled() || transferDeadlineExpired()) {
                finishTransfer(false, transferCancelled() ? QStringLiteral("Upload cancelled after the current SFTP request returned.")
                                                          : QStringLiteral("Upload exceeded its 24-hour total time limit."), true, false);
                return;
            }
            const ssize_t wrote = sftp_write(m_transferFile, block.constData() + offset,
                                             static_cast<size_t>(got - offset));
            if (wrote <= 0 || wrote > got - offset) {
                const bool completeStatus = ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
                const QString message = QStringLiteral("Remote upload write failed: %1%2")
                    .arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded; remote temporary-file state may be unknown."));
                finishTransfer(false, message, true, !completeStatus);
                return;
            }
            offset += wrote;
            m_transferCompleted += static_cast<quint64>(wrote);
            emitTransferProgress();
        }
    }
    const QByteArray growthProbe = local.read(1);
    if (growthProbe.size() != 0) {
        finishTransfer(false, QStringLiteral("The local source grew while it was being uploaded; the incomplete remote temporary file will be removed if the connection remains healthy."), true, false);
        return;
    }
    if (local.error() != QFileDevice::NoError) {
        finishTransfer(false, QStringLiteral("Local upload source validation failed: %1").arg(local.errorString()), true, false);
        return;
    }
    if (transferCancelled() || transferDeadlineExpired()) {
        finishTransfer(false, transferCancelled() ? QStringLiteral("Upload cancelled before remote publication.")
                                                  : QStringLiteral("Upload exceeded its 24-hour total time limit."), true, false);
        return;
    }
    const int closeResult = sftp_close(m_transferFile);
    m_transferFile = nullptr;
    if (closeResult != SSH_OK) {
        finishTransfer(false, QStringLiteral("Closing the remote upload temporary file failed: %1; the SFTP session was discarded without further cleanup.").arg(sshError(m_session)), true, true);
        return;
    }
    if (transferCancelled() || transferDeadlineExpired()) {
        finishTransfer(false, transferCancelled() ? QStringLiteral("Upload cancelled before remote publication; the previous destination was not replaced.")
                                                  : QStringLiteral("Upload exceeded its 24-hour total time limit before publication."), true, false);
        return;
    }
    const int renameResult = m_transferReplace
        ? sftp_rename_replace(m_sftp, m_transferTemporaryPath.constData(), m_transferFinalPath.constData())
        : sftp_rename_no_replace(m_sftp, m_transferTemporaryPath.constData(), m_transferFinalPath.constData());
    if (renameResult != SSH_OK) {
        const bool completeStatus = ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
        const QString message = completeStatus
            ? QStringLiteral("The server rejected remote publication: %1%2")
                  .arg(sshError(m_session), m_transferReplace
                       ? QString()
                       : QStringLiteral(" The destination may have appeared concurrently; it was not overwritten."))
            : QStringLiteral("Remote publication result is unknown. The final path may already have appeared or replaced its previous contents. Check the remote directory before retrying. Final path bytes (hex): %1; temporary path bytes (hex): %2.")
                  .arg(QString::fromLatin1(m_transferFinalPath.toHex()),
                       QString::fromLatin1(m_transferTemporaryPath.toHex()));
        finishTransfer(false, message, true, !completeStatus);
        return;
    }
    m_transferTempCreated = false;
    m_transferTemporaryPath.clear();
    finishTransfer(true, QStringLiteral("Upload complete. The file became visible when the server accepted the rename."), false, false);
}

void SftpWorker::runDownload()
{
    if (transferCancelled() || transferDeadlineExpired()) {
        finishTransfer(false, transferCancelled() ? QStringLiteral("Download cancelled before opening the local temporary file.")
                                                  : QStringLiteral("Download exceeded its 24-hour total time limit."), false, false);
        return;
    }
    QSaveFile local(m_transferLocalPath);
    local.setDirectWriteFallback(false);
    if (!local.open(QIODevice::WriteOnly)) {
        finishTransfer(false, QStringLiteral("Could not create the atomic local download temporary file: %1").arg(local.errorString()), false, false);
        return;
    }
    m_transferFile = sftp_open(m_sftp, m_transferRemotePath.constData(), O_RDONLY, 0);
    if (!m_transferFile) {
        const bool completeStatus = ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
        finishTransfer(false, QStringLiteral("Could not open the remote download source: %1%2")
                       .arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded because the response may be incomplete.")),
                       false, !completeStatus);
        local.cancelWriting();
        return;
    }
    m_transferCompleted = 0;
    emitTransferProgress(true);
    QByteArray block(TransferChunkBytes, Qt::Uninitialized);
    while (m_transferCompleted < m_transferTotal) {
        if (transferCancelled() || transferDeadlineExpired()) {
            local.cancelWriting();
            finishTransfer(false, transferCancelled() ? QStringLiteral("Download cancelled after the current SFTP request returned; the previous local destination was preserved.")
                                                      : QStringLiteral("Download exceeded its 24-hour total time limit; the previous local destination was preserved."), false, false);
            return;
        }
        const size_t want = static_cast<size_t>(qMin<quint64>(TransferChunkBytes,
                                                              m_transferTotal - m_transferCompleted));
        const ssize_t got = sftp_read(m_transferFile, block.data(), want);
        if (got <= 0 || static_cast<size_t>(got) > want) {
            const bool completeStatus = got == 0 || ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
            local.cancelWriting();
            finishTransfer(false, got == 0
                           ? QStringLiteral("The remote file became shorter than its initial size; the previous local destination was preserved.")
                           : QStringLiteral("Remote download read failed: %1%2").arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded because the response may be incomplete.")),
                           false, !completeStatus);
            return;
        }
        qint64 offset = 0;
        while (offset < got) {
            const qint64 wrote = local.write(block.constData() + offset, got - offset);
            if (wrote <= 0) {
                local.cancelWriting();
                finishTransfer(false, QStringLiteral("Writing the local download temporary file failed: %1").arg(local.errorString()), false, false);
                return;
            }
            offset += wrote;
        }
        m_transferCompleted += static_cast<quint64>(got);
        emitTransferProgress();
    }
    if (transferCancelled() || transferDeadlineExpired()) {
        local.cancelWriting();
        finishTransfer(false, transferCancelled() ? QStringLiteral("Download cancelled before local publication; the previous destination was preserved.")
                                                  : QStringLiteral("Download exceeded its 24-hour total time limit; the previous destination was preserved."), false, false);
        return;
    }
    char probe = 0;
    const ssize_t extra = sftp_read(m_transferFile, &probe, 1);
    if (extra != 0) {
        const bool completeStatus = extra > 0 || ssh_get_error_code(m_session) == SSH_REQUEST_DENIED;
        local.cancelWriting();
        finishTransfer(false, extra > 0
                       ? QStringLiteral("The remote file grew while it was being downloaded; the previous local destination was preserved.")
                       : QStringLiteral("Could not verify remote EOF: %1%2").arg(sshError(m_session), completeStatus ? QString() : QStringLiteral(" The SFTP connection was discarded because the response may be incomplete.")),
                       false, !completeStatus);
        return;
    }
    const int closeResult = sftp_close(m_transferFile);
    m_transferFile = nullptr;
    if (closeResult != SSH_OK) {
        local.cancelWriting();
        finishTransfer(false, QStringLiteral("Closing the remote download source failed: %1; the SFTP session was discarded.").arg(sshError(m_session)), false, true);
        return;
    }
    if (transferCancelled() || transferDeadlineExpired()) {
        local.cancelWriting();
        finishTransfer(false, transferCancelled() ? QStringLiteral("Download cancelled before local publication; the previous destination was preserved.")
                                                  : QStringLiteral("Download exceeded its 24-hour total time limit before local publication."), false, false);
        return;
    }
    const QFileInfo publishTarget(m_transferLocalPath);
    if ((publishTarget.exists() || publishTarget.isSymLink()) && !m_transferReplace) {
        local.cancelWriting();
        finishTransfer(false, QStringLiteral("A local destination appeared during the download; publication was refused and the existing file was preserved."), false, false);
        return;
    }
    if (!local.commit()) {
        finishTransfer(false, QStringLiteral("Could not atomically publish the local download: %1. The previous destination was preserved.").arg(local.errorString()), false, false);
        return;
    }
    finishTransfer(true, QStringLiteral("Download complete. The local file was published atomically after the remote size and EOF checks."), false, false);
}

void SftpWorker::finishTransfer(bool success, const QString &message,
                                bool remoteTemporaryMayRemain, bool brokenConnection)
{
    const quint64 requestId = m_requestId;
    const quint64 operationId = m_operationId;
    bool tempMayRemain = remoteTemporaryMayRemain
        && (m_transferTempCreated || m_transferTempMayExist);
    QString finalMessage = message;
    if (m_transferFile) {
        if (brokenConnection) {
            sftp_file_release_local(m_transferFile);
            m_transferFile = nullptr;
        } else {
            const int closeResult = sftp_close(m_transferFile);
            m_transferFile = nullptr;
            if (closeResult != SSH_OK) {
                brokenConnection = true;
                finalMessage += QStringLiteral(" Remote file CLOSE failed; the separate SFTP session was discarded.");
            }
        }
    }
    if (!success && m_transferTempCreated && !brokenConnection && m_sftp
        && !m_transferTemporaryPath.isEmpty()) {
        if (sftp_unlink(m_sftp, m_transferTemporaryPath.constData()) == SSH_OK) {
            m_transferTempCreated = false;
            m_transferTempMayExist = false;
            tempMayRemain = false;
        } else if (ssh_get_error_code(m_session) != SSH_REQUEST_DENIED) {
            brokenConnection = true;
        }
    }
    if (tempMayRemain) {
        finalMessage += QStringLiteral(" Remote temporary file cleanup could not be confirmed; raw path bytes: ")
            + QString::fromLatin1(m_transferTemporaryPath.toHex());
    }
    m_transferKind = TransferKind::None;
    m_transferAwaitingOverwrite = false;
    m_transferDeadline.invalidate();
    emitTransferProgress(true);
    if (brokenConnection) {
        clearHandles(true);
        m_phase = Phase::Idle;
        setState(QStringLiteral("Error"));
    }
    emit transferFinished(requestId, operationId, success, finalMessage, tempMayRemain);
    if (brokenConnection)
        emit errorOccurred(requestId, finalMessage);
    m_transferTemporaryPath.clear();
    m_transferRemotePath.clear();
    m_transferFinalPath.clear();
    m_transferLocalPath.clear();
    m_transferTempCreated = false;
    m_transferTempMayExist = false;
}

void SftpWorker::cancelOpening(quint64 requestId)
{
    markCancelled(requestId, 0);
}

void SftpWorker::disconnectSession(quint64 requestId)
{
    if (requestId < m_requestId)
        return;
    if (m_listingActive)
        emit operationFinished(m_requestId, m_operationId, false, QStringLiteral("SFTP listing stopped because the connection was closed."));
    m_requestId = requestId;
    m_listingActive = false;
    clearHandles(false);
    m_phase = Phase::Idle;
    setState(QStringLiteral("Disconnected"));
}

void SftpWorker::shutdown()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_shuttingDown = true;
    if (m_timer)
        m_timer->stop();
    m_listingActive = false;
    clearHandles(false);
    m_phase = Phase::Idle;
}

void SftpWorker::processPending()
{
    if (m_shuttingDown || m_phase == Phase::Idle)
        return;
    if (m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId) {
        if (m_transferKind != TransferKind::None) {
            finishTransfer(false, QStringLiteral("SFTP connection close cancelled the transfer before its next operation."),
                           m_transferTempCreated || m_transferTempMayExist, false);
        } else if (m_listingActive) {
            closeHealthyDirectory();
            finishListing(false, QStringLiteral("Listing cancellation requested; the current SFTP call returned and listing stopped."));
        } else {
            clearHandles(false);
            m_phase = Phase::Idle;
            setState(QStringLiteral("Cancelled"));
        }
        return;
    }
    if (m_phase != Phase::Ready && m_phase != Phase::WaitingForHostKey
        && m_phase != Phase::WaitingForCredentials && m_connectDeadline.isValid()
        && m_connectDeadline.elapsed() > ConnectTimeoutMs) {
        failConnection(QStringLiteral("The separate SFTP SSH connection timed out."), true);
        return;
    }
    switch (m_phase) {
    case Phase::Connecting:
    case Phase::AuthenticatingPassword:
    case Phase::AuthenticatingKey:
    case Phase::InitializingSftp:
        processConnection();
        break;
    case Phase::Ready:
        if (m_transferAwaitingOverwrite && transferDeadlineExpired()) {
            finishTransfer(false, QStringLiteral("Transfer expired while waiting for overwrite confirmation."),
                           m_transferTempCreated || m_transferTempMayExist, false);
        } else if (m_transferAwaitingOverwrite
            && m_cancelledOperationId.load(std::memory_order_acquire) == m_operationId) {
            finishTransfer(false, QStringLiteral("Transfer cancelled before overwrite confirmation; the existing destination was not changed."), false, false);
        } else if (m_listingActive
            && m_cancelledOperationId.load(std::memory_order_acquire) == m_operationId) {
            closeHealthyDirectory();
            if (m_phase != Phase::Idle)
                finishListing(false, QStringLiteral("Listing cancellation requested; the current SFTP call returned and listing stopped."));
        } else if (m_listingActive && m_listingDeadline.elapsed() >= MaxListingDurationMs) {
            closeHealthyDirectory();
            if (m_phase != Phase::Idle)
                finishListing(false, QStringLiteral("Directory listing stopped after its 2-minute time budget."));
        } else {
            processListingOne();
        }
        break;
    case Phase::Idle:
    case Phase::WaitingForHostKey:
    case Phase::WaitingForCredentials:
        break;
    }
}

bool SftpWorker::prepareKnownHosts(const QString &path, QString *error) const
{
    const QFileInfo info(path);
    if (path.isEmpty() || info.isSymLink() || !QDir().mkpath(info.absolutePath())
        || QFileInfo(info.absolutePath()).isSymLink()) {
        if (error) *error = QStringLiteral("The app-specific SSH known-hosts path is unavailable or uses a symbolic link. No credentials were sent.");
        return false;
    }
#ifdef Q_OS_WIN
    if (!setAndVerifyCurrentUserAcl(info.absolutePath(), true)) {
        if (error) *error = QStringLiteral("Could not set and verify the owner-only Windows ACL for SSH host keys.");
        return false;
    }
#else
    if (!QFile::setPermissions(info.absolutePath(), QFileDevice::ReadOwner
                               | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        if (error) *error = QStringLiteral("Could not restrict permissions on the SSH host-key directory.");
        return false;
    }
#endif
    QFile file(path);
    if (!info.exists()) {
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (error) *error = QStringLiteral("Could not create the app-specific SSH known-hosts file.");
            return false;
        }
        file.close();
    } else if (!info.isFile() || !info.isReadable() || !info.isWritable()) {
        if (error) *error = QStringLiteral("The app-specific SSH known-hosts file is not a readable, writable regular file.");
        return false;
    }
#ifdef Q_OS_WIN
    if (!setAndVerifyCurrentUserAcl(path, false)) {
        if (error) *error = QStringLiteral("Could not set and verify the owner-only Windows ACL for SSH host keys.");
        return false;
    }
#else
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        if (error) *error = QStringLiteral("Could not restrict permissions on the app-specific known-hosts file.");
        return false;
    }
#endif
    return true;
}

void SftpWorker::verifyHostKey()
{
    ssh_key key = nullptr;
    if (ssh_get_server_publickey(m_session, &key) != SSH_OK || !key) {
        failConnection(QStringLiteral("The SFTP server provided no verifiable SSH host key. No credentials were sent."), false);
        return;
    }
    unsigned char *hash = nullptr;
    size_t hashLength = 0;
    const int result = ssh_get_publickey_hash(key, SSH_PUBLICKEY_HASH_SHA256, &hash, &hashLength);
    const char *type = ssh_key_type_to_char(ssh_key_type(key));
    ssh_key_free(key);
    if (result != SSH_OK || !hash || !type) {
        if (hash) ssh_clean_pubkey_hash(&hash);
        failConnection(QStringLiteral("Could not calculate the SFTP SSH host-key fingerprint."), false);
        return;
    }
    char *fingerprint = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hashLength);
    ssh_clean_pubkey_hash(&hash);
    if (!fingerprint) {
        failConnection(QStringLiteral("Could not format the SFTP SSH host-key fingerprint."), false);
        return;
    }
    const QString printable = QString::fromLatin1(fingerprint);
    ssh_string_free_char(fingerprint);
    const ssh_known_hosts_e known = ssh_session_is_known_server(m_session);
    if (known == SSH_KNOWN_HOSTS_OK) {
        beginAuthentication();
        return;
    }
    if (known != SSH_KNOWN_HOSTS_UNKNOWN && known != SSH_KNOWN_HOSTS_NOT_FOUND) {
        failConnection(known == SSH_KNOWN_HOSTS_CHANGED
            ? QStringLiteral("The SFTP SSH host key changed from the saved key. Connection rejected.")
            : known == SSH_KNOWN_HOSTS_OTHER
                ? QStringLiteral("The SFTP SSH host key conflicts with another saved key type. Connection rejected.")
                : QStringLiteral("The app-specific SSH host-key file could not be verified. Connection rejected."), false);
        return;
    }
    m_phase = Phase::WaitingForHostKey;
    emit hostKeyVerificationRequested(m_requestId, m_host, m_port,
                                      QString::fromLatin1(type), printable);
}

void SftpWorker::beginAuthentication()
{
    m_phase = Phase::WaitingForCredentials;
    setProgress(QStringLiteral("Host key accepted for this SFTP connection; enter credentials again."));
    emit credentialsRequested(m_requestId, !m_privateKeyPath.isEmpty());
}

void SftpWorker::processConnection()
{
    if (m_phase == Phase::Connecting) {
        const int result = ssh_connect(m_session);
        if (result == SSH_AGAIN)
            return;
        if (result != SSH_OK) {
            failConnection(QStringLiteral("SFTP SSH connection or key exchange failed: %1").arg(sshError(m_session)), true);
            return;
        }
        verifyHostKey();
        return;
    }
    if (m_phase == Phase::AuthenticatingPassword || m_phase == Phase::AuthenticatingKey) {
        const QByteArray user = m_username.toUtf8();
        const int result = m_phase == Phase::AuthenticatingPassword
            ? ssh_userauth_password(m_session, user.constData(), m_secret.constData())
            : ssh_userauth_publickey(m_session, user.constData(), m_privateKey);
        if (result == SSH_AUTH_AGAIN)
            return;
        wipeSecret();
        if (m_privateKey) {
            ssh_key_free(m_privateKey);
            m_privateKey = nullptr;
        }
        if (result != SSH_AUTH_SUCCESS) {
            failConnection(QStringLiteral("SFTP SSH authentication failed. Check the account credential and server policy."), false);
            return;
        }
        m_phase = Phase::InitializingSftp;
        return;
    }
    if (m_phase == Phase::InitializingSftp) {
        if (m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId) {
            clearHandles(false);
            m_phase = Phase::Idle;
            setState(QStringLiteral("Cancelled"));
            return;
        }
        // libssh 0.12.2 requires a blocking session for sftp_new/sftp_init.
        // The repository patch bounds the INIT packet write+response to 10 s.
        ssh_set_blocking(m_session, 1);
        m_sftp = sftp_new(m_session);
        if (!m_sftp) {
            if (m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId) {
                clearHandles(true);
                m_phase = Phase::Idle;
                setState(QStringLiteral("Cancelled"));
                return;
            }
            failConnection(QStringLiteral("The server refused or did not open the SFTP subsystem: %1. The interactive SSH shell remains connected.").arg(sshError(m_session)), true);
            return;
        }
        if (m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId) {
            clearHandles(false);
            m_phase = Phase::Idle;
            setState(QStringLiteral("Cancelled"));
            return;
        }
        const int initResult = sftp_init(m_sftp);
        const bool cancelled = m_cancelledRequestId.load(std::memory_order_acquire) == m_requestId;
        if (initResult != SSH_OK) {
            if (cancelled) {
                clearHandles(true);
                m_phase = Phase::Idle;
                setState(QStringLiteral("Cancelled"));
                return;
            }
            failConnection(QStringLiteral("The server did not complete SFTP initialization: %1. The interactive SSH shell remains connected.").arg(sshError(m_session)), true);
            return;
        }
        if (cancelled) {
            clearHandles(false);
            m_phase = Phase::Idle;
            setState(QStringLiteral("Cancelled"));
            return;
        }
        if (sftp_server_version(m_sftp) != 3) {
            failConnection(QStringLiteral("This SFTP transfer implementation supports protocol version 3 only; the server negotiated another version."), true);
            return;
        }
        m_connectDeadline.invalidate();
        m_phase = Phase::Ready;
        setState(QStringLiteral("Connected"));
        setProgress(QStringLiteral("SFTP connected on a separate SSH session."));
    }
}

void SftpWorker::failConnection(const QString &message, bool broken)
{
    const quint64 failedId = m_requestId;
    if (m_listingActive)
        emit operationFinished(failedId, m_operationId, false, message);
    m_listingActive = false;
    m_listingDeadline.invalidate();
    clearHandles(broken);
    m_phase = Phase::Idle;
    setState(QStringLiteral("Error"));
    emit errorOccurred(failedId, message);
}

void SftpWorker::clearHandles(bool broken)
{
    if (m_directory) {
        if (broken) {
            // On a partial-packet failure, do not issue SFTP CLOSE. Release only
            // local handle storage; closing the independent SSH session retires it remotely.
            freeLocalDirectory(&m_directory);
        } else {
            const int result = sftp_closedir(m_directory);
            m_directory = nullptr;
            if (result != SSH_OK)
                broken = true;
        }
    }
    if (m_transferFile) {
        if (broken) {
            sftp_file_release_local(m_transferFile);
        } else {
            const int result = sftp_close(m_transferFile);
            if (result != SSH_OK && ssh_get_error_code(m_session) != SSH_REQUEST_DENIED)
                broken = true;
        }
        m_transferFile = nullptr;
    }
    if (m_sftp) {
        if (m_session)
            ssh_set_blocking(m_session, 0);
        sftp_free(m_sftp);
        m_sftp = nullptr;
    }
    if (m_session) {
        ssh_set_blocking(m_session, 0);
        ssh_disconnect(m_session);
        ssh_free(m_session);
        m_session = nullptr;
    }
    if (m_privateKey) {
        ssh_key_free(m_privateKey);
        m_privateKey = nullptr;
    }
    wipeSecret();
    m_listingActive = false;
    m_listingWaitingForNextPage = false;
    m_page.clear();
    m_transferKind = TransferKind::None;
    m_transferAwaitingOverwrite = false;
    m_transferTemporaryPath.clear();
}

void SftpWorker::closeHealthyDirectory()
{
    if (!m_directory)
        return;
    const int result = sftp_closedir(m_directory);
    m_directory = nullptr;
    if (result != SSH_OK)
        failConnection(QStringLiteral("Closing the remote directory failed; the separate SFTP connection was discarded."), true);
}

void SftpWorker::beginListing(const QByteArray &path, quint64 operationId)
{
    m_operationId = operationId;
    m_listingPath = path;
    m_page.clear();
    m_listingBytes = 0;
    m_listingEntries = 0;
    m_scannedEntries = 0;
    m_skippedEmptyNames = 0;
    m_skippedLongNames = 0;
    m_skippedSeparatorNames = 0;
    m_listingActive = true;
    m_listingWaitingForNextPage = false;
    m_listingDeadline.start();
    setProgress(QStringLiteral("Opening the remote directory…"));
    m_directory = sftp_opendir(m_sftp, path.constData());
    if (!m_directory) {
        const QString detail = sshError(m_session);
        failConnection(QStringLiteral("Could not open the remote directory: %1. The server status cannot be distinguished safely from an incomplete packet, so the independent SFTP connection was discarded without retry.").arg(detail), true);
    }
}

void SftpWorker::processListingOne()
{
    if (!m_listingActive || !m_directory || m_listingWaitingForNextPage)
        return;
    if (m_cancelledOperationId.load(std::memory_order_acquire) == m_operationId) {
        closeHealthyDirectory();
        if (m_phase != Phase::Idle)
            finishListing(false, QStringLiteral("Listing cancellation requested; the current call returned and the listing stopped."));
        return;
    }
    if (m_scannedEntries >= MaxScannedEntries) {
        publishPage(true, true);
        closeHealthyDirectory();
        if (m_phase != Phase::Idle)
            finishListing(true, QStringLiteral("Listing stopped after 20,000 entries were consumed; no further READDIR or EOF probe was issued."));
        return;
    }
    sftp_attributes attrs = sftp_readdir(m_sftp, m_directory);
    if (!attrs) {
        if (sftp_dir_eof(m_directory)) {
            publishPage(true, false);
            closeHealthyDirectory();
            if (m_phase != Phase::Idle)
                finishListing(true, QStringLiteral("Directory listing complete."));
        } else {
            failConnection(QStringLiteral("READDIR ended without a valid EOF. The request deadline may have expired; libssh does not distinguish a complete non-EOF server status from a packet failure here, so the independent SFTP connection was discarded without retry."), true);
        }
        return;
    }
    ++m_scannedEntries;
    const char *name = attrs->name ? attrs->name : "";
    const size_t nameLength = std::strlen(name);
    if (nameLength == 0) {
        ++m_skippedEmptyNames;
        sftp_attributes_free(attrs);
        return;
    }
    if (nameLength > static_cast<size_t>(MaxNameBytes)) {
        ++m_skippedLongNames;
        sftp_attributes_free(attrs);
        return;
    }
    if (std::memchr(name, '/', nameLength) || std::memchr(name, '\\', nameLength)) {
        ++m_skippedSeparatorNames;
        sftp_attributes_free(attrs);
        return;
    }
    const QByteArray bytes(name, static_cast<int>(nameLength));
    if (bytes == "." || bytes == "..") {
        sftp_attributes_free(attrs);
        return;
    }
    const qint64 estimatedBytes = bytes.size() + 96;
    if (m_listingEntries >= MaxListingEntries || m_listingBytes + estimatedBytes > MaxListingBytes) {
        sftp_attributes_free(attrs);
        publishPage(true, true);
        closeHealthyDirectory();
        if (m_phase != Phase::Idle)
            finishListing(true, QStringLiteral("Listing reached the 10,000-entry or 4 MiB metadata limit. Remaining entries were omitted."));
        return;
    }
    SftpEntry entry;
    entry.nameBytes = bytes;
    entry.type = attrs->type;
    entry.sizeKnown = (attrs->flags & SSH_FILEXFER_ATTR_SIZE) != 0;
    entry.size = entry.sizeKnown ? attrs->size : 0;
    sftp_attributes_free(attrs);
    m_page.push_back(std::move(entry));
    ++m_listingEntries;
    m_listingBytes += estimatedBytes;
    if (m_page.size() >= PageEntries)
        publishPage(false, false);
}

void SftpWorker::publishPage(bool finalPage, bool truncated)
{
    if (m_page.isEmpty() && !finalPage && !truncated)
        return;
    const bool more = !finalPage && m_directory != nullptr;
    emit directoryPageReceived(m_requestId, m_operationId, m_listingPath, m_page, more, truncated);
    m_page.clear();
    m_listingWaitingForNextPage = more;
}

void SftpWorker::finishListing(bool success, const QString &message)
{
    const quint64 op = m_operationId;
    m_listingActive = false;
    m_listingWaitingForNextPage = false;
    m_listingDeadline.invalidate();
    const QString skipped = skippedNameSummary();
    emit operationFinished(m_requestId, op, success,
                           skipped.isEmpty() ? message : QStringLiteral("%1 %2").arg(message, skipped));
}

QString SftpWorker::skippedNameSummary() const
{
    QStringList reasons;
    if (m_skippedEmptyNames)
        reasons.push_back(QStringLiteral("empty names: %1").arg(m_skippedEmptyNames));
    if (m_skippedLongNames)
        reasons.push_back(QStringLiteral("names over 4 KiB: %1").arg(m_skippedLongNames));
    if (m_skippedSeparatorNames)
        reasons.push_back(QStringLiteral("names containing path separators: %1").arg(m_skippedSeparatorNames));
    return reasons.isEmpty() ? QString() : QStringLiteral("Skipped entries (%1).").arg(reasons.join(QStringLiteral(", ")));
}

void SftpWorker::setState(const QString &state)
{
    emit stateChanged(m_requestId, state);
}

void SftpWorker::setProgress(const QString &phase)
{
    emit progressChanged(m_requestId, phase);
}

void SftpWorker::wipeSecret()
{
    eraseBytes(&m_secret);
}

bool SftpWorker::requestStillActive(quint64 requestId) const
{
    return requestId == m_requestId
        && m_cancelledRequestId.load(std::memory_order_acquire) != requestId;
}

bool SftpWorker::validRemotePath(const QByteArray &path, QString *reason) const
{
    if (!SftpTransferPaths::isWithinRemotePathLimit(path) || path.contains('\0')) {
        if (reason) *reason = QStringLiteral("Remote paths are limited to 16 KiB and cannot contain NUL.");
        return false;
    }
    for (const QByteArray &part : path.split('/')) {
        if (part == "." || part == "..") {
            if (reason) *reason = QStringLiteral("Path input cannot contain '.' or '..'; use the directory navigation controls.");
            return false;
        }
    }
    return true;
}

QByteArray SftpWorker::joinRemotePath(const QByteArray &directory, const QByteArray &name)
{
    if (directory.isEmpty())
        return name;
    return directory.endsWith('/') ? directory + name : directory + '/' + name;
}
