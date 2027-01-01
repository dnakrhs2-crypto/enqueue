#include "RecordingRecovery.h"
#if JUCE_MAC
 #include <cerrno>
 #include <cstring>
 #include <fcntl.h>
 #include <unistd.h>
#endif

namespace gocue::livemix::recording
{
#if JUCE_MAC
// JUCE's buffered POSIX flush drops the short byte count when write() succeeds only in part.
// Keep the exclusive descriptor and verify each block before publishing any checkpoint.
RecordingRecovery::Stream::Stream(const juce::File& path, std::uint64_t limit) : budget(limit)
{
    handle = ::open(path.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (handle < 0) fail(errno);
}
RecordingRecovery::Stream::Stream(const juce::File& path, bool& result) : Stream(path)
{
    status = &result;
    result = ok();
}
RecordingRecovery::Stream::~Stream() { close(); }
bool RecordingRecovery::Stream::fail(int code)
{
    if (!firstError) firstError = code;
    if (status) *status = false;
    return false;
}
bool RecordingRecovery::Stream::write(const void* data, std::size_t n)
{
    // Keep the error latched but let JUCE seek and finish the WAV header after a disk-full write.
    if (n > budget - bytes) return fail(EIO);
    if (n == 0) return true;
    ssize_t done;
    do { done = ::write(handle, data, n); } while (done < 0 && errno == EINTR);
    if (done < 0) return fail(errno);
    if (static_cast<std::size_t>(done) != n)
    {
        // Retrying a short write at the file size limit can raise SIGXFSZ.
        // Discard a partial append, never truncate a WAV header rewrite.
        if (done > 0 && position == length) ::ftruncate(handle, position);
        return fail(EIO);
    }
    position += done;
    bytes += n;
    length = std::max(length, position);
    return true;
}
juce::int64 RecordingRecovery::Stream::getPosition() { return position; }
bool RecordingRecovery::Stream::setPosition(juce::int64 p)
{
    if (::lseek(handle, p, SEEK_SET) < 0) return fail(errno);
    position = p;
    return true;
}
void RecordingRecovery::Stream::flush()
{
    if (handle < 0) return;
    while (::fsync(handle) != 0)
        if (errno != EINTR) { fail(errno); break; }
}
void RecordingRecovery::Stream::close()
{
    if (handle < 0) return;
    flush();
    if (::close(handle) != 0) fail(errno);
    handle = -1;
}
bool RecordingRecovery::Stream::ok() const { return firstError == 0; }
juce::String RecordingRecovery::Stream::error() const
{
    return firstError ? juce::String::fromUTF8(std::strerror(firstError)) : juce::String();
}
#else
RecordingRecovery::Stream::Stream(const juce::File& path, std::uint64_t limit)
    : file(path, 65536), budget(limit) { failed = !file.openedOk(); }
bool RecordingRecovery::Stream::write(const void* data, std::size_t n)
{
    if (failed || n > budget - bytes) { failed = true; return false; }
    bytes += n;
    if (!file.write(data, n)) failed = true;
    return ok();
}
void RecordingRecovery::Stream::flush() { file.flush(); failed = failed || file.getStatus().failed(); }
juce::int64 RecordingRecovery::Stream::getPosition() { return file.getPosition(); }
bool RecordingRecovery::Stream::setPosition(juce::int64 p)
{
    if (!file.setPosition(p)) failed = true;
    return ok();
}
bool RecordingRecovery::Stream::ok() const { return !failed && file.getStatus().wasOk(); }
juce::String RecordingRecovery::Stream::error() const
{
    return file.getStatus().failed() ? file.getStatus().getErrorMessage() : (failed ? "file write/seek failed" : "");
}
#endif
std::unique_ptr<juce::OutputStream> RecordingRecovery::borrow(Stream& stream)
{
    struct Borrowed final : juce::OutputStream
    {
        explicit Borrowed(Stream& s) : source(s) {}
        bool write(const void* p, std::size_t n) override { return source.write(p, n); }
        void flush() override { source.flush(); }
        juce::int64 getPosition() override { return source.getPosition(); }
        bool setPosition(juce::int64 p) override { return source.setPosition(p); }
        Stream& source;
    };
    return std::make_unique<Borrowed>(stream);
}
bool RecordingRecovery::checkpoint(Stream& stream, std::uint64_t frames)
{
    stream.flush();
    if (!stream.ok()) return false;
    completed = frames;
    return true;
}
bool RecordingRecovery::finish(Stream& stream, std::uint64_t frames)
{
   #if JUCE_MAC
    stream.close();
   #endif
    return checkpoint(stream, frames);
}
}
