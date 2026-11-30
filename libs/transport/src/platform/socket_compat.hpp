#pragma once

// Platform compatibility shim for transport sockets (folded in from P2).
//
// The standalone library has its own platform layer (transport must be portable to
// Android on its own, without depending on lib/wingman's src/platform/): it unifies
// Winsock/POSIX socket header hygiene, handle types, error codes, and send/receive
// primitives so transport's public headers and implementation need no platform #ifdefs.
// Spec: docs/platform-abstraction-design.md §8.4, "standalone library thin layer".

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h> // tcp_keepalive / SIO_KEEPALIVE_VALS
#include <cstddef>

// Windows.h macro pollution (GetMessage/min/max, etc.) can clobber method names;
// clear those macros alongside including Winsock
#ifdef Get
#undef Get
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace wingman::transport {

using SocketType = SOCKET;

// Windows has no POSIX ssize_t (MSVC only occasionally provides it under CRT macro
// variations); same semantics as POSIX: return type of send/recv primitives (<0 error, 0 peer closed)
using ssize_t = std::ptrdiff_t;

#ifndef INVALID_SOCKET_VALUE
#define INVALID_SOCKET_VALUE INVALID_SOCKET
#endif
#ifndef SOCKET_ERROR_VALUE
#define SOCKET_ERROR_VALUE SOCKET_ERROR
#endif

// One-time Winsock initialization per process (no-op on POSIX)
inline void ensureWinsock() {
    static bool initialized = false;
    if (!initialized) {
        WSADATA wsaData;
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0) {
            initialized = true;
        }
    }
}

// Unified close: first shutdown to wake a blocked recv() (see StreamChannel::disconnect),
// then release the handle
inline void closeSocketCompat(SocketType socket) {
    shutdown(socket, SD_BOTH);
    closesocket(socket);
}

// Send/receive primitives: unified ssize_t semantics (<0 error, 0 peer closed)
inline ssize_t sendCompat(SocketType socket, const void* data, size_t size) {
    return ::send(socket, static_cast<const char*>(data),
                  static_cast<int>(size), 0);
}

inline ssize_t recvCompat(SocketType socket, void* buffer, size_t size) {
    return ::recv(socket, static_cast<char*>(buffer),
                  static_cast<int>(size), 0);
}

inline int lastSocketError() {
    return WSAGetLastError();
}

inline bool isWouldBlock(int error) {
    return error == WSAEWOULDBLOCK;
}

// SO_KEEPALIVE plus parameters (best effort)
inline void setTcpKeepAlive(SocketType socket, int idleSecs, int intervalSecs, int /*count*/) {
    tcp_keepalive keepalive{};
    keepalive.onoff = 1;
    keepalive.keepalivetime = static_cast<ULONG>(idleSecs) * 1000;
    keepalive.keepaliveinterval = static_cast<ULONG>(intervalSecs) * 1000;
    DWORD bytesReturned = 0;
    WSAIoctl(socket, SIO_KEEPALIVE_VALS, &keepalive, sizeof(keepalive),
             nullptr, 0, &bytesReturned, nullptr, nullptr);
}

} // namespace wingman::transport

#else // POSIX

#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <cerrno>

namespace wingman::transport {

using SocketType = int;

#ifndef INVALID_SOCKET_VALUE
#define INVALID_SOCKET_VALUE (-1)
#endif
#ifndef SOCKET_ERROR_VALUE
#define SOCKET_ERROR_VALUE (-1)
#endif

inline void ensureWinsock() {}

inline void closeSocketCompat(SocketType socket) {
    shutdown(socket, SHUT_RDWR);
    close(socket);
}

inline ssize_t sendCompat(SocketType socket, const void* data, size_t size) {
    return ::send(socket, data, size, 0);
}

inline ssize_t recvCompat(SocketType socket, void* buffer, size_t size) {
    return ::recv(socket, buffer, size, 0);
}

inline int lastSocketError() {
    return errno;
}

inline bool isWouldBlock(int error) {
    return error == EWOULDBLOCK || error == EAGAIN;
}

inline void setTcpKeepAlive(SocketType socket, int idleSecs, int intervalSecs, int count) {
    int flag = 1;
    setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE,
               reinterpret_cast<const char*>(&flag), sizeof(flag));
#ifdef TCP_KEEPIDLE
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPIDLE,
               reinterpret_cast<const char*>(&idleSecs), sizeof(int));
#endif
#ifdef TCP_KEEPINTVL
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPINTVL,
               reinterpret_cast<const char*>(&intervalSecs), sizeof(int));
#endif
#ifdef TCP_KEEPCNT
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPCNT,
               reinterpret_cast<const char*>(&count), sizeof(int));
#endif
}

} // namespace wingman::transport

#endif // Winsock / POSIX
