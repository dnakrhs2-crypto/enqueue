#pragma once
#include "CollabSocket.h"
#if defined (_WIN32)
 #include <mswsock.h>
#endif
#include "CollabProtocol.h"
#include <cstring>

namespace gocue::tests::collabtest
{
namespace net = livemix::collab::net;
// Read the TTL of the received datagram from the IP control message.
struct UdpPeer
{
    UdpPeer()
    {
        if (! runtime.ready) return;
        socket = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        auto local = net::ipv4 (0, true);
        if (bind (socket, (const sockaddr*) &local, sizeof (local)) != 0) return;
        net::Length size = sizeof (local); getsockname (socket, (sockaddr*) &local, &size); port = ntohs (local.sin_port);
        size = sizeof (defaultTtl);
        if (getsockopt (socket, IPPROTO_IP, IP_TTL, (char*) &defaultTtl, &size) != 0) return;
        const int enabled = 1;
        if (setsockopt (socket, IPPROTO_IP, IP_RECVTTL, (const char*) &enabled, sizeof (enabled)) != 0) return;
       #if JUCE_WINDOWS
        GUID id = WSAID_WSARECVMSG; DWORD bytes = 0;
        if (WSAIoctl (socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof (id), &receiveMessage,
                      sizeof (receiveMessage), &bytes, nullptr, nullptr) != 0) return;
       #endif
        ready = net::nonblocking (socket);
    }
    ~UdpPeer() { if (socket != net::invalid) net::closeSocket (socket); }
    bool receive (livemix::collab::Kind kind, int& ttl)
    {
        if (! ready) return false;
        using namespace livemix::collab;
        std::array<uint8_t, maxDatagram> data {};
       #if JUCE_WINDOWS
        alignas (WSACMSGHDR) char control[WSA_CMSG_SPACE (sizeof (DWORD))] {};
        WSABUF buffer { (ULONG) data.size(), (char*) data.data() };
        sockaddr_in from {};
        WSAMSG message {}; message.name = (sockaddr*) &from; message.namelen = sizeof (from);
        message.lpBuffers = &buffer; message.dwBufferCount = 1; message.Control = { sizeof (control), control };
        DWORD bytes = 0;
        if (receiveMessage (socket, &message, &bytes, nullptr, nullptr) != 0) return false;
       #else
        alignas (cmsghdr) unsigned char control[CMSG_SPACE (sizeof (int))] {};
        iovec buffer { data.data(), data.size() };
        msghdr message {};
        message.msg_iov = &buffer; message.msg_iovlen = 1;
        message.msg_control = control; message.msg_controllen = sizeof (control);
        const auto bytes = recvmsg (socket, &message, 0);
        if (bytes <= 0 || (message.msg_flags & (MSG_CTRUNC | MSG_TRUNC))) return false;
       #endif
        Header h; const uint8_t* payload = nullptr;
        if (! readPacket (data.data(), bytes, h, payload) || h.kind != kind) return false;
        ttl = -1;
       #if JUCE_WINDOWS
        for (auto* c = WSA_CMSG_FIRSTHDR (&message); c != nullptr; c = WSA_CMSG_NXTHDR (&message, c))
            if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TTL)
            {
                DWORD value = 0; std::memcpy (&value, WSA_CMSG_DATA (c), sizeof (value)); ttl = (int) value;
            }
       #else
        for (auto* c = CMSG_FIRSTHDR (&message); c != nullptr; c = CMSG_NXTHDR (&message, c))
            if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_RECVTTL && c->cmsg_len >= CMSG_LEN (1))
                ttl = *CMSG_DATA (c); // Darwin supplies one unsigned byte.
       #endif
        return true;
    }
    void send (int portTo, livemix::collab::Header h, const uint8_t* payload = nullptr)
    {
        using namespace livemix::collab;
        std::array<uint8_t, maxDatagram> data {};
        const auto size = writePacket (data.data(), data.size(), h, payload);
        auto to = net::ipv4 (portTo, true);
        sendto (socket, (const char*) data.data(), (int) size, 0, (const sockaddr*) &to, sizeof (to));
    }
    net::Runtime runtime;
    net::Socket socket = net::invalid;
   #if JUCE_WINDOWS
    LPFN_WSARECVMSG receiveMessage = nullptr;
   #endif
    int port = 0, defaultTtl = 0;
    bool ready = false;
};
}
