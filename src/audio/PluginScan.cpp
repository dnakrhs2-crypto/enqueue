#include "app/UiTranslation.h"
#include "PluginScan.h"
#include <condition_variable>
#include <cstring>
#include <map>
#if JUCE_MAC
 #include "audio/PluginHost.h"
 #include <CoreFoundation/CoreFoundation.h>
 #include <cerrno>
 #include <crt_externs.h>
 #include <fcntl.h>
 #include <poll.h>
 #include <spawn.h>
 #include <set>
 #include <sys/socket.h>
 #include <sys/stat.h>
 #include <sys/wait.h>
 #include <thread>
 #include <unistd.h>
#else
 #include <windows.h>
 #include <werapi.h>
#endif

namespace gocue
{
namespace
{
    constexpr auto workerId = "plugin-scan-worker";
    constexpr auto workerPrefix = "--plugin-scan-worker:"; // Windows pipe name or macOS parent PID

    juce::StringArray readRuntimeMissingFiles (const juce::File& file)
    {
        if (file == juce::File()) return {};
        juce::FileInputStream input (file);
        const auto size = input.getTotalLength();
        // This is a short path list, not the rotating scan log. Ignore damaged/oversized data.
        if (input.failedToOpen() || size <= 0 || size > 1024 * 1024) return {};
        juce::MemoryBlock data ((size_t) size);
        if (input.read (data.getData(), (int) size) != size) return {};
        const auto* bytes = static_cast<const char*> (data.getData());
        if (std::memchr (bytes, 0, (size_t) size) != nullptr
            || ! juce::CharPointer_UTF8::isValidString (bytes, (int) size)) return {};
        auto paths = juce::StringArray::fromLines (juce::String::fromUTF8 (bytes, (int) size));
        paths.removeEmptyStrings();
        for (const auto& path : paths)
            if (! juce::File::isAbsolutePath (path) || path.containsChar ('\t')) return {};
        paths.removeDuplicates (true);
        return paths;
    }

    juce::String outcomeText (const PluginScanCoordinator::Result& r)
    {
        using Outcome = PluginScanCoordinator::Outcome;
        switch (r.outcome)
        {
            case Outcome::completed: return juce::String (r.numTypes) + juce::String::fromUTF8 ("개");
            case Outcome::crashed: return juce::String::fromUTF8 ("튕김(종료 코드 0x") + juce::String::toHexString (r.exitCode) + ")";
            case Outcome::timedOut: return juce::String::fromUTF8 ("시간 초과");
            case Outcome::cancelled: return juce::String::fromUTF8 ("취소");
            case Outcome::workerFailed: return juce::String::fromUTF8 ("워커 시작/통신 실패");
        }
        return {};
    }
}

#if JUCE_MAC
namespace
{
    constexpr int workerSocket = 3;
    constexpr juce::uint32 maxFrame = 64 * 1024 * 1024;

    // JUCE can return moduleinfo.json without even opening the binary. In the
    // worker only, verify that such a bundle loads and exports a VST3 factory.
    bool canScanBundle (const juce::File& bundle)
    {
        if (! bundle.getChildFile ("Contents/Resources/moduleinfo.json").existsAsFile()
            && ! bundle.getChildFile ("Contents/moduleinfo.json").existsAsFile()) return true;
        const auto path = bundle.getFullPathName();
        const auto url = CFURLCreateFromFileSystemRepresentation (nullptr, (const UInt8*) path.toRawUTF8(),
                                                                  (CFIndex) path.getNumBytesAsUTF8(), true);
        if (url == nullptr) return false;
        const auto module = CFBundleCreate (nullptr, url);
        CFRelease (url);
        if (module == nullptr) return false;
        const juce::ScopeGuard release { [module] { CFRelease (module); } };
        return CFBundleLoadExecutableAndReturnError (module, nullptr)
            && CFBundleGetFunctionPointerForName (module, CFSTR ("GetPluginFactory")) != nullptr;
    }

    // Both ends run the same binary. Each frame has a native uint32 byte count.
    bool sendBytes (int fd, const void* data, size_t count)
    {
        auto* bytes = static_cast<const char*> (data);
        while (count > 0)
        {
            const auto n = ::send (fd, bytes, count, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            bytes += n;
            count -= (size_t) n;
        }
        return true;
    }

    bool sendFrame (int fd, const void* bytes, size_t size)
    {
        const auto length = (juce::uint32) size;
        return size <= maxFrame && sendBytes (fd, &length, sizeof (length)) && sendBytes (fd, bytes, size);
    }

    // Only the worker blocks. The single request precedes all plugin calls.
    void receiveRequestBytes (void* data, size_t count)
    {
        auto* bytes = static_cast<char*> (data);
        while (count > 0)
        {
            const auto n = ::recv (workerSocket, bytes, count, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) ::_exit (1);
            bytes += n;
            count -= (size_t) n;
        }
    }
}

class PluginScanCoordinator::Connection final
{
public:
    ~Connection()
    {
        if (socket >= 0) ::close (socket);
        if (pid != 0 && ! reap (WNOHANG))
        {
            ::kill ((pid_t) pid, SIGKILL);
            reap (0);
        }
    }

    bool launch (const juce::File& executable)
    {
        int pair[2];
        if (::socketpair (AF_UNIX, SOCK_STREAM, 0, pair) != 0) return false;
        socket = pair[0];
        const juce::ScopeGuard closeChild { [&] { ::close (pair[1]); } };
        const int enabled = 1;
        for (int fd : pair)
            if (::fcntl (fd, F_SETFD, FD_CLOEXEC) < 0
                || ::setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof (enabled)) != 0) return false;

        posix_spawn_file_actions_t actions;
        if (posix_spawn_file_actions_init (&actions) != 0) return false;
        const juce::ScopeGuard destroyActions { [&] { posix_spawn_file_actions_destroy (&actions); } };
        posix_spawnattr_t attributes;
        if (posix_spawnattr_init (&attributes) != 0) return false;
        const juce::ScopeGuard destroyAttributes { [&] { posix_spawnattr_destroy (&attributes); } };
        // Move the socket first: pair[1] may itself be a standard descriptor.
        if (posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT) != 0
            || posix_spawn_file_actions_adddup2 (&actions, pair[1], workerSocket) != 0
            || posix_spawn_file_actions_addopen (&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0
            || posix_spawn_file_actions_addopen (&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) != 0
            || posix_spawn_file_actions_addopen (&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0) return false;

        auto path = executable.getFullPathName().toStdString();
        auto argument = (workerPrefix + juce::String (::getpid())).toStdString();
        char* argv[] { path.data(), argument.data(), nullptr };
        pid_t child = 0;
        if (posix_spawn (&child, path.c_str(), &actions, &attributes, argv, *_NSGetEnviron()) != 0) return false;
        pid = (juce::uint32) child;
        return true;
    }

    bool sendRequest (const juce::String& format, const juce::String& file)
    {
        juce::MemoryOutputStream stream;
        stream.writeString (format);
        stream.writeString (file);
        return sendFrame (socket, stream.getData(), stream.getDataSize());
    }

    // A large shell can fill the socket many times. Never wait for the rest of a
    // frame here: the caller checks cancel and the per-file deadline between reads.
    std::unique_ptr<juce::XmlElement> waitForMessage()
    {
        pollfd p { socket, POLLIN, 0 };
        const int ready = ::poll (&p, 1, 20);
        if (ready < 0)
        {
            if (errno != EINTR) lost = true;
            return {};
        }
        if (ready == 0 && ! reap (WNOHANG)) return {};
        // A worker can exit with the final frame still queued on the socket.
        char chunk[32768];
        const auto n = ::recv (socket, chunk, sizeof (chunk), MSG_DONTWAIT);
        if (n <= 0)
        {
            lost = n == 0 || (errno != EINTR && (reaped || errno != EAGAIN));
            return {};
        }
        incoming.append (chunk, (size_t) n);
        juce::uint32 size;
        if (incoming.getSize() < sizeof (size)) return {};
        std::memcpy (&size, incoming.getData(), sizeof (size));
        const auto received = incoming.getSize() - sizeof (size);
        if (size == 0 || size > maxFrame || received > size) { lost = true; return {}; }
        if (received < size) return {};
        auto message = juce::parseXML (juce::String::fromUTF8 (static_cast<const char*> (incoming.getData()) + sizeof (size), (int) size));
        incoming.reset();
        lost = message == nullptr;
        return message;
    }

    bool hasExited() const { return lost; }
    juce::uint32 exitCode()
    {
        // EOF can arrive just before the kernel publishes the exit status.
        for (int i = 0; i < 20 && ! reap (WNOHANG); ++i) juce::Thread::sleep (5);
        return code;
    }
    juce::uint32 pid = 0;

private:
    bool reap (int flags)
    {
        if (reaped) return true;
        int status = 0;
        pid_t result;
        do { result = ::waitpid ((pid_t) pid, &status, flags); } while (result < 0 && errno == EINTR);
        if (result == 0) return false;
        if (result > 0)
            code = (juce::uint32) (WIFSIGNALED (status) ? 128 + WTERMSIG (status) : WEXITSTATUS (status));
        reaped = true;
        return true;
    }
    int socket = -1;
    juce::MemoryBlock incoming;
    juce::uint32 code = 0;
    bool lost = false, reaped = false;
};
#else
class PluginScanCoordinator::Connection final : private juce::InterprocessConnection,
                                               private juce::Thread
{
public:
    // JUCE ChildProcessWorker's framing and control messages (juce_ConnectedChildProcess.cpp).
    // Owning the pipe/process here allows disconnect before teardown: ChildProcessCoordinator's
    // killWorkerProcess writes to the dead pipe and can wait its full 8 s reconnect timeout.
    Connection() : InterprocessConnection (false, 0x712baf04), Thread ("Plugin scan ping") {}
    ~Connection() override
    {
        signalThreadShouldExit();
        disconnect (1000, juce::InterprocessConnection::Notify::no);
        stopThread (1000);
        if (process != nullptr)
        {
            if (WaitForSingleObject (process, 0) == WAIT_TIMEOUT)
                TerminateProcess (process, ERROR_CANCELLED);
            WaitForSingleObject (process, 5000);
        }
        if (process != nullptr) CloseHandle (process);
        if (job != nullptr) CloseHandle (job);
    }
    bool launch (const juce::File& executable)
    {
        job = CreateJobObjectW (nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job == nullptr || ! SetInformationJobObject (job, JobObjectExtendedLimitInformation, &limits, sizeof (limits)))
            return false;
        const auto pipeName = "gocue-scan-" + juce::Uuid().toString();
        if (! createPipe (pipeName, 8000)) return false;
        const auto command = executable.getFullPathName().quoted() + " " + workerPrefix + pipeName;
        std::wstring mutableCommand (command.toWideCharPointer());
        STARTUPINFOW startup {};
        startup.cb = sizeof (startup);
        PROCESS_INFORMATION info {};
        // Assign the job before any worker code runs, including a failed/hung startup.
        if (! CreateProcessW (executable.getFullPathName().toWideCharPointer(), mutableCommand.data(), nullptr, nullptr,
                              FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &info)) return false;
        process = info.hProcess;
        pid = info.dwProcessId;
        const bool assigned = AssignProcessToJobObject (job, process) != FALSE;
        const bool resumed = assigned && ResumeThread (info.hThread) != (DWORD) -1;
        CloseHandle (info.hThread);
        if (! resumed) return false;
        return startThread();
    }
    bool sendRequest (const juce::String& format, const juce::String& file)
    {
        juce::MemoryBlock block;
        juce::MemoryOutputStream stream (block, false);
        stream.writeString (format);
        stream.writeString (file);
        return send (block);
    }
    std::unique_ptr<juce::XmlElement> waitForMessage()
    {
        std::unique_lock<std::mutex> lock (mutex);
        condition.wait_for (lock, std::chrono::milliseconds (20), [this] { return message != nullptr || lost; });
        return std::move (message);
    }
    bool hasExited()
    {
        if (process != nullptr && WaitForSingleObject (process, 0) == WAIT_OBJECT_0) return true;
        const std::lock_guard<std::mutex> lock (mutex);
        return lost;
    }
    juce::uint32 exitCode() const
    {
        DWORD code = 0;
        if (process != nullptr)
        {
            WaitForSingleObject (process, 200); // pipe closure may precede the process signal
            GetExitCodeProcess (process, &code);
        }
        return code;
    }
    juce::uint32 pid = 0;

private:
    bool send (const juce::MemoryBlock& block)
    {
        const std::lock_guard<std::mutex> lock (sendMutex);
        return sendMessage (block);
    }
    void run() override
    {
        if (! send ({ "__ipc_st", 8 })) return connectionLost();
        while (! threadShouldExit())
        {
            if (! send ({ "__ipc_p_", 8 })) return connectionLost();
            wait (1000);
        }
    }
    void connectionMade() override {}
    void messageReceived (const juce::MemoryBlock& block) override
    {
        if (block.matches ("__ipc_p_", 8)) return;
        const std::lock_guard<std::mutex> lock (mutex);
        message = juce::parseXML (block.toString());
        if (message == nullptr) lost = true;
        condition.notify_one();
    }
    void connectionLost() override
    {
        const std::lock_guard<std::mutex> lock (mutex);
        lost = true;
        condition.notify_one();
    }
    HANDLE process = nullptr, job = nullptr;
    std::mutex mutex, sendMutex;
    std::condition_variable condition;
    std::unique_ptr<juce::XmlElement> message;
    bool lost = false;
};
#endif

PluginScanCoordinator::PluginScanCoordinator (Options o) : options (std::move (o)), runtimeCheck (options.runtimeCheck) {}
PluginScanCoordinator::~PluginScanCoordinator() = default;

bool PluginScanCoordinator::findPluginTypesFor (juce::AudioPluginFormat& format,
                                               juce::OwnedArray<juce::PluginDescription>& types,
                                               const juce::String& file)
{
    const auto started = juce::Time::getMillisecondCounterHiRes();
    Result result;
    result.format = format.getName();
    result.file = file;
    const auto cancelled = [this] { return shouldExit() || cancelRequested || juce::Thread::currentThreadShouldExit(); };
    const auto finish = [&] (Outcome outcome)
    {
        result.outcome = outcome;
        if (connection != nullptr) result.workerPid = connection->pid;
       #if JUCE_MAC
        connection.reset();  // one process per bundle, including CFBundle's executable cache
       #else
        if (outcome != Outcome::completed) connection.reset();
       #endif
        result.elapsedMs = (juce::int64) (juce::Time::getMillisecondCounterHiRes() - started);
        if (outcome == Outcome::crashed || outcome == Outcome::timedOut
            || (outcome == Outcome::completed && result.numTypes == 0))
            result.runtime = runtimeCheck.check (file, result.format, cancelled);
        record (result);
        // Cancellation must not permanently blacklist an innocent file.
        return outcome == Outcome::completed || outcome == Outcome::cancelled;
    };
    if (cancelled()) return finish (Outcome::cancelled);
    bool awaitingReady = connection == nullptr;
    if (awaitingReady)
    {
        connection = std::make_unique<Connection>();
        if (! connection->launch (options.executable)) return finish (Outcome::workerFailed);
    }
    else if (! connection->sendRequest (result.format, file))
    {
        result.exitCode = connection->exitCode();
        return finish (Outcome::crashed);
    }
    for (;;)
    {
        if (cancelled()) return finish (Outcome::cancelled);
        if (juce::Time::getMillisecondCounterHiRes() - started >= juce::jmax (1, options.timeoutMs))
            return finish (Outcome::timedOut);
        if (auto message = connection->waitForMessage())
        {
            if (awaitingReady)
            {
                if (! message->hasTagName ("READY") || (juce::uint32) message->getIntAttribute ("pid") != connection->pid)
                    return finish (Outcome::workerFailed);
                awaitingReady = false;
                if (! connection->sendRequest (result.format, file)) return finish (Outcome::workerFailed);
                continue;
            }
            if (! message->hasTagName ("RESULT") || ! message->getBoolAttribute ("ok")) return finish (Outcome::workerFailed);
            result.onMessageThread = message->getBoolAttribute ("messageThread");
            for (const auto* item : message->getChildIterator())
            {
                auto description = std::make_unique<juce::PluginDescription>();
                if (description->loadFromXml (*item))
                {
                    types.add (description.release());
                    ++result.numTypes;
                }
            }
            return finish (Outcome::completed);
        }
        if (connection->hasExited())
        {
            result.exitCode = connection->exitCode();
            return finish (Outcome::crashed);
        }
    }
}

void PluginScanCoordinator::scanFinished() { connection.reset(); }

#if JUCE_MAC
namespace
{
    bool isAppVst3 (const juce::String& path)
    {
        return path.startsWithChar ('/') && path.containsIgnoreCase (".app/Contents/PlugIns/VST3/");
    }

    bool isDefinitelyMissing (juce::File file)
    {
        struct stat info {};
        if (::lstat (file.getFullPathName().toRawUTF8(), &info) == 0 || errno != ENOENT) return false;

        // A whole folder may have moved. Stop at the first existing ancestor:
        // /Volumes alone, a dangling link or an access error cannot prove deletion.
        for (;;)
        {
            const auto parent = file.getParentDirectory();
            if (parent == file || parent == juce::File ("/Volumes")) return false;
            const auto* path = parent.getFullPathName().toRawUTF8();
            if (::lstat (path, &info) == 0)
            {
                if (S_ISLNK (info.st_mode) && ::stat (path, &info) != 0) return false;
                return S_ISDIR (info.st_mode);
            }
            if (errno != ENOENT) return false;
            file = parent;
        }
    }
}

void PluginScanCoordinator::removeOtherAppCopies (juce::KnownPluginList& list) const
{
    const auto& current = options.bundledDirectory;
    if (current == juce::File()) return;

    // A previous app (including an AppTranslocation mount) can still exist.
    // Only supersede classes actually registered in this app.
    const auto types = list.getTypes();
    std::set<juce::String> keys;
    for (const auto& type : types)
        if (juce::File::isAbsolutePath (type.fileOrIdentifier) && juce::File (type.fileOrIdentifier).isAChildOf (current))
            keys.insert (PluginHost::keyFor (type));

    const auto otherApp = [&] (const juce::String& path)
    {
        return isAppVst3 (path) && ! juce::File (path).isAChildOf (current);
    };
    for (const auto& type : types)
        if (otherApp (type.fileOrIdentifier) && keys.count (PluginHost::keyFor (type)) != 0)
            list.removeType (type);

    // Failed scans have no class ID. Match the bundled file name instead.
    const auto obsolete = [&] (const juce::String& path)
    {
        return otherApp (path) && path.endsWithIgnoreCase (".vst3")
            && current.getChildFile (juce::File (path).getFileName()).exists();
    };
    const auto blocked = list.getBlacklistedFiles();
    for (const auto& path : blocked)
        if (obsolete (path)) list.removeFromBlacklist (path);
    const auto file = getRuntimeMissingFile();
    auto paths = readRuntimeMissingFiles (file);
    const auto count = paths.size();
    for (int i = count; --i >= 0;)
        if (obsolete (paths[i])) paths.remove (i);
    if (paths.size() != count)
    {
        if (paths.isEmpty()) file.deleteFile();
        else file.replaceWithText (paths.joinIntoString ("\n") + "\n", false, false, "\n");
    }
}
#endif

void PluginScanCoordinator::removeType (juce::KnownPluginList& list, const juce::PluginDescription& removed)
{
    list.removeType (removed);
    for (auto type : list.getTypes())
        if (type.fileOrIdentifier == removed.fileOrIdentifier && type.pluginFormatName == removed.pluginFormatName)
        {
            type.lastFileModTime = {};   // also survives saving and reopening the catalogue
            list.addType (type);
        }
}

int PluginScanCoordinator::scanFiles (juce::KnownPluginList& list, juce::AudioPluginFormat& format,
                                      const juce::StringArray& files, const juce::File& crashMarker,
                                      std::function<void (double, const juce::String&)> progress)
{
    // JUCE may describe either the VST3 bundle or a library below Contents/x86_64-win.
    // Group by the actual scan target so changes to a shell replace just that file's classes.
    std::map<juce::File, std::vector<juce::PluginDescription>> previous;
    for (const auto& file : files) previous[juce::File (file)];
    const auto registered = list.getTypesForFormat (format);
    for (const auto& type : registered)
    {
        if (! juce::File::isAbsolutePath (type.fileOrIdentifier)) continue;
        auto file = juce::File (type.fileOrIdentifier);
        for (;;)
        {
            if (auto it = previous.find (file); it != previous.end())
            {
                it->second.push_back (type);
                break;
            }
            const auto parent = file.getParentDirectory();
            if (parent == file) break;
            file = parent;
        }
    }

    int effects = 0;
    for (int i = files.size(); --i >= 0;)
    {
        if (cancelRequested || juce::Thread::currentThreadShouldExit()) break;
        const auto& file = files[i];
        auto entry = previous.extract (juce::File (file));
        if (entry.empty()) continue;  // overlapping search paths can return the same bundle
        const auto& old = entry.mapped();
       #if JUCE_MAC
        // A WaveShell with just one product still enumerates an external installation.
        // JUCE does not set hasSharedContainer for VST3.
        if (old.size() == 1 && ! old.front().hasSharedContainer
            && ! entry.key().getFileName().startsWithIgnoreCase ("WaveShell")
            && old.front().lastFileModTime != juce::Time()
            && old.front().lastFileModTime == vst3BundleChangeTime (entry.key()))
        {
            if (! old.front().isInstrument) ++effects;
            continue;
        }
       #else
        // A shell's installed effects can change without the shell binary changing.
        if (old.size() == 1 && ! old.front().hasSharedContainer && ! format.pluginNeedsRescanning (old.front()))
        {
            if (! old.front().isInstrument) ++effects;
            continue;
        }
       #endif

        progress (1.0 - (double) (i + 1) / files.size(), format.getNameOfPluginFromIdentifier (file));
        if (crashMarker != juce::File()) crashMarker.replaceWithText (file, true, true);
        juce::OwnedArray<juce::PluginDescription> found;
        const bool loaded = list.scanAndAddFile (file, false, found, format);
        if (crashMarker != juce::File()) crashMarker.deleteFile();
        if (! loaded) continue;   // no replacement on cancellation, crash, timeout or failure to load

        for (const auto& type : old)
            if (std::none_of (found.begin(), found.end(), [&] (const auto* d) { return d->isDuplicateOf (type); }))
                list.removeType (type);
       #if JUCE_MAC
        // A shell reduced to one surviving class must still be checked next time.
        if (found.size() == 1 && (old.size() > 1 || (! old.empty() && old.front().hasSharedContainer))
            && std::any_of (old.begin(), old.end(), [&] (const auto& d) { return found[0]->isDuplicateOf (d); }))
        {
            found[0]->hasSharedContainer = true;
            list.addType (*found[0]);
        }
        // JUCE silently replaces an existing id. Persist its new version and change
        // time even if every class in the bundle kept its original id.
        if (! old.empty()) list.sendChangeMessage();
       #endif
        for (const auto* type : found)
            if (! type->isInstrument) ++effects;
    }
   #if JUCE_MAC
    if (format.getName() == "VST3" && ! cancelRequested && ! shouldExit() && ! juce::Thread::currentThreadShouldExit())
    {
        removeOtherAppCopies (list);
        // Also run after an empty search or when every remaining file was cached.
        for (const auto& type : registered)
        {
            const auto& path = type.fileOrIdentifier;
            if (path.startsWithChar ('/') && path.endsWithIgnoreCase (".vst3") && ! isAppVst3 (path)
                && ! files.contains (path) && isDefinitelyMissing (juce::File (path)))
                list.removeType (type);
        }
    }
   #endif
    list.scanFinished();
    return effects;
}

void PluginScanCoordinator::prepareForScan (juce::KnownPluginList& list, const juce::File& crashMarker)
{
    cancelRequested = false;
    list.clearBlacklistedFiles();
    clearRuntimeMissingFiles();
    if (crashMarker != juce::File()) crashMarker.deleteFile();
    const std::lock_guard<std::mutex> lock (resultsMutex);
    results.clear();
    runtimeCheck = PluginRuntimeCheck (options.runtimeCheck);
}
std::vector<PluginScanCoordinator::Result> PluginScanCoordinator::getResults() const
{
    const std::lock_guard<std::mutex> lock (resultsMutex);
    return results;
}
std::vector<PluginRuntimeResult> PluginScanCoordinator::getRuntimeResults() const
{
    std::vector<PluginRuntimeResult> diagnostics;
    for (const auto& result : getResults())
        if (result.runtime) diagnostics.push_back (*result.runtime);
    return diagnostics;
}
juce::File PluginScanCoordinator::getRuntimeMissingFile() const
{
    return options.logFile == juce::File() ? juce::File()
                                         : options.logFile.getSiblingFile ("plugin-scan-runtime-missing.txt");
}
juce::StringArray PluginScanCoordinator::getRuntimeCheckFiles (const juce::StringArray& blacklistedFiles) const
{
    auto files = blacklistedFiles;
    files.addArray (readRuntimeMissingFiles (getRuntimeMissingFile()));
    files.removeDuplicates (true);
    return files;
}
void PluginScanCoordinator::clearRuntimeMissingFiles (const juce::File& directory)
{
    const auto file = getRuntimeMissingFile();
    if (file == juce::File()) return;
    if (directory == juce::File())
        file.deleteFile();
    else if (file.existsAsFile())
    {
        auto paths = readRuntimeMissingFiles (file);
        for (int i = paths.size(); --i >= 0;)
            if (juce::File (paths[i]).isAChildOf (directory)) paths.remove (i);
        if (paths.isEmpty()) file.deleteFile();
        else file.replaceWithText (paths.joinIntoString ("\n") + "\n", false, false, "\n");
    }
}
juce::String PluginScanCoordinator::getSkippedMessage() const
{
    juce::StringArray files;
    for (const auto& result : getResults())
        if (result.outcome == Outcome::crashed || result.outcome == Outcome::timedOut)
            files.addIfNotAlreadyThere (result.file);
    if (files.isEmpty()) return {};
    for (auto& file : files) file = juce::File (file).getFileName();
    return sharedTrf ("스캔 중 튕기거나 멈춘 파일 {0}개는 건너뛰었습니다: {1}", juce::String (files.size()), files.joinIntoString (", "));
}
void PluginScanCoordinator::record (const Result& result)
{
    const std::lock_guard<std::mutex> lock (resultsMutex);
    results.push_back (result);
    if (options.logFile == juce::File()) return;
    options.logFile.getParentDirectory().createDirectory();
    if (options.logFile.getSize() > 1024 * 1024)
        options.logFile.moveFileTo (options.logFile.getSiblingFile (options.logFile.getFileName() + ".1"));
    const auto line = juce::Time::getCurrentTime().toISO8601 (true) + "\t" + result.format + "\t"
                    + result.file.replaceCharacters ("\r\n\t", "   ") + "\t" + outcomeText (result)
                    + "\t" + juce::String (result.elapsedMs) + " ms\n";
    options.logFile.appendText (line, false, false, "\n");
   #if JUCE_MAC
    if (result.runtime && result.runtime->problem != PluginRuntimeResult::Problem::none)
   #else
    // Only a missing runtime adds a line: every attempted file keeps exactly one record otherwise.
    if (result.runtime && ! result.runtime->packages.empty())
   #endif
    {
        const auto stateFile = getRuntimeMissingFile();
        auto files = readRuntimeMissingFiles (stateFile);
        files.addIfNotAlreadyThere (result.file, true);
        stateFile.replaceWithText (files.joinIntoString ("\n") + "\n", false, false, "\n");

       #if JUCE_WINDOWS
        juce::StringArray missing;
        for (const auto& package : result.runtime->packages)
            for (const auto& evidence : package.evidence)
                missing.add (package.name + " (" + evidence.dll + juce::String::fromUTF8 (" ← ")
                             + evidence.importedBy.getFullPathName().replaceCharacters ("\r\n\t", "   ") + ")");
        const auto description = juce::String::fromUTF8 ("런타임 없음: ") + missing.joinIntoString ("; ");
        options.logFile.appendText (juce::Time::getCurrentTime().toISO8601 (true) + "\t" + result.format + "\t"
                                   + result.file.replaceCharacters ("\r\n\t", "   ") + "\t" + description + "\t"
                                   + juce::String (result.runtime->elapsedMs) + " ms\n", false, false, "\n");
       #endif
    }
}

bool PluginScanWorker::isWorkerCommandLine (const juce::String& line)
{
    return line.trimStart().startsWith (workerPrefix)
        || juce::ArgumentList (workerId, line).containsOption ("--plugin-scan-worker");
}
void PluginScanWorker::suppressCrashDialogs()
{
   #if JUCE_MAC
    juce::Process::setDockIconVisible (false);
    juce::SystemStats::setApplicationCrashHandler ([] (void* signalNumber)
    {
        ::_exit (128 + (int) reinterpret_cast<intptr_t> (signalNumber));
    });
   #else
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    WerSetFlags (WER_FAULT_REPORTING_NO_UI);
   #endif
}
bool PluginScanWorker::start (const juce::String& commandLine)
{
    formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
   #if JUCE_PLUGINHOST_VST
    formats.addFormat (std::make_unique<juce::VSTPluginFormat>());
   #endif
   #if JUCE_MAC
    if (commandLine != workerPrefix + juce::String (::getppid())
        || ::fcntl (workerSocket, F_SETFD, FD_CLOEXEC) < 0) return false;
   #else
    if (! initialiseFromCommandLine (commandLine, workerId)) return false;
   #endif
    triggerAsyncUpdate();
    return true;
}
#if JUCE_WINDOWS
void PluginScanWorker::handleMessageFromCoordinator (const juce::MemoryBlock& block)
{
    const std::lock_guard<std::mutex> lock (mutex);
    pending.push (block);
    triggerAsyncUpdate();
}
void PluginScanWorker::handleConnectionLost()
{
    // Can run on the pipe thread while a plugin has hung the message thread.
    TerminateProcess (GetCurrentProcess(), 0);
}
#endif
void PluginScanWorker::send (const juce::XmlElement& xml)
{
    const auto text = xml.toString();
   #if JUCE_MAC
    if (! sendFrame (workerSocket, text.toRawUTF8(), text.getNumBytesAsUTF8())) ::_exit (1);
   #else
    if (! sendMessageToCoordinator ({ text.toRawUTF8(), text.getNumBytesAsUTF8() })) handleConnectionLost();
   #endif
}
void PluginScanWorker::handleAsyncUpdate()
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (! readySent)
    {
        juce::XmlElement ready ("READY");
       #if JUCE_MAC
        ready.setAttribute ("pid", (int) ::getpid());
       #else
        ready.setAttribute ("pid", (int) GetCurrentProcessId());
       #endif
        send (ready);
        readySent = true;
       #if JUCE_MAC
        juce::uint32 length = 0;
        receiveRequestBytes (&length, sizeof (length));
        if (length == 0 || length > maxFrame) ::_exit (1);
        juce::MemoryBlock request (length);
        receiveRequestBytes (request.getData(), length);
        pending.push (std::move (request));
        // Only one request. EOF means the coordinator died, even when a plugin is
        // blocking the message thread or running a nested event loop indefinitely.
        std::thread ([]
        {
            char byte;
            while (::recv (workerSocket, &byte, 1, 0) < 0 && errno == EINTR) {}
            ::_exit (0);
        }).detach();
       #endif
    }
    for (;;)
    {
        juce::MemoryBlock block;
        {
            const std::lock_guard<std::mutex> lock (mutex);
            if (pending.empty()) return;
            block = std::move (pending.front());
            pending.pop();
        }
        juce::MemoryInputStream stream (block, false);
        const auto formatName = stream.readString();
        const auto file = stream.readString();
        juce::XmlElement reply ("RESULT");
        reply.setAttribute ("messageThread", juce::MessageManager::getInstance()->isThisTheMessageThread());
        reply.setAttribute ("ok", false);
        for (auto* format : formats.getFormats())
        {
            if (format->getName() != formatName) continue;
            juce::OwnedArray<juce::PluginDescription> descriptions;
           #if JUCE_MAC
            const juce::File bundle (file);
            const auto changed = vst3BundleChangeTime (bundle);
            if (changed != juce::Time() && canScanBundle (bundle))
                format->findAllTypesForFile (descriptions, file);
            for (auto* description : descriptions) description->lastFileModTime = changed;
           #else
            format->findAllTypesForFile (descriptions, file);
           #endif
            for (const auto* description : descriptions) reply.addChildElement (description->createXml().release());
            reply.setAttribute ("ok", true);
            break;
        }
        send (reply);
       #if JUCE_MAC
        ::_exit (0);  // no more requests and no third-party shutdown callbacks
       #endif
    }
}
} // namespace gocue
