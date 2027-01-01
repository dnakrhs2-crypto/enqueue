#pragma once

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <atomic>
 #include <cerrno>
 #include <fcntl.h>
 #include <poll.h>
 #include <unistd.h>
#endif

namespace gocue::livemix::collab
{
// Auto-reset event with one waiter. The producer may be the device callback.
class WakeEvent
{
public:
    WakeEvent (const WakeEvent&) = delete;
    WakeEvent& operator= (const WakeEvent&) = delete;

   #if defined (_WIN32)
    WakeEvent() : handle (CreateEventW (nullptr, FALSE, FALSE, nullptr)) {}
    ~WakeEvent() { if (valid()) CloseHandle (handle); }
    bool valid() const noexcept { return handle != nullptr; }
    void signal() noexcept { if (valid()) SetEvent (handle); }
    void wait (WakeEvent* audio, int ms)
    {
        HANDLE events[] { handle, audio != nullptr ? audio->handle : nullptr };
        WaitForMultipleObjects (events[1] != nullptr ? 2 : 1, events, FALSE, (DWORD) ms);
    }
private:
    HANDLE handle;
   #else
    WakeEvent()
    {
        int fds[2];
        if (::pipe (fds) != 0) return;
        for (int fd : fds)
        {
            const int flags = fcntl (fd, F_GETFL);
            if (flags == -1 || fcntl (fd, F_SETFL, flags | O_NONBLOCK) == -1
                || fcntl (fd, F_SETFD, FD_CLOEXEC) == -1)
            {
                ::close (fds[0]); ::close (fds[1]);
                return;
            }
        }
        reader = fds[0]; writer = fds[1];
    }
    ~WakeEvent() { if (valid()) { ::close (writer); ::close (reader); } }
    bool valid() const noexcept { return reader >= 0; }
    void signal() noexcept
    {
        // Only the first producer writes. At most one byte outstanding, even
        // when audio is running with no transport attached.
        if (! valid() || pending.exchange (true, std::memory_order_release)) return;
        const char byte = 1;
        ssize_t n;
        do { n = ::write (writer, &byte, 1); } while (n < 0 && errno == EINTR);
    }
    void wait (WakeEvent* audio, int ms)
    {
        pollfd events[] { { reader, POLLIN, 0 }, { audio != nullptr ? audio->reader : -1, POLLIN, 0 } };
        if (::poll (events, audio != nullptr ? 2 : 1, ms) <= 0) return;
        if (events[0].revents & POLLIN) consume();
        if (events[1].revents & POLLIN) audio->consume();
    }
    bool waitForSocket (int socket)
    {
        pollfd events[] { { reader, POLLIN, 0 }, { socket, POLLIN, 0 } };
        if (::poll (events, 2, -1) <= 0) return false;
        if (events[0].revents & POLLIN) { consume(); return false; }
        return (events[1].revents & (POLLIN | POLLERR)) != 0;
    }
private:
    void consume()
    {
        char byte;
        // Re-arm before draining queues. Include everything published while
        // the byte was pending, even if a producer skipped its write.
        if (::read (reader, &byte, 1) == 1) pending.exchange (false, std::memory_order_acquire);
    }
    static_assert (std::atomic<bool>::is_always_lock_free);
    std::atomic<bool> pending { false };
    int reader = -1, writer = -1;
   #endif
};
}
