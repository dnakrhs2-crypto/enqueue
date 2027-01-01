#include "Localisation.h"
#include "ObsPluginInstaller.h"

#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <copyfile.h>
#include <ftw.h>
#include <libproc.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#else
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#endif
#include <atomic>
#include <vector>

namespace gocue::livemix
{
namespace
{
    using Result = ObsPluginInstaller::Result;
    using Roots = ObsPluginInstaller::Roots;
    juce::String failure (const juce::String& reason) { return trf ("OBS 플러그인을 설치하지 못했습니다: {0}", reason); }

   #if JUCE_MAC
    juce::File installedPlugin (const Roots& roots)
    {
        return roots.programData.getChildFile ("obs-studio/plugins/livemix-obs.plugin");
    }

    // Read the on-disk plist every time. CFBundle caches the old version across a swap.
    juce::uint64 bundleVersion (const juce::File& bundle, bool plugin)
    {
        juce::MemoryBlock bytes;
        if (bundle == juce::File() || ! bundle.getChildFile ("Contents/Info.plist").loadFileAsData (bytes)) return 0;
        auto data = CFDataCreateWithBytesNoCopy (nullptr, static_cast<const UInt8*> (bytes.getData()),
                                                 (CFIndex) bytes.getSize(), kCFAllocatorNull);
        if (data == nullptr) return 0;
        auto plist = CFPropertyListCreateWithData (nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
        CFRelease (data);
        if (plist == nullptr) return 0;
        juce::String version;
        if (CFGetTypeID (plist) == CFDictionaryGetTypeID())
        {
            auto dict = static_cast<CFDictionaryRef> (plist);
            const auto matches = [dict] (CFStringRef key, CFStringRef expected)
            {
                auto value = CFDictionaryGetValue (dict, key);
                return value != nullptr && CFEqual (value, expected);
            };
            auto value = CFDictionaryGetValue (dict, CFSTR ("CFBundleShortVersionString"));
            char text[64];
            if ((! plugin || (matches (CFSTR ("CFBundleIdentifier"), CFSTR ("com.gomtwigim.livemix-obs"))
                              && matches (CFSTR ("CFBundleExecutable"), CFSTR ("livemix-obs"))))
                && value != nullptr && CFGetTypeID (value) == CFStringGetTypeID()
                && CFStringGetCString (static_cast<CFStringRef> (value), text, sizeof (text), kCFStringEncodingUTF8))
                version = juce::String::fromUTF8 (text);
        }
        CFRelease (plist);
        const auto parts = juce::StringArray::fromTokens (version, ".", "");
        if (parts.size() < 2 || parts.size() > 4) return 0;
        juce::uint64 result = 0;
        for (int i = 0; i < parts.size(); ++i)
        {
            if (parts[i].isEmpty() || ! parts[i].containsOnly ("0123456789") || parts[i].length() > 5
                || parts[i].getIntValue() > 65535) return 0;
            result |= juce::uint64 (parts[i].getIntValue()) << (48 - i * 16);
        }
        return result;
    }

    bool completePlugin (const juce::File& bundle)
    {
        if (bundle.isSymbolicLink() || ! bundle.getChildFile ("Contents/MacOS/livemix-obs").existsAsFile()) return false;
        for (const auto* locale : { "en-US.ini", "ko-KR.ini" })
            if (! bundle.getChildFile ("Contents/Resources/locale").getChildFile (locale).existsAsFile()) return false;
        const auto path = bundle.getFullPathName();
        auto url = CFURLCreateFromFileSystemRepresentation (nullptr, (const UInt8*) path.toRawUTF8(),
                                                             (CFIndex) path.getNumBytesAsUTF8(), true);
        if (url == nullptr) return false;
        SecStaticCodeRef code = nullptr;
        const auto status = SecStaticCodeCreateWithPath (url, kSecCSDefaultFlags, &code);
        CFRelease (url);
        if (status != errSecSuccess) return false;
        const bool valid = SecStaticCodeCheckValidity (code, kSecCSCheckAllArchitectures, nullptr) == errSecSuccess;
        CFRelease (code);
        return valid;
    }

    juce::uint64 fileVersion (const juce::File& image)
    {
        return bundleVersion (image.getParentDirectory().getParentDirectory().getParentDirectory(), false);
    }

    std::vector<RunningObsDetector::Process> runningObsProcesses()
    {
        std::vector<RunningObsDetector::Process> processes;
        const auto user = getuid();
        const int bytes = proc_listpids (PROC_UID_ONLY, user, nullptr, 0);
        if (bytes <= 0) return processes;
        std::vector<pid_t> pids (size_t (bytes) / sizeof (pid_t) + 16);
        const int count = proc_listpids (PROC_UID_ONLY, user, pids.data(), int (pids.size() * sizeof (pid_t)));
        for (int i = 0; i < count / int (sizeof (pid_t)); ++i)
        {
            const auto pid = pids[(size_t) i];
            char name[64], path[PROC_PIDPATHINFO_MAXSIZE];
            if (proc_name (pid, name, sizeof (name)) <= 0 || std::strcmp (name, "OBS") != 0
                || proc_pidpath (pid, path, sizeof (path)) <= 0) continue;
            const auto image = juce::String::fromUTF8 (path);
            proc_bsdinfo info {};
            if (image.endsWith ("/Contents/MacOS/OBS")
                && proc_pidinfo (pid, PROC_PIDTBSDINFO, 0, &info, sizeof (info)) == int (sizeof (info)))
                processes.push_back ({ juce::File (image), (juce::uint32) pid,
                                       info.pbi_start_tvsec * 1000000 + info.pbi_start_tvusec });
        }
        return processes;
    }

    juce::String processCommandLine (const RunningObsDetector::Process&) { return {}; } // No portable mode on macOS.
   #else
    constexpr auto dllName = "livemix-obs.dll";

    juce::String windowsError (DWORD error)
    {
        wchar_t* text = nullptr;
        FormatMessageW (FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        nullptr, error, 0, reinterpret_cast<wchar_t*> (&text), 0, nullptr);
        const auto description = text != nullptr ? juce::String (text).trim() : juce::String();
        LocalFree (text);
        return description + " (Windows " + juce::String (error) + ")";
    }

    Result fileFailure (DWORD error, const juce::File& file, juce::String& message)
    {
        message = failure (file.getFullPathName() + ": " + windowsError (error));
        return error == ERROR_ACCESS_DENIED || error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_WRITE_PROTECT
                   ? Result::needsElevation : Result::failed;
    }

    juce::uint64 fileVersion (const juce::File& file)
    {
        const auto path = file.getFullPathName();
        DWORD unused = 0;
        const auto size = GetFileVersionInfoSizeW (path.toWideCharPointer(), &unused);
        if (size == 0) return 0;
        std::vector<BYTE> bytes (size);
        if (! GetFileVersionInfoW (path.toWideCharPointer(), 0, size, bytes.data())) return 0;
        void* info = nullptr;
        UINT length = 0;
        if (! VerQueryValueW (bytes.data(), L"\\", &info, &length) || length < sizeof (VS_FIXEDFILEINFO)) return 0;
        const auto& version = *static_cast<const VS_FIXEDFILEINFO*> (info);
        if (version.dwSignature != 0xfeef04bd) return 0;
        return (static_cast<juce::uint64> (version.dwFileVersionMS) << 32) | version.dwFileVersionLS;
    }

    juce::File pluginRoot (const Roots& roots) { return roots.programData.getChildFile ("obs-studio/plugins/livemix-obs"); }
    juce::File legacyDll (const Roots& roots) { return pluginRoot (roots).getChildFile ("bin/64bit/livemix-obs.dll"); }
    juce::File modernDll (const Roots& roots) { return pluginRoot (roots).getChildFile (dllName); }
    juce::File targetDll (const Roots& roots, int major) { return major >= 33 ? modernDll (roots) : legacyDll (roots); }

    juce::Array<juce::File> bundledLocales (const Roots& roots)
    {
        return roots.bundledPlugin.getChildFile ("data/locale").findChildFiles (juce::File::findFiles, false, "*.ini");
    }

    bool localesPresent (const Roots& roots, const juce::Array<juce::File>& locales)
    {
        if (locales.isEmpty()) return false;
        for (const auto& file : locales)
            if (! pluginRoot (roots).getChildFile ("data/locale").getChildFile (file.getFileName()).existsAsFile()) return false;
        return true;
    }

    // Unlike File::createDirectory, this retains the original Win32 error for the UAC decision.
    DWORD createDirectory (const juce::File& directory)
    {
        if (directory.isDirectory()) return ERROR_SUCCESS;
        const auto parent = directory.getParentDirectory();
        if (parent == directory) return ERROR_PATH_NOT_FOUND;
        const auto error = createDirectory (parent);
        if (error != ERROR_SUCCESS) return error;
        if (CreateDirectoryW (directory.getFullPathName().toWideCharPointer(), nullptr)) return ERROR_SUCCESS;
        const auto lastError = GetLastError();
        return lastError == ERROR_ALREADY_EXISTS && directory.isDirectory() ? ERROR_SUCCESS : lastError;
    }

    juce::File uniqueSibling (const juce::File& file, const char* suffix)
    {
        static std::atomic<juce::uint32> sequence { 0 };
        const auto number = (static_cast<juce::uint64> (GetCurrentProcessId()) << 32) | ++sequence;
        return file.getSiblingFile (file.getFileName() + suffix + juce::String (number));
    }

    DWORD renameAside (const juce::File& file, juce::File& aside)
    {
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            auto candidate = uniqueSibling (file, ".old-");
            // Never replace another retired DLL, including one still mapped by OBS.
            if (MoveFileExW (file.getFullPathName().toWideCharPointer(), candidate.getFullPathName().toWideCharPointer(), MOVEFILE_WRITE_THROUGH))
            {
                aside = candidate;
                return ERROR_SUCCESS;
            }
            const auto error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) return error;
        }
        return ERROR_FILE_EXISTS;
    }

    void cleanupOldDlls (const Roots& roots)
    {
        for (const auto& file : { legacyDll (roots), modernDll (roots) })
            for (const auto& old : file.getParentDirectory().findChildFiles (juce::File::findFiles, false, "livemix-obs.dll.old-*"))
                DeleteFileW (old.getFullPathName().toWideCharPointer()); // a still-mapped file may need another attempt later
    }

    struct Transaction
    {
        struct Change
        {
            juce::File destination, staged, previous;
            bool dll = false, published = false;
        };
        std::vector<Change> changes;

        ~Transaction()
        {
            for (const auto& change : changes)
                if (change.staged != juce::File()) DeleteFileW (change.staged.getFullPathName().toWideCharPointer());
        }

        DWORD stage (const Roots& roots, const juce::File& source, const juce::File& destination, bool dll)
        {
            auto error = createDirectory (destination.getParentDirectory());
            if (error != ERROR_SUCCESS) return error;
            for (int attempt = 0; attempt < 100; ++attempt)
            {
                auto temporary = uniqueSibling (destination, ".tmp-");
                error = roots.copyFile ? roots.copyFile (source, temporary)
                                      : CopyFileW (source.getFullPathName().toWideCharPointer(), temporary.getFullPathName().toWideCharPointer(), TRUE)
                                            ? ERROR_SUCCESS : GetLastError();
                if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) continue;
                if (error != ERROR_SUCCESS)
                {
                    DeleteFileW (temporary.getFullPathName().toWideCharPointer()); // CopyFile may have left partial bytes
                    return error;
                }
                changes.push_back ({ destination, temporary, {}, dll, false });
                return ERROR_SUCCESS;
            }
            return ERROR_FILE_EXISTS;
        }

        bool rollback()
        {
            bool ok = true;
            for (auto i = changes.rbegin(); i != changes.rend(); ++i)
            {
                if (i->published) ok &= DeleteFileW (i->destination.getFullPathName().toWideCharPointer()) != FALSE;
                if (i->previous != juce::File())
                    ok &= MoveFileExW (i->previous.getFullPathName().toWideCharPointer(), i->destination.getFullPathName().toWideCharPointer(),
                                       MOVEFILE_WRITE_THROUGH) != FALSE;
            }
            return ok;
        }
    };

    juce::File registryObsDirectory (REGSAM view)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW (HKEY_LOCAL_MACHINE, L"SOFTWARE\\OBS Studio", 0, KEY_READ | view, &key) != ERROR_SUCCESS) return {};
        DWORD bytes = 0;
        constexpr DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
        juce::File result;
        if (RegGetValueW (key, nullptr, nullptr, flags, nullptr, nullptr, &bytes) == ERROR_SUCCESS && bytes > 0)
        {
            std::vector<wchar_t> value (bytes / sizeof (wchar_t) + 1, 0);
            if (RegGetValueW (key, nullptr, nullptr, flags, nullptr, value.data(), &bytes) == ERROR_SUCCESS)
            {
                auto path = juce::String (value.data()).trim().unquoted();
                if (juce::File::isAbsolutePath (path)) result = juce::File (path);
            }
        }
        RegCloseKey (key);
        return result;
    }

    juce::uint64 processCreationTime (HANDLE process)
    {
        FILETIME created {}, exited {}, kernel {}, user {};
        if (! GetProcessTimes (process, &created, &exited, &kernel, &user)) return 0;
        return (juce::uint64 (created.dwHighDateTime) << 32) | created.dwLowDateTime;
    }

    juce::String processCommandLine (const RunningObsDetector::Process& info)
    {
        using QueryProcess = NTSTATUS (NTAPI*) (HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
        static const auto query = reinterpret_cast<QueryProcess> (GetProcAddress (GetModuleHandleW (L"ntdll.dll"), "NtQueryInformationProcess"));
        if (query == nullptr) return {};
        HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid);
        if (process == nullptr) return {};
        juce::String result;
        if (processCreationTime (process) == info.creationTime)
        {
            constexpr auto commandLineInformation = static_cast<PROCESSINFOCLASS> (60); // Windows 8.1+
            ULONG bytes = 0;
            query (process, commandLineInformation, nullptr, 0, &bytes);
            if (bytes >= sizeof (UNICODE_STRING) && bytes <= 1024 * 1024)
            {
                std::vector<unsigned char> storage (bytes);
                if (query (process, commandLineInformation, storage.data(), bytes, &bytes) >= 0)
                {
                    const auto& text = *reinterpret_cast<const UNICODE_STRING*> (storage.data());
                    const auto begin = reinterpret_cast<uintptr_t> (storage.data());
                    const auto end = begin + storage.size();
                    const auto buffer = reinterpret_cast<uintptr_t> (text.Buffer);
                    if (buffer >= begin + sizeof (UNICODE_STRING) && buffer <= end
                        && text.Length <= end - buffer && text.Length % sizeof (wchar_t) == 0)
                        result = juce::String (text.Buffer, text.Length / sizeof (wchar_t));
                }
            }
        }
        CloseHandle (process);
        return result;
    }

    std::vector<RunningObsDetector::Process> runningObsProcesses()
    {
        std::vector<RunningObsDetector::Process> processes;
        HANDLE snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return processes;
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof (entry);
        for (BOOL found = Process32FirstW (snapshot, &entry); found; found = Process32NextW (snapshot, &entry))
        {
            if (_wcsicmp (entry.szExeFile, L"obs64.exe") != 0) continue;
            HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (process == nullptr) continue;
            std::vector<wchar_t> path (32768);
            DWORD length = static_cast<DWORD> (path.size());
            if (QueryFullProcessImageNameW (process, 0, path.data(), &length))
            {
                auto image = juce::String (path.data());
                if (image.startsWith ("\\\\?\\")) image = image.substring (4);
                const auto created = processCreationTime (process);
                if (created != 0 && juce::File (image).getFileName().equalsIgnoreCase ("obs64.exe"))
                    processes.push_back ({ juce::File (image), entry.th32ProcessID, created });
            }
            CloseHandle (process);
        }
        CloseHandle (snapshot);
        return processes;
    }

    bool obsRunningIn (const juce::File& directory)
    {
        for (const auto& process : runningObsProcesses())
            if (process.image.isAChildOf (directory)) return true;
        return false;
    }
   #endif
}

bool ObsPluginInstaller::RunningObs::needsUpdate() const noexcept
{
    return version != 0 && version < ((juce::uint64 (31) << 48) | (juce::uint64 (1) << 32));
}

juce::String ObsPluginInstaller::RunningObs::versionString() const
{
    auto text = juce::String (int (version >> 48)) + "." + juce::String (int ((version >> 32) & 0xffff))
        + "." + juce::String (int ((version >> 16) & 0xffff));
    if ((version & 0xffff) != 0) text += "." + juce::String (int (version & 0xffff));
    return text;
}

ObsPluginInstaller::RunningObs ObsPluginInstaller::runningObsInfo (const juce::File& image, juce::uint64 version, const juce::String& commandLine)
{
    RunningObs info { image, version, false };
   #if JUCE_MAC
    juce::ignoreUnused (commandLine);
   #else
    if (commandLine.isNotEmpty())
    {
        int count = 0;
        if (auto** arguments = CommandLineToArgvW (commandLine.toWideCharPointer(), &count))
        {
            for (int i = 1; i < count; ++i)
                info.portable |= _wcsicmp (arguments[i], L"--portable") == 0 || _wcsicmp (arguments[i], L"-p") == 0;
            LocalFree (arguments);
        }
    }
    const auto root = image.getParentDirectory().getParentDirectory().getParentDirectory();
    for (const auto* marker : { "portable_mode", "obs_portable_mode", "portable_mode.txt", "obs_portable_mode.txt" })
        info.portable |= root.getChildFile (marker).existsAsFile();
   #endif
    return info;
}

RunningObsDetector::RunningObsDetector (ProcessQuery processQuery, VersionQuery versionQuery, CommandLineQuery commandLineQuery)
    : processes (processQuery ? std::move (processQuery) : runningObsProcesses),
      version (versionQuery ? std::move (versionQuery) : fileVersion),
      commandLine (commandLineQuery ? std::move (commandLineQuery) : processCommandLine)
{
}

const std::vector<ObsPluginInstaller::RunningObs>& RunningObsDetector::scan (double nowMs)
{
    if (nowMs < nextScan) return running;
    nextScan = nowMs + 2000.0;
    running.clear();
    std::map<ProcessKey, ObsPluginInstaller::RunningObs> active;
    for (const auto& process : processes())
    {
        const auto& image = process.image;
        const ProcessKey key { process.pid, process.creationTime };
        auto cached = byProcess.find (key);
        if (cached == byProcess.end())
            cached = byProcess.emplace (key, ObsPluginInstaller::runningObsInfo (image, version (image), commandLine (process))).first;
        running.push_back (cached->second);
        active.emplace (key, cached->second);
    }
    byProcess = std::move (active);
    return running;
}

ObsPluginInstaller::Roots ObsPluginInstaller::systemRoots()
{
    Roots roots;
   #if JUCE_MAC
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    roots.programData = home.getChildFile ("Library/Application Support");
    roots.bundledPlugin = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                             .getChildFile ("Contents/PlugIns/OBS/livemix-obs.plugin");
    roots.obsInstallDir = juce::File ("/Applications/OBS.app");
    if (! roots.obsInstallDir.isDirectory()) roots.obsInstallDir = home.getChildFile ("Applications/OBS.app");
    roots.isObsRunning = [] { return ! runningObsProcesses().empty(); };
   #else
    wchar_t* commonData = nullptr;
    if (SUCCEEDED (SHGetKnownFolderPath (FOLDERID_ProgramData, KF_FLAG_DONT_VERIFY, nullptr, &commonData)))
    {
        roots.programData = juce::File (juce::String (commonData));
        CoTaskMemFree (commonData);
    }
    else
        roots.programData = juce::File (juce::SystemStats::getEnvironmentVariable ("ProgramData", "C:\\ProgramData"));

    const auto native = registryObsDirectory (KEY_WOW64_64KEY);
    const auto wow = registryObsDirectory (KEY_WOW64_32KEY);
    roots.obsInstallDir = juce::File ("C:\\Program Files\\obs-studio");
    for (const auto& directory : { native, wow })
        if (directory != juce::File() && directory.getChildFile ("bin/64bit/obs64.exe").existsAsFile())
        {
            roots.obsInstallDir = directory;
            break;
        }
    roots.bundledPlugin = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory()
                             .getChildFile ("obs-plugin/livemix-obs");
    roots.isObsRunning = [directory = roots.obsInstallDir] { return obsRunningIn (directory); };
   #endif
    return roots;
}

#if JUCE_MAC
int ObsPluginInstaller::obsMajorVersion (const Roots& roots)
{
    return static_cast<int> (bundleVersion (roots.obsInstallDir, false) >> 48);
}

bool ObsPluginInstaller::isInstalledAndCurrent (const Roots& roots)
{
    const auto version = bundleVersion (roots.bundledPlugin, true);
    if (! version || roots.programData == juce::File()) return false;
    const auto target = installedPlugin (roots);
    return bundleVersion (target, true) >= version && completePlugin (target);
}

ObsPluginInstaller::Result ObsPluginInstaller::install (const Roots& roots, juce::String& message)
{
    const auto& source = roots.bundledPlugin;
    if (source == juce::File() || ! source.isDirectory())
    {
        message = failure (tr ("LiveMix에 포함된 플러그인 파일을 찾지 못했습니다. LiveMix를 다시 설치해 주세요."));
        return Result::noBundledFiles;
    }
    const auto version = bundleVersion (source, true);
    if (! version)
    {
        message = failure (tr ("포함된 플러그인의 버전 정보를 읽지 못했습니다."));
        return Result::failed;
    }
    auto fail = [&message] (const juce::File& file, int error)
    {
        message = failure (file.getFullPathName() + ": " + juce::String::fromUTF8 (std::strerror (error)));
        return Result::failed;
    };
    if (! completePlugin (source) || roots.programData == juce::File()) return fail (source, EINVAL);
    const auto target = installedPlugin (roots);
    const auto parent = target.getParentDirectory();
    if (target.isSymbolicLink() || parent.isSymbolicLink() || parent.getParentDirectory().isSymbolicLink())
        return fail (target, ELOOP);
    const bool replace = target.exists();
    if (replace)
    {
        const auto installed = bundleVersion (target, true);
        if (! installed) return fail (target, EEXIST); // Unknown bundle or unrelated user data.
        if (installed >= version && completePlugin (target))
        {
            message = tr ("OBS 플러그인이 이미 설치되어 있습니다.");
            return Result::alreadyCurrent;
        }
        if (installed > version) return fail (target, EINVAL);
    }

    if (const auto result = parent.createDirectory(); result.failed())
    {
        message = failure (parent.getFullPathName() + ": " + result.getErrorMessage());
        return Result::failed;
    }
    // Stage next to the destination. A single same-volume swap publishes the complete
    // signed bundle and leaves the old one at our temporary path, even with OBS open.
    const auto staging = parent.getChildFile (".livemix-" + juce::Uuid().toString());
    if (::mkdir (staging.getFullPathName().toRawUTF8(), 0700) != 0) return fail (staging, errno);
    const juce::ScopeGuard cleanup { [&] { staging.deleteRecursively(); } };
    const auto copy = staging.getChildFile (target.getFileName());
    const auto copyPath = copy.getFullPathName();
    const int error = roots.copyFile ? (int) roots.copyFile (source, copy)
        : copyfile (source.getFullPathName().toRawUTF8(), copyPath.toRawUTF8(), nullptr,
                    COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_EXCL | COPYFILE_NOFOLLOW) == 0 ? 0 : errno;
    if (error != 0) return fail (target, error);

    // macOS can propagate the app's download marker even when copyfile omits xattrs.
    // Only prepare the private copy of our verified bundled plugin, including its root.
    const auto prepareEntry = [] (const char* path, const struct stat*, int type, struct FTW*)
    {
        if (type == FTW_DNR || type == FTW_NS) return EIO;
        if (::removexattr (path, "com.apple.quarantine", XATTR_NOFOLLOW) == 0 || errno == ENOATTR) return 0;
        return errno;
    };
    const int status = ::nftw (copyPath.toRawUTF8(), prepareEntry, 16, FTW_PHYS);
    if (status != 0) return fail (target, status < 0 ? errno : status);
    if (bundleVersion (copy, true) != version || ! completePlugin (copy)) return fail (target, EIO);
    const bool running = roots.isObsRunning && roots.isObsRunning();
    if (renamex_np (copyPath.toRawUTF8(), target.getFullPathName().toRawUTF8(), replace ? RENAME_SWAP : RENAME_EXCL) != 0)
        return fail (target, errno);
    message = running ? tr ("OBS 플러그인을 설치했습니다. OBS를 다시 시작하면 연결됩니다.")
                      : tr ("OBS 플러그인을 설치했습니다. OBS를 켜고 소스(+)에서 'LiveMix'를 추가하세요.");
    return running ? Result::installedRestartObs : Result::installed;
}
#else
int ObsPluginInstaller::obsMajorVersion (const Roots& roots)
{
    return static_cast<int> (fileVersion (roots.obsInstallDir.getChildFile ("bin/64bit/obs64.exe")) >> 48);
}

bool ObsPluginInstaller::isInstalledAndCurrent (const Roots& roots)
{
    const auto version = fileVersion (roots.bundledPlugin.getChildFile (dllName));
    if (version == 0) return false;
    const auto major = obsMajorVersion (roots);
    const auto other = major >= 33 ? legacyDll (roots) : modernDll (roots);
    return fileVersion (targetDll (roots, major)) >= version && ! other.exists()
           && localesPresent (roots, bundledLocales (roots));
}

ObsPluginInstaller::Result ObsPluginInstaller::install (const Roots& roots, juce::String& message)
{
    const bool running = roots.isObsRunning && roots.isObsRunning();
    if (! running) cleanupOldDlls (roots);
    const auto bundle = roots.bundledPlugin.getChildFile (dllName);
    const auto locales = bundledLocales (roots);
    if (! bundle.existsAsFile() || locales.isEmpty())
    {
        message = failure (tr ("LiveMix에 포함된 플러그인 파일을 찾지 못했습니다. LiveMix를 다시 설치해 주세요."));
        return Result::noBundledFiles;
    }
    const auto version = fileVersion (bundle);
    if (version == 0)
    {
        message = failure (tr ("포함된 플러그인의 버전 정보를 읽지 못했습니다."));
        return Result::failed;
    }
    const auto major = obsMajorVersion (roots);
    const auto target = targetDll (roots, major);
    const auto other = major >= 33 ? legacyDll (roots) : modernDll (roots);
    const bool updateDll = fileVersion (target) < version;
    if (! updateDll && ! other.exists() && localesPresent (roots, locales))
    {
        message = tr ("OBS 플러그인이 이미 설치되어 있습니다.");
        return Result::alreadyCurrent;
    }

    // Prepare EVERY byte before retiring either active layout. A denied locale copy cannot strand the old DLL.
    Transaction transaction;
    if (updateDll)
    {
        const auto error = transaction.stage (roots, bundle, target, true);
        if (error != ERROR_SUCCESS) return fileFailure (error, target, message);
    }
    for (const auto& locale : locales)
    {
        const auto destination = pluginRoot (roots).getChildFile ("data/locale").getChildFile (locale.getFileName());
        if (! updateDll && destination.existsAsFile()) continue;
        const auto error = transaction.stage (roots, locale, destination, false);
        if (error != ERROR_SUCCESS) return fileFailure (error, destination, message);
    }
    if (other.exists()) transaction.changes.push_back ({ other, {}, {}, true, false });

    auto abort = [&] (Result result)
    {
        if (! transaction.rollback())
        {
            message = failure (trf ("기존 파일을 복원하지 못했습니다. OBS를 종료하고 다시 시도해 주세요. 보관 파일: {0}", pluginRoot (roots).getFullPathName()));
            return Result::failed;
        }
        return result;
    };

    for (auto& change : transaction.changes)
    {
        if (! change.destination.exists()) continue;
        const auto error = renameAside (change.destination, change.previous);
        if (error != ERROR_SUCCESS)
        {
            if (change.dll)
            {
                message = tr ("OBS가 예전 플러그인을 쓰고 있어 바꾸지 못했습니다. OBS를 종료한 뒤 다시 눌러 주세요.");
                return abort (Result::obsBusyCloseIt);
            }
            return abort (fileFailure (error, change.destination, message));
        }
    }
    for (auto& change : transaction.changes)
    {
        if (change.staged == juce::File()) continue; // only removing the other layout
        if (! MoveFileExW (change.staged.getFullPathName().toWideCharPointer(), change.destination.getFullPathName().toWideCharPointer(), MOVEFILE_WRITE_THROUGH))
            return abort (fileFailure (GetLastError(), change.destination, message));
        change.staged = {};
        change.published = true;
    }
    for (const auto& change : transaction.changes)
        if (change.previous != juce::File() && (! change.dll || ! running))
            DeleteFileW (change.previous.getFullPathName().toWideCharPointer());

    message = major == 0 ? tr ("OBS를 찾지 못했습니다. OBS를 설치하면 바로 쓸 수 있게 플러그인을 넣어 두었습니다.")
            : running ? tr ("OBS 플러그인을 설치했습니다. OBS를 다시 시작하면 연결됩니다.")
                      : tr ("OBS 플러그인을 설치했습니다. OBS를 켜고 소스(+)에서 'LiveMix'를 추가하세요.");
    return running ? Result::installedRestartObs : Result::installed;
}

#endif

bool ObsPluginInstaller::isInstallCommandLine (const juce::String& commandLine)
{
    const juce::ArgumentList args ("LiveMix", commandLine);
    for (int i = 0; i < args.size(); ++i)
        if (args[i].text == "--install-obs-plugin") return true;
    return false;
}

const char* ObsPluginInstaller::resultName (Result result)
{
    switch (result)
    {
        case Result::alreadyCurrent: return "alreadyCurrent";
        case Result::installed: return "installed";
        case Result::installedRestartObs: return "installedRestartObs";
        case Result::needsElevation: return "needsElevation";
        case Result::obsBusyCloseIt: return "obsBusyCloseIt";
        case Result::noBundledFiles: return "noBundledFiles";
        case Result::failed: return "failed";
    }
    return "failed";
}

juce::File ObsPluginInstaller::resultFile (const juce::String& commandLine)
{
    const juce::ArgumentList args ("LiveMix", commandLine);
    for (int i = 0; i < args.size(); ++i)
        if (args[i].text == "--result")
            return i + 1 < args.size() && juce::File::isAbsolutePath (args[i + 1].text)
                ? juce::File (args[i + 1].text) : juce::File();
    return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("LiveMix/obs-install-result.txt");
}

juce::String ObsPluginInstaller::elevatedCommandLine (const juce::File& report)
{
    return "--install-obs-plugin --elevated-helper --ui-language=" + juce::String (languageCode (currentLanguage()))
        + " --result " + report.getFullPathName().quoted();
}

ObsPluginInstaller::Result ObsPluginInstaller::runInstallCommandLine (const juce::String& commandLine, const Roots& roots,
    juce::String& message, bool& reported, const std::function<Result (juce::String&)>& elevate)
{
    const juce::ArgumentList args ("LiveMix", commandLine);
    bool allowElevation = false, elevatedHelper = false;
    for (int i = 0; i < args.size(); ++i)
    {
        allowElevation |= args[i].text == "--allow-elevation";
        elevatedHelper |= args[i].text == "--elevated-helper";
    }
    auto result = install (roots, message);
    if (result == Result::needsElevation && allowElevation && ! elevatedHelper)
        result = elevate (message);
    reported = writeResult (resultFile (commandLine), result, message);
    return result;
}

bool ObsPluginInstaller::writeResult (const juce::File& file, Result result, const juce::String& message)
{
    if (file == juce::File()) return false;
    if (file.getParentDirectory().createDirectory().failed()) return false;
    const auto line = juce::String (resultName (result)) + "\t" + message.replaceCharacters ("\r\n\t", "   ") + "\n";
    return file.replaceWithData (line.toRawUTF8(), line.getNumBytesAsUTF8());
}

ObsPluginInstaller::Result ObsPluginInstaller::readResult (const juce::File& file, juce::String& message)
{
    message = failure (tr ("설치 결과를 읽지 못했습니다. 다시 시도해 주세요."));
    if (! file.existsAsFile() || file.getSize() > 65536) return Result::failed;
    const auto line = file.loadFileAsString().trimEnd();
    const auto tab = line.indexOfChar ('\t');
    if (tab <= 0 || tab == line.length() - 1 || line.containsAnyOf ("\r\n")) return Result::failed;
    for (auto result : { Result::alreadyCurrent, Result::installed, Result::installedRestartObs, Result::needsElevation,
                         Result::obsBusyCloseIt, Result::noBundledFiles, Result::failed })
        if (line.substring (0, tab) == resultName (result))
        {
            message = line.substring (tab + 1);
            return result;
        }
    return Result::failed;
}

ObsPluginInstaller::Result ObsPluginInstaller::installElevated (juce::String& message)
{
   #if JUCE_MAC
    return install (systemRoots(), message); // Only the current user's OBS directory is supported.
   #else
    // The caller owns a unique reply file even when runas uses another administrator's TEMP.
    const juce::TemporaryFile reply (".obs-install-result.txt");
    const auto report = reply.getFile();
    if (! writeResult (report, Result::failed, tr ("설치 결과를 받지 못했습니다.")))
        return fileFailure (GetLastError(), report, message);

    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
    const auto parameters = elevatedCommandLine (report);
    const auto com = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    SHELLEXECUTEINFOW execute {};
    execute.cbSize = sizeof (execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    execute.lpVerb = L"runas";
    execute.lpFile = exe.toWideCharPointer();
    execute.lpParameters = parameters.toWideCharPointer();
    execute.nShow = SW_HIDE;
    const bool launched = ShellExecuteExW (&execute) != FALSE;
    const auto launchError = GetLastError();
    if (SUCCEEDED (com)) CoUninitialize();
    if (! launched)
    {
        if (launchError == ERROR_CANCELLED)
        {
            message = tr ("설치를 취소했습니다");
            return Result::needsElevation;
        }
        return fileFailure (launchError, juce::File (exe), message);
    }
    if (execute.hProcess == nullptr)
    {
        message = failure (tr ("설치 프로세스를 기다릴 수 없습니다."));
        return Result::failed;
    }
    const auto waited = WaitForSingleObject (execute.hProcess, INFINITE);
    const auto waitError = GetLastError();
    CloseHandle (execute.hProcess);
    if (waited != WAIT_OBJECT_0) return fileFailure (waitError, report, message);
    return readResult (report, message);
   #endif
}
}
