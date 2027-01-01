#include "AppRestart.h"
#include <limits>

#if JUCE_WINDOWS
 #include <windows.h>
#elif JUCE_MAC
 #include <cerrno>
 #include <crt_externs.h>
 #include <fcntl.h>
 #include <spawn.h>
 #include <sys/event.h>
 #include <unistd.h>
#endif

namespace gocue::livemix
{
std::optional<std::uint32_t> restartAfterPid (const juce::String& commandLine)
{
    const juce::ArgumentList args ("LiveMix", commandLine);
    std::optional<std::uint32_t> pid;
    for (int i = 0; i < args.size(); ++i)
    {
        if (args[i].text != "--restart-after") continue;
        if (pid || ++i >= args.size()) return std::nullopt;
        const auto value = args[i].text;
        if (value.isEmpty() || value.length() > 10 || ! value.containsOnly ("0123456789"))
            return std::nullopt;
        const auto number = value.getLargeIntValue();
        if (number <= 0 || number > (std::numeric_limits<std::uint32_t>::max)()) return std::nullopt;
        pid = static_cast<std::uint32_t> (number);
    }
    return pid;
}

void waitForRestartParent (const juce::String& commandLine)
{
   #if JUCE_WINDOWS
    if (const auto pid = restartAfterPid (commandLine); pid && *pid != GetCurrentProcessId())
        if (const auto process = OpenProcess (SYNCHRONIZE, FALSE, *pid))
        {
            WaitForSingleObject (process, 20000);
            CloseHandle (process);
        }
   #elif JUCE_MAC
    // Only the process that spawned this copy. If it has already exited we
    // have been reparented. Wait before JUCE tests its single-instance lock.
    const auto pid = restartAfterPid (commandLine);
    if (! pid || *pid != static_cast<std::uint32_t> (getppid()))
        return;

    const int queue = kqueue();
    struct kevent change {}, exited {};
    EV_SET (&change, *pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
    int result;
    do
    {
        result = kevent (queue, &change, 1, &exited, 1, nullptr);
    }
    while (result < 0 && errno == EINTR);
    if (queue >= 0)
        close (queue);
    if ((result < 1 || (exited.flags & EV_ERROR) != 0) && *pid == static_cast<std::uint32_t> (getppid()))
        _exit (1); // a failed wait must never start a second mixer
   #else
    juce::ignoreUnused (commandLine);
   #endif
}

bool launchRestart (bool safeMode)
{
   #if ! JUCE_MAC
    juce::ignoreUnused (safeMode);
   #endif
   #if JUCE_WINDOWS
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    return exe.startAsProcess ("--restart-after " + juce::String ((juce::int64) GetCurrentProcessId()));
   #elif JUCE_MAC
    // Execute this binary directly, including on a translocated volume.
    // LaunchServices would send an open request back to the old instance.
    auto path = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().toStdString();
    auto parent = std::to_string (getpid());
    char wait[] = "--restart-after", safe[] = "--safe-mode";
    char* args[] { path.data(), wait, parent.data(), safeMode ? safe : nullptr, nullptr };
    // Keep fd 0 available as stdin. JUCE treats a lock file opened on fd 0 as a failed lock.
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init (&actions) != 0)
        return false;
    const juce::ScopeGuard destroyActions { [&] { posix_spawn_file_actions_destroy (&actions); } };
    if (posix_spawn_file_actions_addopen (&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0
        || posix_spawn_file_actions_addopen (&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) != 0
        || posix_spawn_file_actions_addopen (&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0)
        return false;
    posix_spawnattr_t attributes;
    if (posix_spawnattr_init (&attributes) != 0)
        return false;
    pid_t child = 0;
    const bool launched = posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0
                       && posix_spawn (&child, path.c_str(), &actions, &attributes, args, *_NSGetEnviron()) == 0;
    posix_spawnattr_destroy (&attributes);
    return launched;
   #else
    return false;
   #endif
}
}
