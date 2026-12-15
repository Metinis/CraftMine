#ifndef CRAFTMINE_SOCKETS_H
#define CRAFTMINE_SOCKETS_H
#pragma once

// The differences between the sockets of Windows and those of macOS and Linux.
// Include it before anything that includes windows.h.

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <string>
#include <system_error>

namespace sockets {
#ifdef _WIN32
    using Handle = SOCKET;
    constexpr Handle NONE = INVALID_SOCKET;
    constexpr int SEND_FLAGS = 0;
    constexpr int SHUT_BOTH = SD_BOTH;

    // Windows wants to be asked before the first socket.
    inline bool start() {
        static const bool started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        return started;
    }
    inline int lastError() { return WSAGetLastError(); }
    inline bool interrupted() { return lastError() == WSAEINTR; }
    inline bool connecting(const int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS; }
    constexpr int TIMED_OUT = WSAETIMEDOUT;
    inline void close(const Handle s) { closesocket(s); }
    inline void setBlocking(const Handle s, const bool blocking) {
        u_long nonBlocking = blocking ? 0 : 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
    }
    // True once the connection is made or has failed.
    inline bool waitConnected(const Handle s, const int milliseconds) {
        // WSAPoll() misses failed connections on older versions of Windows.
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval timeout{0, milliseconds * 1000};
        return select(0, nullptr, &writable, &failed, &timeout) > 0;
    }
#else
    using Handle = int;
    constexpr Handle NONE = -1;
#ifdef MSG_NOSIGNAL
    constexpr int SEND_FLAGS = MSG_NOSIGNAL; // see configure()
#else
    constexpr int SEND_FLAGS = 0;
#endif
    constexpr int SHUT_BOTH = SHUT_RDWR;

    inline bool start() { return true; }
    inline int lastError() { return errno; }
    inline bool interrupted() { return errno == EINTR; }
    inline bool connecting(const int error) { return error == EINPROGRESS; }
    constexpr int TIMED_OUT = ETIMEDOUT;
    inline void close(const Handle s) { ::close(s); }
    inline void setBlocking(const Handle s, const bool blocking) {
        const int flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK);
    }
    inline bool waitConnected(const Handle s, const int milliseconds) {
        pollfd p{s, POLLOUT, 0};
        return poll(&p, 1, milliseconds) > 0;
    }
#endif

    inline void setOption(const Handle s, const int level, const int option, const int value) {
        setsockopt(s, level, option, reinterpret_cast<const char*>(&value), sizeof(value));
    }

    inline void configure(const Handle s) {
#ifdef SO_NOSIGPIPE
        // Writing to a connection the other side closed must not kill the game with SIGPIPE.
        // (Linux has a flag for each send instead.)
        setOption(s, SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
        setOption(s, IPPROTO_TCP, TCP_NODELAY, 1); // many small position packets
    }

    inline std::string describe(const int error) { return std::system_category().message(error); }
}

#endif //CRAFTMINE_SOCKETS_H
