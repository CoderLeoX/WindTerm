#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <QtGlobal>

#include "SshLocalForwardSocket.h"
#include "SshLocalForwardPolicy.h"

#include <algorithm>
#include <cstring>

namespace {
int lastSocketError()
{
#ifdef Q_OS_WIN
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool isWouldBlock(int error)
{
#ifdef Q_OS_WIN
    return error == WSAEWOULDBLOCK;
#else
    return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
#endif
}
}

SshLocalForwardTcpServer::~SshLocalForwardTcpServer()
{
    for (qintptr descriptor : m_pending)
        SshLocalForwardSocket::closeDescriptor(descriptor);
}

bool SshLocalForwardTcpServer::takePendingDescriptor(qintptr *descriptor)
{
    if (!descriptor || m_pending.empty())
        return false;
    *descriptor = m_pending.front();
    m_pending.erase(m_pending.begin());
    return true;
}

void SshLocalForwardTcpServer::incomingConnection(qintptr descriptor)
{
    if (!SshLocalForwardPolicy::canQueueAcceptedDescriptor(static_cast<int>(m_pending.size()))
        || !SshLocalForwardSocket::setNonBlocking(descriptor)) {
        ++m_rejected;
        SshLocalForwardSocket::closeDescriptor(descriptor);
        return;
    }
#if defined(SO_NOSIGPIPE)
    const int enabled = 1;
    (void)setsockopt(static_cast<int>(descriptor), SOL_SOCKET, SO_NOSIGPIPE,
                     reinterpret_cast<const char *>(&enabled), sizeof(enabled));
#endif
    m_pending.push_back(descriptor);
    m_pendingHighWater = qMax(m_pendingHighWater, static_cast<int>(m_pending.size()));
}

SshLocalForwardSocket::SshLocalForwardSocket(qintptr descriptor)
    : m_descriptor(descriptor)
{
}

SshLocalForwardSocket::~SshLocalForwardSocket()
{
    close();
}

SshLocalForwardSocket::SshLocalForwardSocket(SshLocalForwardSocket &&other) noexcept
    : m_descriptor(other.m_descriptor)
{
    other.m_descriptor = -1;
}

SshLocalForwardSocket &SshLocalForwardSocket::operator=(SshLocalForwardSocket &&other) noexcept
{
    if (this != &other) {
        close();
        m_descriptor = other.m_descriptor;
        other.m_descriptor = -1;
    }
    return *this;
}

bool SshLocalForwardSocket::isValid() const
{
#ifdef Q_OS_WIN
    return m_descriptor != static_cast<qintptr>(INVALID_SOCKET);
#else
    return m_descriptor >= 0;
#endif
}

quint16 SshLocalForwardSocket::peerPort() const
{
    if (!isValid())
        return 0;
    sockaddr_storage peer{};
#ifdef Q_OS_WIN
    int length = sizeof(peer);
    if (getpeername(static_cast<SOCKET>(m_descriptor),
                    reinterpret_cast<sockaddr *>(&peer), &length) == SOCKET_ERROR)
        return 0;
#else
    socklen_t length = sizeof(peer);
    if (getpeername(static_cast<int>(m_descriptor),
                    reinterpret_cast<sockaddr *>(&peer), &length) != 0)
        return 0;
#endif
    if (peer.ss_family == AF_INET)
        return ntohs(reinterpret_cast<const sockaddr_in *>(&peer)->sin_port);
    if (peer.ss_family == AF_INET6)
        return ntohs(reinterpret_cast<const sockaddr_in6 *>(&peer)->sin6_port);
    return 0;
}

SshLocalForwardSocket::IoResult SshLocalForwardSocket::read(char *destination, int capacity)
{
    if (!isValid() || !destination || capacity <= 0)
        return {IoStatus::Error, 0, 0};
#ifdef Q_OS_WIN
    const int count = recv(static_cast<SOCKET>(m_descriptor), destination, capacity, 0);
    if (count > 0)
        return {IoStatus::Progress, count, 0};
    if (count == 0)
        return {IoStatus::EndOfStream, 0, 0};
#else
    const ssize_t count = recv(static_cast<int>(m_descriptor), destination,
                               static_cast<size_t>(capacity), 0);
    if (count > 0)
        return {IoStatus::Progress, static_cast<int>(count), 0};
    if (count == 0)
        return {IoStatus::EndOfStream, 0, 0};
#endif
    const int error = lastSocketError();
    return isWouldBlock(error) ? IoResult{IoStatus::WouldBlock, 0, error}
                               : IoResult{IoStatus::Error, 0, error};
}

SshLocalForwardSocket::IoResult SshLocalForwardSocket::write(const char *source, int length)
{
    if (!isValid() || !source || length <= 0)
        return {IoStatus::Error, 0, 0};
#ifdef Q_OS_WIN
    const int count = send(static_cast<SOCKET>(m_descriptor), source, length, 0);
    if (count > 0)
        return {IoStatus::Progress, count, 0};
    if (count == 0)
        return {IoStatus::WouldBlock, 0, 0};
#else
    int flags = 0;
#if defined(MSG_NOSIGNAL)
    flags |= MSG_NOSIGNAL;
#endif
    const ssize_t count = send(static_cast<int>(m_descriptor), source,
                               static_cast<size_t>(length), flags);
    if (count > 0)
        return {IoStatus::Progress, static_cast<int>(count), 0};
    if (count == 0)
        return {IoStatus::WouldBlock, 0, 0};
#endif
    const int error = lastSocketError();
    return isWouldBlock(error) ? IoResult{IoStatus::WouldBlock, 0, error}
                               : IoResult{IoStatus::Error, 0, error};
}

bool SshLocalForwardSocket::shutdownWrite(int *error)
{
    return shutdownWriteDescriptor(m_descriptor, error);
}

bool SshLocalForwardSocket::shutdownWriteDescriptor(qintptr descriptor, int *error)
{
#ifdef Q_OS_WIN
    if (descriptor == static_cast<qintptr>(INVALID_SOCKET)) {
#else
    if (descriptor < 0) {
#endif
        if (error) *error = 0;
        return false;
    }
#ifdef Q_OS_WIN
    const int result = shutdown(static_cast<SOCKET>(descriptor), SD_SEND);
    if (result == SOCKET_ERROR) {
#else
    const int result = shutdown(static_cast<int>(descriptor), SHUT_WR);
    if (result != 0) {
#endif
        if (error) *error = lastSocketError();
        return false;
    }
    if (error) *error = 0;
    return true;
}

void SshLocalForwardSocket::close()
{
    if (!isValid())
        return;
    closeDescriptor(m_descriptor);
    m_descriptor = -1;
}

bool SshLocalForwardSocket::setNonBlocking(qintptr descriptor, int *error)
{
#ifdef Q_OS_WIN
    u_long enabled = 1;
    const int result = ioctlsocket(static_cast<SOCKET>(descriptor), FIONBIO, &enabled);
    if (result == SOCKET_ERROR) {
#else
    const int flags = fcntl(static_cast<int>(descriptor), F_GETFL, 0);
    const int result = flags < 0 ? -1 : fcntl(static_cast<int>(descriptor), F_SETFL, flags | O_NONBLOCK);
    if (result < 0) {
#endif
        if (error) *error = lastSocketError();
        return false;
    }
    if (error) *error = 0;
    return true;
}

void SshLocalForwardSocket::closeDescriptor(qintptr descriptor)
{
#ifdef Q_OS_WIN
    if (descriptor != static_cast<qintptr>(INVALID_SOCKET))
        closesocket(static_cast<SOCKET>(descriptor));
#else
    if (descriptor >= 0)
        ::close(static_cast<int>(descriptor));
#endif
}
