#include "app/UiTranslation.h"
#include "PluginScan.h"
#include <condition_variable>
#include <cstring>
#include <map>
#include <windows.h>
#include <werapi.h>

namespace gocue
{
namespace
{
    constexpr auto workerId = "plugin-scan-worker";
    constexpr auto workerPrefix = "--plugin-scan-worker:"; // JUCE appends the pipe name after ':'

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
        if (outcome != Outcome::completed) connection.reset();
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
    for (const auto& type : list.getTypesForFormat (format))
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
        const auto& old = previous.at (juce::File (file));
        // A shell's installed effects can change without the shell binary changing.
        if (old.size() == 1 && ! old.front().hasSharedContainer && ! format.pluginNeedsRescanning (old.front()))
        {
            if (! old.front().isInstrument) ++effects;
            continue;
        }

        progress (1.0 - (double) (i + 1) / files.size(), format.getNameOfPluginFromIdentifier (file));
        if (crashMarker != juce::File()) crashMarker.replaceWithText (file, true, true);
        juce::OwnedArray<juce::PluginDescription> found;
        const bool loaded = list.scanAndAddFile (file, false, found, format);
        if (crashMarker != juce::File()) crashMarker.deleteFile();
        if (! loaded) continue;   // no replacement on cancellation, crash, timeout or failure to load

        for (const auto& type : old)
            if (std::none_of (found.begin(), found.end(), [&] (const auto* d) { return d->isDuplicateOf (type); }))
                list.removeType (type);
        for (const auto* type : found)
            if (! type->isInstrument) ++effects;
    }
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
    // Only a missing runtime adds a line: every attempted file keeps exactly one record otherwise.
    if (result.runtime && ! result.runtime->packages.empty())
    {
        const auto stateFile = getRuntimeMissingFile();
        auto files = readRuntimeMissingFiles (stateFile);
        files.addIfNotAlreadyThere (result.file, true);
        stateFile.replaceWithText (files.joinIntoString ("\n") + "\n", false, false, "\n");

        juce::StringArray missing;
        for (const auto& package : result.runtime->packages)
            for (const auto& evidence : package.evidence)
                missing.add (package.name + " (" + evidence.dll + juce::String::fromUTF8 (" ← ")
                             + evidence.importedBy.getFullPathName().replaceCharacters ("\r\n\t", "   ") + ")");
        const auto description = juce::String::fromUTF8 ("런타임 없음: ") + missing.joinIntoString ("; ");
        options.logFile.appendText (juce::Time::getCurrentTime().toISO8601 (true) + "\t" + result.format + "\t"
                                   + result.file.replaceCharacters ("\r\n\t", "   ") + "\t" + description + "\t"
                                   + juce::String (result.runtime->elapsedMs) + " ms\n", false, false, "\n");
    }
}

bool PluginScanWorker::isWorkerCommandLine (const juce::String& line)
{
    return line.trimStart().startsWith (workerPrefix)
        || juce::ArgumentList (workerId, line).containsOption ("--plugin-scan-worker");
}
void PluginScanWorker::suppressCrashDialogs()
{
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    WerSetFlags (WER_FAULT_REPORTING_NO_UI);
}
bool PluginScanWorker::start (const juce::String& commandLine)
{
    formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
   #if JUCE_PLUGINHOST_VST
    formats.addFormat (std::make_unique<juce::VSTPluginFormat>());
   #endif
    if (! initialiseFromCommandLine (commandLine, workerId)) return false;
    triggerAsyncUpdate();
    return true;
}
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
void PluginScanWorker::send (const juce::XmlElement& xml)
{
    const auto text = xml.toString();
    if (! sendMessageToCoordinator ({ text.toRawUTF8(), text.getNumBytesAsUTF8() })) handleConnectionLost();
}
void PluginScanWorker::handleAsyncUpdate()
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (! readySent)
    {
        juce::XmlElement ready ("READY");
        ready.setAttribute ("pid", (int) GetCurrentProcessId());
        send (ready);
        readySent = true;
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
            format->findAllTypesForFile (descriptions, file);
            for (const auto* description : descriptions) reply.addChildElement (description->createXml().release());
            reply.setAttribute ("ok", true);
            break;
        }
        send (reply);
    }
}
} // namespace gocue
