#pragma once

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
#else
 #include <arpa/inet.h>
 #include <fcntl.h>
 #include <netdb.h>
 #include <sys/socket.h>
 #include <unistd.h>
#endif

namespace gocue::livemix::collab::net
{
#if defined (_WIN32)
using Socket = SOCKET;
using Length = int;
constexpr Socket invalid = INVALID_SOCKET;
struct Runtime
{
    Runtime() { WSADATA data {}; ready = WSAStartup (MAKEWORD (2, 2), &data) == 0; }
    ~Runtime() { if (ready) WSACleanup(); }
    bool ready;
};
inline void closeSocket (Socket s) { closesocket (s); }
inline bool nonblocking (Socket s)
{
    u_long value = 1;
    return ioctlsocket (s, FIONBIO, &value) == 0;
}
#else
using Socket = int;
using Length = socklen_t;
constexpr Socket invalid = -1;
struct Runtime { static constexpr bool ready = true; };
inline void closeSocket (Socket s) { ::close (s); }
inline bool nonblocking (Socket s)
{
    const auto flags = fcntl (s, F_GETFL);
    return flags != -1 && fcntl (s, F_SETFL, flags | O_NONBLOCK) == 0
                       && fcntl (s, F_SETFD, FD_CLOEXEC) == 0;
}
#endif

inline sockaddr_in ipv4 (int port = 0, bool loopback = false)
{
    sockaddr_in addr {};
   #if defined (__APPLE__)
    addr.sin_len = sizeof (addr);
   #endif
    addr.sin_family = AF_INET;
    addr.sin_port = htons ((unsigned short) port);
    addr.sin_addr.s_addr = htonl (loopback ? INADDR_LOOPBACK : INADDR_ANY);
    return addr;
}
}
