#include "SshWorker.h"
#include "SshLocalForwardPolicy.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QTimer>
#include <QThread>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#endif

namespace {

void eraseBytes(QByteArray *bytes)
{
    if (!bytes || bytes->isEmpty())
        return;
    bytes->detach();
    volatile char *data = bytes->data();
    for (qsizetype i = 0; i < bytes->size(); ++i)
        data[i] = '\0';
    bytes->clear();
    bytes->squeeze();
}

QString libsshError(ssh_session session)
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
    entry.grfInheritance = directory
        ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)
        : NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_USER;
    entry.Trustee.ptstrName = static_cast<LPWSTR>(userSid);

    PACL daclToSet = nullptr;
    if (SetEntriesInAclW(1, &entry, nullptr, &daclToSet) != ERROR_SUCCESS)
        return false;

    const auto *nativePath = reinterpret_cast<LPCWSTR>(path.utf16());
    const DWORD setResult = SetNamedSecurityInfoW(
        const_cast<LPWSTR>(nativePath), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION
            | PROTECTED_DACL_SECURITY_INFORMATION,
        userSid, nullptr, daclToSet, nullptr);
    LocalFree(daclToSet);
    if (setResult != ERROR_SUCCESS)
        return false;

    PSID ownerSid = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD getResult = GetNamedSecurityInfoW(
        const_cast<LPWSTR>(nativePath), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &ownerSid, nullptr, nullptr, nullptr, &descriptor);
    if (getResult != ERROR_SUCCESS || !descriptor) {
        if (descriptor)
            LocalFree(descriptor);
        return false;
    }

    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL descriptorDacl = nullptr;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD controlRevision = 0;
    const BOOL descriptorOk = GetSecurityDescriptorDacl(
        descriptor, &daclPresent, &descriptorDacl, &daclDefaulted);
    const BOOL controlOk = GetSecurityDescriptorControl(descriptor, &control, &controlRevision);
    bool valid = descriptorOk && controlOk && daclPresent && descriptorDacl
        && controlRevision == SECURITY_DESCRIPTOR_REVISION
        && !daclDefaulted && (control & SE_DACL_PROTECTED) != 0
        && ownerSid && EqualSid(ownerSid, userSid)
        && descriptorDacl->AceCount == 1;
    if (valid) {
        void *acePointer = nullptr;
        valid = GetAce(descriptorDacl, 0, &acePointer) != 0;
        if (valid) {
            const auto *header = static_cast<ACE_HEADER *>(acePointer);
            valid = header->AceType == ACCESS_ALLOWED_ACE_TYPE;
            if (valid) {
                const auto *allow = static_cast<ACCESS_ALLOWED_ACE *>(acePointer);
                const PSID aceSid = const_cast<DWORD *>(&allow->SidStart);
                const BYTE expectedFlags = directory
                    ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)
                    : NO_INHERITANCE;
                valid = EqualSid(aceSid, userSid)
                    && allow->Mask == FILE_ALL_ACCESS
                    && header->AceFlags == expectedFlags;
            }
        }
    }
    LocalFree(descriptor);
    return valid;
}
#endif

} // namespace

bool SshWorker::enqueueWrite(const QByteArray &bytes, quint64 requestId)
{
    if (bytes.isEmpty())
        return true;
    QMutexLocker lock(&m_bufferMutex);
    const qsizetype pending = m_tx.size() + m_txAcceptedInLibssh;
    if (!m_acceptWrites || requestId != m_generation || bytes.size() > MaxTxBytes - pending)
        return false;
    m_tx.append(bytes);
    return true;
}

QByteArray SshWorker::takeReceivedBytes(int maxBytes)
{
    QMutexLocker lock(&m_bufferMutex);
    const qsizetype count = qMin<qsizetype>(qMax(0, maxBytes), m_rx.size());
    const QByteArray result = m_rx.left(count);
    m_rx.remove(0, count);
    return result;
}

int SshWorker::bufferedReceiveBytes() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_rx.size();
}

qint64 SshWorker::receivedBytesDropped() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_rxDropped;
}

qint64 SshWorker::txBytesDiscarded() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_txDiscarded;
}

qsizetype SshWorker::pendingWriteBytes() const
{
    QMutexLocker lock(&m_bufferMutex);
    return m_tx.size() + m_txAcceptedInLibssh;
}

void SshWorker::markCancelled(quint64 requestId)
{
    m_cancelledRequestId.store(requestId, std::memory_order_release);
}

void SshWorker::initialize()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_initialized = ssh_init() == SSH_OK;
    m_timer = new QTimer(this);
    m_timer->setInterval(10);
    connect(m_timer, &QTimer::timeout, this, &SshWorker::processPending);
    m_timer->start();
}

void SshWorker::connectToHost(quint64 requestId, const QString &host, quint16 port,
                              const QString &username, bool usePrivateKey,
                              const QString &privateKeyPath, const QString &knownHostsPath,
                              int columns, int rows, int timeoutMs)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_shuttingDown || requestId < m_activeRequestId)
        return;
    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_rxSealed || !m_rx.isEmpty()) {
            emit stateChanged(requestId, QStringLiteral("Error"));
            emit errorOccurred(requestId, QStringLiteral("Drain the previous SSH receive generation before reconnecting."));
            return;
        }
    }
    closeHandles(false);
    m_activeRequestId = requestId;
    {
        QMutexLocker lock(&m_bufferMutex);
        m_generation = requestId;
        m_acceptWrites = false;
        m_rxSealed = false;
        m_incompleteRx = false;
        m_tx.clear();
        m_txAcceptedInLibssh = 0;
    }
    m_host = host.trimmed();
    m_username = username.trimmed();
    m_privateKeyPath = usePrivateKey ? privateKeyPath.trimmed() : QString();
    m_knownHostsPath = knownHostsPath;
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);
    m_timeoutMs = qBound(1000, timeoutMs, 120000);
    m_resizePending = false;
    m_remoteDrainErrorSince.invalidate();
    m_readStderrNext = false;
    m_port = port;
    m_phase = Phase::Idle;

    if (!m_initialized) {
        fail(QStringLiteral("libssh could not initialize. Check the shared library and crypto runtime dependencies."));
        return;
    }
    QString storageError;
    if (!prepareKnownHosts(m_knownHostsPath, &storageError)) {
        fail(storageError);
        return;
    }

    m_session = ssh_new();
    if (!m_session) {
        fail(QStringLiteral("Could not allocate an SSH session."));
        return;
    }

    const QByteArray hostBytes = m_host.toUtf8();
    const QByteArray usernameBytes = m_username.toUtf8();
    const QByteArray knownHostsBytes = QFile::encodeName(m_knownHostsPath);
    const int portValue = port;
    const int logVerbosity = SSH_LOG_NOLOG;
    const bool processConfig = false;
    const long timeoutSeconds = qMax<long>(1, (m_timeoutMs + 999) / 1000);
    if (!setOption(SSH_OPTIONS_HOST, hostBytes.constData())
        || !setOption(SSH_OPTIONS_PORT, &portValue)
        || !setOption(SSH_OPTIONS_USER, usernameBytes.constData())
        || !setOption(SSH_OPTIONS_KNOWNHOSTS, knownHostsBytes.constData())
        || !setOption(SSH_OPTIONS_PROCESS_CONFIG, &processConfig)
        || !setOption(SSH_OPTIONS_LOG_VERBOSITY, &logVerbosity)
        || !setOption(SSH_OPTIONS_TIMEOUT, &timeoutSeconds)) {
        fail(QStringLiteral("Could not configure the SSH session options: %1").arg(libsshError(m_session)));
        return;
    }

    ssh_set_blocking(m_session, 0);
    m_connectDeadline.start();
    m_phase = Phase::Connecting;
    setState(QStringLiteral("Opening"));
    setProgress(QStringLiteral("Connecting securely…"));
}

void SshWorker::answerHostKey(quint64 requestId, int decision)
{
    if (!requestStillActive(requestId) || m_phase != Phase::WaitingForHostKey)
        return;
    if (decision == 0) {
        beginAuthentication();
        return;
    }
    if (decision != 1) {
        fail(QStringLiteral("The SSH host key was rejected. No credentials were sent."));
        return;
    }
    if (ssh_session_update_known_hosts(m_session) != SSH_OK) {
        fail(QStringLiteral("Could not save the SSH host key. The connection was stopped before authentication. Check the application data directory permissions and retry."));
        return;
    }
    beginAuthentication();
}

void SshWorker::provideSecret(quint64 requestId, QByteArray secret)
{
    if (!requestStillActive(requestId) || m_phase != Phase::WaitingForCredentials) {
        eraseBytes(&secret);
        return;
    }
    wipeSecret();
    m_secret = std::move(secret);
    m_connectDeadline.restart();
    if (m_privateKeyPath.isEmpty()) {
        m_phase = Phase::AuthenticatingPassword;
        setProgress(QStringLiteral("Authenticating with password…"));
    } else {
        const QByteArray keyPath = QFile::encodeName(m_privateKeyPath);
        if (ssh_pki_import_privkey_file(keyPath.constData(), m_secret.constData(), nullptr,
                                        nullptr, &m_privateKey) != SSH_OK) {
            wipeSecret();
            fail(QStringLiteral("Could not read or decrypt the selected private key. Check its format, access permissions, and passphrase."));
            return;
        }
        wipeSecret();
        m_phase = Phase::AuthenticatingKey;
        setProgress(QStringLiteral("Authenticating with the selected private key…"));
    }
}

void SshWorker::resizePty(quint64 requestId, int columns, int rows)
{
    if (!requestStillActive(requestId))
        return;
    m_columns = qBound(1, columns, 500);
    m_rows = qBound(1, rows, 200);
    if (m_phase == Phase::Connected)
        m_resizePending = true;
}

void SshWorker::disconnectSession(quint64 requestId)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (requestId < m_activeRequestId)
        return;
    m_activeRequestId = requestId;
    {
        QMutexLocker lock(&m_bufferMutex);
        m_generation = requestId;
        m_acceptWrites = false;
    }
    closeHandles(true);
    m_phase = Phase::Idle;
    sealReceive(m_cleanupUnreadBytesUnknown);
    setState(QStringLiteral("Disconnected"));
}

void SshWorker::shutdown()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_shuttingDown = true;
    if (m_timer)
        m_timer->stop();
    closeHandles(true);
    m_phase = Phase::Idle;
    sealReceive(m_cleanupUnreadBytesUnknown);
    if (m_initialized) {
        ssh_finalize();
        m_initialized = false;
    }
}

void SshWorker::processPending()
{
    if (m_shuttingDown || m_phase == Phase::Idle)
        return;
    if (m_cancelledRequestId.load(std::memory_order_acquire) == m_activeRequestId) {
        cancelCurrent();
        return;
    }
    const bool awaitingUser = m_phase == Phase::WaitingForHostKey
        || m_phase == Phase::WaitingForCredentials;
    if (m_phase != Phase::Connected && !awaitingUser && m_connectDeadline.isValid()
        && m_connectDeadline.elapsed() > m_timeoutMs) {
        fail(QStringLiteral("SSH connection timed out. Check the host, port, network route, firewall, and server availability, then retry."));
        return;
    }

    switch (m_phase) {
    case Phase::Connecting: {
        const int result = ssh_connect(m_session);
        if (result == SSH_AGAIN)
            return;
        if (result != SSH_OK) {
            fail(QStringLiteral("SSH connection or key exchange failed: %1").arg(libsshError(m_session)));
            return;
        }
        verifyHostKey();
        return;
    }
    case Phase::AuthenticatingPassword:
    case Phase::AuthenticatingKey:
        processAuthentication();
        return;
    case Phase::OpeningChannel:
    case Phase::RequestingPty:
    case Phase::RequestingShell:
        processChannelSetup();
        return;
    case Phase::Connected:
        processConnected();
        return;
    case Phase::DrainingRemoteClose:
        drainReceiveQueue();
        return;
    case Phase::Idle:
    case Phase::WaitingForHostKey:
    case Phase::WaitingForCredentials:
        return;
    }
}

void SshWorker::setState(const QString &state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(m_activeRequestId, state);
}

void SshWorker::setProgress(const QString &phase)
{
    emit progressChanged(m_activeRequestId, phase);
}

bool SshWorker::prepareKnownHosts(const QString &path, QString *error) const
{
    const QFileInfo info(path);
    if (info.isSymLink()) {
        if (error)
            *error = QStringLiteral("The application SSH host-key file cannot be a symbolic link. No credentials were sent.");
        return false;
    }
    if (!QDir().mkpath(info.absolutePath())) {
        if (error)
            *error = QStringLiteral("Could not create the application data directory for SSH host keys. No credentials were sent.");
        return false;
    }
    if (QFileInfo(info.absolutePath()).isSymLink()) {
        if (error)
            *error = QStringLiteral("The application SSH host-key directory cannot be a symbolic link. No credentials were sent.");
        return false;
    }
#ifdef Q_OS_WIN
    if (!setAndVerifyCurrentUserAcl(info.absolutePath(), true)) {
        if (error)
            *error = QStringLiteral("Could not set and verify an owner-only Windows ACL on the SSH host-key directory. No credentials were sent.");
        return false;
    }
#else
    const QFileDevice::Permissions ownerDirectory = QFileDevice::ReadOwner
        | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    if (!QFile::setPermissions(info.absolutePath(), ownerDirectory)) {
        if (error)
            *error = QStringLiteral("Could not restrict permissions on the application SSH host-key directory. No credentials were sent.");
        return false;
    }
#endif
    QFile file(path);
    if (!info.exists()) {
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (error)
                *error = QStringLiteral("Could not create the application SSH host-key file. Check the application data directory permissions.");
            return false;
        }
        file.close();
    } else if (!info.isFile() || !info.isReadable() || !info.isWritable()) {
        if (error)
            *error = QStringLiteral("The application SSH host-key file is not a readable and writable regular file. No credentials were sent.");
        return false;
    }
#ifdef Q_OS_WIN
    if (!setAndVerifyCurrentUserAcl(path, false)) {
        if (error)
            *error = QStringLiteral("Could not set and verify an owner-only Windows ACL on the SSH host-key file. No credentials were sent.");
        return false;
    }
#else
    const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    if (!file.setPermissions(ownerOnly)) {
        if (error)
            *error = QStringLiteral("Could not restrict permissions on the application SSH host-key file. No credentials were sent.");
        return false;
    }
#endif
    return true;
}

bool SshWorker::setOption(ssh_options_e option, const void *value)
{
    return ssh_options_set(m_session, option, value) == SSH_OK;
}

void SshWorker::verifyHostKey()
{
    ssh_key serverKey = nullptr;
    if (ssh_get_server_publickey(m_session, &serverKey) != SSH_OK || !serverKey) {
        fail(QStringLiteral("The SSH server did not provide a verifiable host key. No credentials were sent."));
        return;
    }
    unsigned char *hash = nullptr;
    size_t hashLength = 0;
    const int hashResult = ssh_get_publickey_hash(serverKey, SSH_PUBLICKEY_HASH_SHA256,
                                                  &hash, &hashLength);
    const char *typeName = ssh_key_type_to_char(ssh_key_type(serverKey));
    ssh_key_free(serverKey);
    if (hashResult != SSH_OK || !hash || !typeName) {
        if (hash)
            ssh_clean_pubkey_hash(&hash);
        fail(QStringLiteral("Could not calculate the SSH host-key fingerprint. No credentials were sent."));
        return;
    }
    char *fingerprint = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hashLength);
    ssh_clean_pubkey_hash(&hash);
    if (!fingerprint) {
        fail(QStringLiteral("Could not format the SSH host-key fingerprint. No credentials were sent."));
        return;
    }
    const QString fingerprintText = QString::fromLatin1(fingerprint);
    ssh_string_free_char(fingerprint);

    const ssh_known_hosts_e known = ssh_session_is_known_server(m_session);
    if (known == SSH_KNOWN_HOSTS_OK) {
        beginAuthentication();
        return;
    }
    if (known != SSH_KNOWN_HOSTS_UNKNOWN && known != SSH_KNOWN_HOSTS_NOT_FOUND) {
        fail(known == SSH_KNOWN_HOSTS_CHANGED
             ? QStringLiteral("The SSH host key changed from the saved key. The connection was rejected; remove or correct the stored key through an explicit administrative action before retrying.")
             : known == SSH_KNOWN_HOSTS_OTHER
                 ? QStringLiteral("The SSH host key conflicts with another saved key type. The connection was rejected.")
                 : QStringLiteral("The SSH host-key file could not be verified. The connection was rejected."));
        return;
    }

    m_phase = Phase::WaitingForHostKey;
    setProgress(QStringLiteral("Waiting for first-use host-key decision…"));
    emit hostKeyVerificationRequested(m_activeRequestId, m_host,
                                      m_port,
                                      QString::fromLatin1(typeName), fingerprintText);
}

void SshWorker::beginAuthentication()
{
    m_phase = Phase::WaitingForCredentials;
    setProgress(QStringLiteral("Host key verified; waiting for credentials…"));
    emit credentialsRequested(m_activeRequestId, !m_privateKeyPath.isEmpty());
}

void SshWorker::processAuthentication()
{
    const QByteArray usernameBytes = m_username.toUtf8();
    const int result = m_phase == Phase::AuthenticatingPassword
        ? ssh_userauth_password(m_session, usernameBytes.constData(), m_secret.constData())
        : ssh_userauth_publickey(m_session, usernameBytes.constData(), m_privateKey);
    if (result == SSH_AUTH_AGAIN)
        return;
    wipeSecret();
    if (m_privateKey) {
        ssh_key_free(m_privateKey);
        m_privateKey = nullptr;
    }
    if (result != SSH_AUTH_SUCCESS) {
        fail(QStringLiteral("SSH authentication was refused or failed. Check the username, selected credential, and server authentication policy, then reconnect."));
        return;
    }
    m_phase = Phase::OpeningChannel;
    setProgress(QStringLiteral("Authentication succeeded; opening an interactive shell…"));
}

void SshWorker::processChannelSetup()
{
    if (!m_channel) {
        m_channel = ssh_channel_new(m_session);
        if (!m_channel) {
            fail(QStringLiteral("Could not allocate an SSH shell channel."));
            return;
        }
    }
    int result = SSH_ERROR;
    if (m_phase == Phase::OpeningChannel) {
        result = ssh_channel_open_session(m_channel);
        if (result == SSH_OK)
            m_phase = Phase::RequestingPty;
    } else if (m_phase == Phase::RequestingPty) {
        result = ssh_channel_request_pty_size(m_channel, "dumb", m_columns, m_rows);
        if (result == SSH_OK)
            m_phase = Phase::RequestingShell;
    } else if (m_phase == Phase::RequestingShell) {
        result = ssh_channel_request_shell(m_channel);
        if (result == SSH_OK) {
            m_phase = Phase::Connected;
            m_connectDeadline.invalidate();
            m_resizePending = false;
            {
                QMutexLocker lock(&m_bufferMutex);
                m_generation = m_activeRequestId;
                m_acceptWrites = true;
            }
            setProgress(QStringLiteral("Connected · TERM=dumb · limited full-screen terminal behavior"));
            setState(QStringLiteral("Connected"));
            return;
        }
    }
    if (result == SSH_AGAIN)
        return;
    if (result != SSH_OK)
        fail(QStringLiteral("The SSH server refused PTY allocation or shell startup: %1").arg(libsshError(m_session)));
}

void SshWorker::processConnected()
{
    if (!m_channel) {
        finishRemoteClose();
        return;
    }
    drainReceiveQueue();
    if (m_phase != Phase::Connected)
        return;
    if (ssh_channel_is_eof(m_channel) || ssh_channel_is_closed(m_channel)) {
        beginRemoteCloseDrain();
        return;
    }
    drainTransmitQueue();
    if (m_phase != Phase::Connected)
        return;
    if (m_resizePending) {
        const int result = ssh_channel_change_pty_size(m_channel, m_columns, m_rows);
        if (result == SSH_OK)
            m_resizePending = false;
        else if (result != SSH_AGAIN)
            fail(QStringLiteral("Could not update the remote SSH terminal size."));
    }
    processLocalForward();
}

void SshWorker::startLocalForward(quint64 requestId, quint64 forwardId,
                                  quint16 localPort, const QString &remoteHost,
                                  quint16 remotePort)
{
    if (!requestStillActive(requestId) || m_phase != Phase::Connected || m_forwardListener) {
        emit localForwardError(requestId, forwardId,
                               QStringLiteral("A local forward requires a connected SSH shell and no active forward."));
        return;
    }
    if (!SshLocalForwardPolicy::validEndpoint(remoteHost, remotePort)) {
        emit localForwardError(requestId, forwardId,
                               QStringLiteral("Enter a valid SSH-reachable destination host and port."));
        return;
    }
    auto *listener = new SshLocalForwardTcpServer;
    if (!listener->listen(QHostAddress(QStringLiteral("127.0.0.1")), localPort)) {
        const QString message = listener->errorString();
        delete listener;
        emit localForwardError(requestId, forwardId,
                               QStringLiteral("Could not listen on 127.0.0.1: %1").arg(message));
        return;
    }
    m_forwardListener = listener;
    m_forwardId = forwardId;
    m_forwardPort = listener->serverPort();
    m_forwardHost = remoteHost.trimmed();
    m_forwardRemotePort = remotePort;
    m_forwardWritePending = false;
    m_forwardRoundRobinStart = 0;
    m_forwardBufferedBytes.store(0, std::memory_order_release);
    m_forwardBufferedBytesPeak.store(0, std::memory_order_release);
    m_forwardBackpressureEvents.store(0, std::memory_order_release);
    m_forwardRejectedConnections.store(0, std::memory_order_release);
    m_forwardPendingConnections.store(0, std::memory_order_release);
    m_forwardPendingHighWater.store(0, std::memory_order_release);
    m_forwardLastRejectedDescriptorCount = 0;
    emit localForwardStarted(requestId, forwardId, m_forwardPort);
}

void SshWorker::stopLocalForward(quint64 requestId, quint64 forwardId)
{
    if (forwardId != m_forwardId || !m_forwardListener)
        return;
    if (requestId != m_activeRequestId && requestId != m_activeRequestId + 1)
        return;
    closeLocalForward(true);
}

void SshWorker::closeLocalForward(bool reportStopped)
{
    if (!m_forwardListener)
        return;
    const quint64 requestId = m_activeRequestId;
    const quint64 forwardId = m_forwardId;
    // Stop accepting before releasing any accepted socket or SSH channel.
    m_forwardListener->close();
    for (auto &client : m_forwardClients) {
        client.socket.close();
        if (client.channel) {
            if (m_session && ssh_is_connected(m_session)) {
                ssh_channel_send_eof(client.channel);
                ssh_channel_close(client.channel);
            }
            ssh_channel_free(client.channel);
        }
    }
    m_forwardClients.clear();
    delete m_forwardListener;
    m_forwardListener = nullptr;
    m_forwardId = 0;
    m_forwardPort = 0;
    m_forwardHost.clear();
    m_forwardRemotePort = 0;
    m_forwardWritePending = false;
    m_forwardPendingConnections.store(0, std::memory_order_release);
    m_forwardBufferedBytes.store(0, std::memory_order_release);
    if (reportStopped)
        emit localForwardStopped(requestId, forwardId);
}

void SshWorker::processLocalForward()
{
    if (!m_forwardListener || !m_session || !ssh_is_connected(m_session))
        return;
    qintptr descriptor = -1;
    while (m_forwardListener->takePendingDescriptor(&descriptor)) {
        if (!SshLocalForwardPolicy::canAcceptConnection(
                static_cast<int>(m_forwardClients.size()))) {
            SshLocalForwardSocket::closeDescriptor(descriptor);
            m_forwardRejectedConnections.fetch_add(1, std::memory_order_acq_rel);
            emit localForwardError(m_activeRequestId, m_forwardId,
                QStringLiteral("Local forward connection limit reached; the new loopback connection was rejected."));
            continue;
        }
        ForwardClient client;
        client.socket = SshLocalForwardSocket(descriptor);
        client.channel = ssh_channel_new(m_session);
        if (!client.channel) {
            client.socket.close();
            emit localForwardError(m_activeRequestId, m_forwardId,
                                   QStringLiteral("Could not allocate an SSH forwarding channel."));
            continue;
        }
        client.toRemote.reserve(SshLocalForwardPolicy::MaxBufferedBytesPerDirection);
        client.toLocal.reserve(SshLocalForwardPolicy::MaxBufferedBytesPerDirection);
        client.openingStarted.start();
        m_forwardClients.push_back(std::move(client));
    }
    const quint64 rejectedNow = m_forwardListener->rejectedDescriptorCount();
    if (rejectedNow > m_forwardLastRejectedDescriptorCount)
        m_forwardRejectedConnections.fetch_add(rejectedNow - m_forwardLastRejectedDescriptorCount,
                                            std::memory_order_acq_rel);
    m_forwardLastRejectedDescriptorCount = rejectedNow;
    m_forwardPendingConnections.store(m_forwardListener->pendingDescriptorCount(),
                                      std::memory_order_release);
    int pendingHigh = m_forwardPendingHighWater.load(std::memory_order_acquire);
    while (m_forwardListener->pendingDescriptorHighWater() > pendingHigh
           && !m_forwardPendingHighWater.compare_exchange_weak(
               pendingHigh, m_forwardListener->pendingDescriptorHighWater(),
               std::memory_order_acq_rel)) {
    }

    int tickBudget = SshLocalForwardPolicy::MaxBytesPerTick;
    if (m_forwardClients.empty()) {
        m_forwardRoundRobinStart = 0;
        m_forwardBufferedBytes.store(0, std::memory_order_release);
        return;
    }
    const size_t first = m_forwardRoundRobinStart % m_forwardClients.size();
    size_t visited = 0;
    size_t index = first;
    while (visited < m_forwardClients.size() && tickBudget > 0) {
        if (index >= m_forwardClients.size())
            index = 0;
        auto &client = m_forwardClients[index];
        ++visited;
        if (!client.socket.isValid()) {
            if (client.channelWritePending) {
                if (m_forwardWritePending) {
                    const int flushed = ssh_blocking_flush(m_session, 0);
                    if (flushed == SSH_OK) {
                        m_forwardWritePending = false;
                        client.channelWritePending = false;
                    } else if (flushed == SSH_ERROR) {
                        emit localForwardError(m_activeRequestId, m_forwardId,
                            QStringLiteral("Flushing SSH forwarding data failed: %1")
                                .arg(libsshError(m_session)));
                        client.channelWritePending = false;
                        m_forwardWritePending = false;
                    }
                }
                if (client.channelWritePending) {
                    ++index;
                    continue;
                }
            }
            if (client.channel) {
                if (ssh_is_connected(m_session)) {
                    ssh_channel_send_eof(client.channel);
                    ssh_channel_close(client.channel);
                }
                ssh_channel_free(client.channel);
            }
            m_forwardClients.erase(m_forwardClients.begin() + static_cast<ptrdiff_t>(index));
            --visited;
            continue;
        }

        if (client.opening) {
            if (client.openingStarted.elapsed() > 10000) {
                client.socket.close();
                ssh_channel_free(client.channel);
                m_forwardClients.erase(m_forwardClients.begin() + static_cast<ptrdiff_t>(index));
                --visited;
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Opening the SSH forwarding channel timed out; the local connection was closed."));
                continue;
            }
            const QByteArray host = m_forwardHost.toUtf8();
            const QByteArray originHost = QByteArrayLiteral("127.0.0.1");
            const int result = ssh_channel_open_forward(client.channel, host.constData(),
                m_forwardRemotePort, originHost.constData(), client.socket.peerPort());
            if (result == SSH_AGAIN) {
                ++index;
                continue;
            }
            if (result != SSH_OK) {
                client.socket.close();
                ssh_channel_free(client.channel);
                m_forwardClients.erase(m_forwardClients.begin() + static_cast<ptrdiff_t>(index));
                --visited;
                // A refused destination belongs to this forwarding request, not the shell.
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("The SSH server refused the forwarding destination: %1")
                        .arg(libsshError(m_session)));
                continue;
            }
            client.opening = false;
            client.lastRemoteWindow = ssh_channel_window_size(client.channel);
            emit localForwardChannelOpened(m_activeRequestId, m_forwardId);
        }

        const uint32_t remoteWindow = ssh_channel_window_size(client.channel);
        if (remoteWindow > client.lastRemoteWindow) {
            const uint32_t adjustment = remoteWindow - client.lastRemoteWindow;
            client.unacknowledgedRemoteBytes = qMax(0,
                client.unacknowledgedRemoteBytes - static_cast<int>(qMin<uint32_t>(
                    adjustment, static_cast<uint32_t>(std::numeric_limits<int>::max()))));
        }
        client.lastRemoteWindow = remoteWindow;

        if (!client.localReadEof
            && client.toRemote.size() < SshLocalForwardPolicy::MaxBufferedBytesPerDirection) {
            const int allowance = SshLocalForwardPolicy::allowance(
                client.toRemote.size(), tickBudget);
            if (allowance > 0) {
                char incoming[4096];
                const int readCapacity = qMin(allowance, static_cast<int>(sizeof(incoming)));
                const auto received = client.socket.read(incoming, readCapacity);
                if (received.status == SshLocalForwardSocket::IoStatus::Progress) {
                    client.toRemote.append(incoming, received.bytes);
                    tickBudget -= received.bytes;
                } else if (received.status == SshLocalForwardSocket::IoStatus::EndOfStream) {
                    client.localReadEof = true;
                } else if (received.status == SshLocalForwardSocket::IoStatus::Error) {
                    emit localForwardError(m_activeRequestId, m_forwardId,
                        QStringLiteral("Reading the loopback client socket failed (%1).")
                            .arg(received.error));
                    client.socket.close();
                    client.localSocketFailed = true;
                    client.localReadEof = true;
                    client.toRemote.clear();
                    client.toLocal.clear();
                }
            }
        }
        if (client.localSocketFailed) {
            if (client.channelWritePending && m_forwardWritePending) {
                const int flushed = ssh_blocking_flush(m_session, 0);
                if (flushed == SSH_OK) {
                    m_forwardWritePending = false;
                    client.channelWritePending = false;
                } else if (flushed == SSH_ERROR) {
                    client.channelWritePending = false;
                    m_forwardWritePending = false;
                }
            }
            if (!client.channelWritePending) {
                if (client.channel) {
                    if (ssh_is_connected(m_session)) {
                        ssh_channel_send_eof(client.channel);
                        ssh_channel_close(client.channel);
                    }
                    ssh_channel_free(client.channel);
                }
                m_forwardClients.erase(m_forwardClients.begin() + static_cast<ptrdiff_t>(index));
                --visited;
                continue;
            }
            ++index;
            continue;
        }
        const int amount = SshLocalForwardPolicy::channelWriteAllowance(
            client.toRemote.size(), client.unacknowledgedRemoteBytes, tickBudget);
        if (!client.localReadEof
            && (client.toRemote.size() >= SshLocalForwardPolicy::MaxBufferedBytesPerDirection
                || (!client.toRemote.isEmpty() && amount == 0
                    && client.unacknowledgedRemoteBytes
                        >= SshLocalForwardPolicy::MaxUnacknowledgedChannelBytes)))
            m_forwardBackpressureEvents.fetch_add(1, std::memory_order_acq_rel);
        if (!m_forwardWritePending && client.channel && !client.toRemote.isEmpty() && amount > 0) {
            const int written = ssh_channel_write(client.channel, client.toRemote.constData(),
                                                   static_cast<uint32_t>(amount));
            if (written > 0) {
                client.toRemote.remove(0, written);
                tickBudget -= written;
                client.unacknowledgedRemoteBytes += written;
                m_forwardWritePending = true;
                client.channelWritePending = true;
                client.lastRemoteWindow = ssh_channel_window_size(client.channel);
            } else if (written == SSH_ERROR) {
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Writing to the SSH forwarding channel failed: %1")
                        .arg(libsshError(m_session)));
                client.socket.close();
                client.localSocketFailed = true;
                client.localReadEof = true;
                client.toRemote.clear();
                client.toLocal.clear();
            }
        }
        if (m_forwardWritePending && client.channelWritePending) {
            const int flushed = ssh_blocking_flush(m_session, 0);
            if (flushed == SSH_OK) {
                m_forwardWritePending = false;
                client.channelWritePending = false;
            }
            else if (flushed == SSH_ERROR) {
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Flushing SSH forwarding data failed: %1")
                        .arg(libsshError(m_session)));
                client.socket.close();
                client.localSocketFailed = true;
                client.localReadEof = true;
                client.toRemote.clear();
                client.toLocal.clear();
                client.channelWritePending = false;
                m_forwardWritePending = false;
            }
        }

        if (client.localReadEof && client.toRemote.isEmpty()
            && !client.channelWritePending && !m_forwardWritePending && !client.channelEofSent) {
            const int eofResult = ssh_channel_send_eof(client.channel);
            if (eofResult == SSH_OK)
                client.channelEofSent = true;
            else if (eofResult != SSH_AGAIN) {
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Could not send EOF for the local forwarding channel."));
                client.socket.close();
            }
        }

        if (client.channel && !client.remoteEof && !client.localSocketFailed
            && client.toLocal.size() < SshLocalForwardPolicy::MaxBufferedBytesPerDirection
            && tickBudget > 0) {
            char buffer[4096];
            const int allowance = SshLocalForwardPolicy::allowance(
                client.toLocal.size(), qMin(tickBudget, static_cast<int>(sizeof(buffer))));
            if (allowance > 0) {
                const int received = ssh_channel_read_nonblocking(client.channel, buffer,
                    static_cast<uint32_t>(allowance), 0);
                if (received > 0) {
                    client.toLocal.append(buffer, received);
                    tickBudget -= received;
                } else if (received == SSH_EOF || ssh_channel_is_eof(client.channel)
                           || ssh_channel_is_closed(client.channel)) {
                    client.remoteEof = true;
                } else if (received == SSH_ERROR) {
                    emit localForwardError(m_activeRequestId, m_forwardId,
                        QStringLiteral("Reading from the SSH forwarding channel failed: %1")
                            .arg(libsshError(m_session)));
                    client.socket.close();
                }
            }
        }
        if (!client.toLocal.isEmpty() && client.socket.isValid() && tickBudget > 0) {
            const int amount = std::min({client.toLocal.size(), tickBudget,
                                         SshLocalForwardPolicy::MaxChannelWriteBytes});
            const auto sent = client.socket.write(client.toLocal.constData(), amount);
            if (sent.status == SshLocalForwardSocket::IoStatus::Progress) {
                client.toLocal.remove(0, sent.bytes);
                tickBudget -= sent.bytes;
            } else if (sent.status == SshLocalForwardSocket::IoStatus::Error) {
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Writing to the loopback client socket failed (%1).")
                        .arg(sent.error));
                client.socket.close();
                client.localSocketFailed = true;
                client.localReadEof = true;
                client.toRemote.clear();
                client.toLocal.clear();
            }
        }
        if (client.localSocketFailed) {
            if (client.channelWritePending && m_forwardWritePending) {
                const int flushed = ssh_blocking_flush(m_session, 0);
                if (flushed == SSH_OK) {
                    m_forwardWritePending = false;
                    client.channelWritePending = false;
                } else if (flushed == SSH_ERROR) {
                    client.channelWritePending = false;
                    m_forwardWritePending = false;
                }
            }
            if (!client.channelWritePending) {
                if (client.channel) {
                    if (ssh_is_connected(m_session)) {
                        ssh_channel_send_eof(client.channel);
                        ssh_channel_close(client.channel);
                    }
                    ssh_channel_free(client.channel);
                }
                m_forwardClients.erase(m_forwardClients.begin() + static_cast<ptrdiff_t>(index));
                --visited;
                continue;
            }
            ++index;
            continue;
        }
        if (client.remoteEof && client.toLocal.isEmpty() && client.socket.isValid()
            && !client.localWriteShutdown) {
            int error = 0;
            if (client.socket.shutdownWrite(&error))
                client.localWriteShutdown = true;
            else {
                emit localForwardError(m_activeRequestId, m_forwardId,
                    QStringLiteral("Could not half-close the loopback client write side (%1).")
                        .arg(error));
                client.socket.close();
            }
        }
        if (client.remoteEof && client.localReadEof && client.toLocal.isEmpty()
            && client.toRemote.isEmpty() && !client.channelWritePending && client.socket.isValid()) {
            client.socket.close();
            if (client.channel) {
                ssh_channel_close(client.channel);
                ssh_channel_free(client.channel);
                client.channel = nullptr;
            }
        }
        index = (index + 1) % qMax<size_t>(1, m_forwardClients.size());
    }
    m_forwardRoundRobinStart = SshLocalForwardPolicy::nextRoundRobinStart(
        first, m_forwardClients.size());
    int bufferedTotal = 0;
    for (const auto &client : m_forwardClients) {
        bufferedTotal += client.toRemote.size() + client.toLocal.size()
            + client.unacknowledgedRemoteBytes;
    }
    m_forwardBufferedBytes.store(bufferedTotal, std::memory_order_release);
    int peak = m_forwardBufferedBytesPeak.load(std::memory_order_acquire);
    while (bufferedTotal > peak
           && !m_forwardBufferedBytesPeak.compare_exchange_weak(
               peak, bufferedTotal, std::memory_order_acq_rel)) {
    }
}

void SshWorker::drainReceiveQueue()
{
    int totalRead = 0;
    char buffer[16 * 1024];
    while (totalRead < MaxWorkerRxBytesPerTick) {
        qsizetype freeBytes = 0;
        {
            QMutexLocker lock(&m_bufferMutex);
            freeBytes = MaxRxBytes - m_rx.size();
        }
        if (freeBytes <= 0)
        {
            if (m_phase == Phase::DrainingRemoteClose)
                m_remoteDrainErrorSince.invalidate();
            return;
        }
        const uint32_t capacity = static_cast<uint32_t>(qMin<qsizetype>(
            qMin<qsizetype>(sizeof(buffer), MaxWorkerRxBytesPerTick - totalRead), freeBytes));
        bool readAny = false;
        bool sawEof = false;
        bool readError = false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            const int stream = attempt == 0 ? (m_readStderrNext ? 1 : 0)
                                            : (m_readStderrNext ? 0 : 1);
            const int count = ssh_channel_read_nonblocking(m_channel, buffer, capacity, stream);
            if (count > 0) {
                {
                    QMutexLocker lock(&m_bufferMutex);
                    const qsizetype keep = qMin<qsizetype>(count, MaxRxBytes - m_rx.size());
                    if (keep > 0)
                        m_rx.append(buffer, static_cast<int>(keep));
                    m_rxDropped += count - keep;
                    if (keep < count)
                        m_incompleteRx = true;
                }
                totalRead += count;
                m_readStderrNext = stream == 0;
                readAny = true;
                if (m_phase == Phase::DrainingRemoteClose && m_remoteDrainErrorSince.isValid()) {
                    m_remoteDrainErrorSince.invalidate();
                    setProgress(QStringLiteral("Remote closed; draining final shell output…"));
                }
                break;
            }
            if (count == SSH_EOF)
                sawEof = true;
            else if (count < 0 && count != SSH_AGAIN)
                readError = true;
        }
        if (readAny)
            continue;

        if (m_phase == Phase::DrainingRemoteClose || sawEof || readError
            || ssh_channel_is_eof(m_channel) || ssh_channel_is_closed(m_channel)) {
            const int stdoutPending = ssh_channel_poll(m_channel, 0);
            const int stderrPending = ssh_channel_poll(m_channel, 1);
            const bool channelEnded = ssh_channel_is_eof(m_channel)
                || ssh_channel_is_closed(m_channel) || sawEof;
            const bool noUnreadBytes = (stdoutPending == SSH_EOF || stdoutPending == 0)
                && (stderrPending == SSH_EOF || stderrPending == 0);
            if (channelEnded && noUnreadBytes) {
                finishRemoteClose();
                return;
            }
            if (stdoutPending == SSH_ERROR || stderrPending == SSH_ERROR || readError) {
                if (m_phase != Phase::DrainingRemoteClose) {
                    fail(QStringLiteral("Reading from the SSH shell failed: %1")
                             .arg(libsshError(m_session)));
                    return;
                }
                noteRemoteDrainError();
                return;
            }
            if (m_phase != Phase::DrainingRemoteClose && channelEnded)
                beginRemoteCloseDrain();
        }
        return;
    }
}

void SshWorker::beginRemoteCloseDrain()
{
    if (m_phase == Phase::DrainingRemoteClose || m_phase == Phase::Idle)
        return;
    m_phase = Phase::DrainingRemoteClose;
    closeLocalForward(true);
    m_remoteDrainErrorSince.invalidate();
    {
        QMutexLocker lock(&m_bufferMutex);
        m_acceptWrites = false;
        m_txDiscarded += m_tx.size() + m_txAcceptedInLibssh;
        m_tx.clear();
        m_txAcceptedInLibssh = 0;
    }
    setProgress(QStringLiteral("Remote closed; draining final shell output…"));
    setState(QStringLiteral("Closing"));
}

void SshWorker::noteRemoteDrainError()
{
    if (!m_remoteDrainErrorSince.isValid()) {
        m_remoteDrainErrorSince.start();
        setProgress(QStringLiteral("Final shell output could not be read; retrying for up to 5 seconds…"));
        return;
    }
    if (m_remoteDrainErrorSince.elapsed() < RemoteDrainErrorTimeoutMs)
        return;

    fail(QStringLiteral("SSH final-output draining failed for 5 seconds. Some tail output may have been lost; its exact byte count is unknown."));
}

void SshWorker::drainTransmitQueue()
{
    if (!m_channel || !ssh_channel_is_open(m_channel))
        return;

    bool hasAcceptedData = false;
    {
        QMutexLocker lock(&m_bufferMutex);
        hasAcceptedData = m_txAcceptedInLibssh > 0;
    }
    if (hasAcceptedData) {
        const int flushResult = ssh_blocking_flush(m_session, 0);
        if (flushResult == SSH_AGAIN)
            return;
        if (flushResult != SSH_OK) {
            fail(QStringLiteral("Flushing pending SSH shell output failed: %1").arg(libsshError(m_session)));
            return;
        }
        QMutexLocker lock(&m_bufferMutex);
        m_txAcceptedInLibssh = 0;
    }

    {
        QMutexLocker lock(&m_bufferMutex);
        if (!m_tx.isEmpty()) {
            // The next batch is submitted only after libssh confirmed its prior
            // output buffer was empty in ssh_channel_flush().
        } else {
            return;
        }
    }

    QByteArray batch;
    {
        QMutexLocker lock(&m_bufferMutex);
        batch = m_tx.left(qMin<qsizetype>(m_tx.size(), MaxWritePacketBytes));
    }
    if (batch.isEmpty())
        return;

    const int accepted = ssh_channel_write(m_channel, batch.constData(),
                                           static_cast<uint32_t>(batch.size()));
    if (accepted == SSH_AGAIN || accepted == 0)
        return;
    if (accepted < 0) {
        fail(QStringLiteral("Writing to the SSH shell failed: %1").arg(libsshError(m_session)));
        return;
    }

    QMutexLocker lock(&m_bufferMutex);
    if (m_generation != m_activeRequestId || !m_acceptWrites) {
        m_txDiscarded += accepted;
        return;
    }
    const int removeCount = qMin(accepted, m_tx.size());
    m_tx.remove(0, removeCount);
    m_txAcceptedInLibssh = removeCount;
}

void SshWorker::finishRemoteClose()
{
    if (m_phase == Phase::Idle)
        return;
    closeHandles(false);
    m_phase = Phase::Idle;
    sealReceive(false);
    setState(QStringLiteral("Disconnected"));
}

void SshWorker::fail(const QString &message)
{
    const quint64 failedRequestId = m_activeRequestId;
    closeHandles(true);
    m_phase = Phase::Idle;
    sealReceive(m_cleanupUnreadBytesUnknown);
    setState(QStringLiteral("Error"));
    QString finalMessage = message;
    if (m_cleanupUnreadBytesUnknown
        && !finalMessage.contains(QStringLiteral("exact byte count is unknown"), Qt::CaseInsensitive)) {
        finalMessage += QStringLiteral(" Buffered tail output may have been lost; the exact byte count is unknown.");
    }
    emit errorOccurred(failedRequestId, finalMessage);
}

void SshWorker::cancelCurrent()
{
    closeHandles(true);
    m_phase = Phase::Idle;
    sealReceive(m_cleanupUnreadBytesUnknown);
    setState(QStringLiteral("Cancelled"));
}

void SshWorker::closeHandles(bool countUnreadRx)
{
    closeLocalForward(true);
    m_cleanupUnreadBytesUnknown = false;
    if (m_channel && countUnreadRx) {
        char buffer[16 * 1024];
        for (int stream = 0; stream < 2; ++stream) {
            int pending = ssh_channel_poll(m_channel, stream);
            if (pending < 0 && pending != SSH_AGAIN && pending != SSH_EOF) {
                m_cleanupUnreadBytesUnknown = true;
                continue;
            }
            while (pending > 0) {
                qsizetype freeBytes = 0;
                {
                    QMutexLocker lock(&m_bufferMutex);
                    freeBytes = MaxRxBytes - m_rx.size();
                }
                if (freeBytes <= 0) {
                    QMutexLocker lock(&m_bufferMutex);
                    m_rxDropped += pending;
                    m_incompleteRx = true;
                    break;
                }
                const uint32_t capacity = static_cast<uint32_t>(qMin<qsizetype>(
                    qMin<qsizetype>(sizeof(buffer), pending), freeBytes));
                const int count = ssh_channel_read_nonblocking(
                    m_channel, buffer, capacity, stream);
                if (count > 0) {
                    {
                        QMutexLocker lock(&m_bufferMutex);
                        m_rx.append(buffer, count);
                    }
                    pending -= count;
                    const int refreshed = ssh_channel_poll(m_channel, stream);
                    if (refreshed > 0) {
                        pending = refreshed;
                        continue;
                    }
                    if (refreshed == SSH_ERROR) {
                        if (pending > 0) {
                            QMutexLocker lock(&m_bufferMutex);
                            m_rxDropped += pending;
                            m_incompleteRx = true;
                        }
                        m_cleanupUnreadBytesUnknown = true;
                        break;
                    }
                    if (pending > 0) {
                        QMutexLocker lock(&m_bufferMutex);
                        m_rxDropped += pending;
                        m_incompleteRx = true;
                        m_cleanupUnreadBytesUnknown = true;
                    }
                    break;
                }
                if (count == SSH_AGAIN || count == 0 || count == SSH_EOF) {
                    if (pending > 0) {
                        QMutexLocker lock(&m_bufferMutex);
                        m_rxDropped += pending;
                        m_incompleteRx = true;
                        m_cleanupUnreadBytesUnknown = true;
                    }
                    break;
                }
                {
                    QMutexLocker lock(&m_bufferMutex);
                    m_rxDropped += pending;
                    m_incompleteRx = true;
                }
                m_cleanupUnreadBytesUnknown = true;
                break;
            }
        }
    }
    {
        QMutexLocker lock(&m_bufferMutex);
        m_acceptWrites = false;
        m_txDiscarded += m_tx.size() + m_txAcceptedInLibssh;
        m_tx.clear();
        m_txAcceptedInLibssh = 0;
    }
    wipeSecret();
    if (m_privateKey) {
        ssh_key_free(m_privateKey);
        m_privateKey = nullptr;
    }
    if (m_channel) {
        ssh_channel_close(m_channel);
        ssh_channel_free(m_channel);
        m_channel = nullptr;
    }
    if (m_session) {
        ssh_disconnect(m_session);
        ssh_free(m_session);
        m_session = nullptr;
    }
}

void SshWorker::sealReceive(bool incomplete)
{
    bool notify = false;
    bool finalIncomplete = false;
    quint64 requestId = 0;
    {
        QMutexLocker lock(&m_bufferMutex);
        m_rxSealed = true;
        if (incomplete && !m_incompleteRx)
            m_incompleteRx = true;
        finalIncomplete = m_incompleteRx;
        requestId = m_activeRequestId;
        // A close request gets a new request ID even when an earlier timer
        // already sealed the cancelled opening ID. Notify once per ID so the
        // facade cannot remain unsealed after that handoff.
        notify = m_sealNotifier.shouldNotify(requestId, finalIncomplete);
    }
    if (notify)
        emit rxSealed(requestId, finalIncomplete);
}

void SshWorker::wipeSecret()
{
    eraseBytes(&m_secret);
}

bool SshWorker::requestStillActive(quint64 requestId) const
{
    return requestId == m_activeRequestId
        && m_cancelledRequestId.load(std::memory_order_acquire) != requestId;
}
