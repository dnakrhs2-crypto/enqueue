#include "ObsSender.h"
#include "lm_obs_protocol.h"
#if ! defined (LM_OBS_TEST_CORE_ONLY)
 #include "MixEngine.h"
 #include "TestGainPlugin.h"
#endif

#include <array>
#include <thread>
#if JUCE_MAC
 #include "lm_obs_mac.h"
#else
 #include <sddl.h>
 #include <aclapi.h>
#endif

#if ! defined (LM_OBS_TEST_CORE_ONLY)
namespace gocue::livemix
{
struct MixEngineTestAccess
{
    static juce::CriticalSection& graphLock (MixEngine& engine) { return engine.lock; }
};
}
#endif

namespace gocue::tests
{
using namespace gocue::livemix;

namespace
{
    juce::String mappingName() { return "Local\\LiveMix.ObsTest." + juce::Uuid().toString(); }
    constexpr size_t ringBytes = sizeof (lm_obs_ring_header) + LM_OBS_CAPACITY_FRAMES * LM_OBS_CHANNELS * sizeof (float);

    struct Mapping
    {
        Mapping (const juce::String& name, size_t bytes, bool create = false, bool readOnly = false)
        {
           #if JUCE_MAC
            const auto mode = bytes == sizeof (lm_obs_readers) && ! readOnly ? LM_OBS_PRESENCE
                              : create ? LM_OBS_WRITE : LM_OBS_READ;
            if (auto* mapping = lm_obs_mac_open (name.toWideCharPointer(), bytes, mode))
            {
                handle = mapping;
                view = mapping->data;
            }
           #else
            const DWORD access = readOnly ? FILE_MAP_READ : FILE_MAP_READ | FILE_MAP_WRITE;
            handle = create ? CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD) bytes, name.toWideCharPointer())
                            : OpenFileMappingW (access, FALSE, name.toWideCharPointer());
            if (handle != nullptr) view = MapViewOfFile (handle, access, 0, 0, bytes);
           #endif
        }
       #if JUCE_MAC
        ~Mapping() { lm_obs_mac_close (handle); }
       #else
        ~Mapping() { if (view != nullptr) UnmapViewOfFile (view); if (handle != nullptr) CloseHandle (handle); }
       #endif
        lm_obs_ring_header* header() const { return static_cast<lm_obs_ring_header*> (view); }
        float* pcm() const { return reinterpret_cast<float*> (static_cast<char*> (view) + sizeof (lm_obs_ring_header)); }
        void* handle = nullptr;
        void* view = nullptr;
    };

    int64_t nowQpc() { return lm_obs_ticks(); }
}

class LiveMixObsSenderTests : public juce::UnitTest
{
public:
    LiveMixObsSenderTests() : juce::UnitTest ("LiveMix OBS sender", "LiveMix") {}

    void runTest() override
    {
       #if JUCE_MAC
        beginTest ("a second sender cannot disable or overwrite a running sender");
        {
            const auto name = mappingName();
            ObsSender owner (name), other (name);
            owner.setEnabled (true);
            other.setEnabled (true);
            expect (owner.isEnabled() && ! other.isEnabled() && other.getError().isNotEmpty());
            owner.writeSilence (480);
            other.writeSilence (960);
            Mapping ring (name, ringBytes, false, true);
            expect (ring.view != nullptr);
            if (ring.view != nullptr)
                expectEquals (lm_obs_load_acquire (&ring.header()->write_frames), int64_t (480));
        }
       #else
        beginTest ("a denied readers mapping never prevents the audio ring from sending");
        {
            const auto testName = mappingName();
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            expect (ConvertStringSecurityDescriptorToSecurityDescriptorW (L"D:P(D;;GA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr) != FALSE);
            SECURITY_ATTRIBUTES security { sizeof (security), descriptor, FALSE };
            HANDLE denied = CreateFileMappingW (INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0,
                                               sizeof (lm_obs_readers), (testName + ".Readers").toWideCharPointer());
            expect (denied != nullptr);
            if (descriptor != nullptr) LocalFree (descriptor);
            ObsSender sender (testName);
            sender.setEnabled (true);
            expect (sender.isEnabled());
            expect (sender.readerState() == ObsSender::ReaderState::none);
            Mapping ring (testName, ringBytes, false, true);
            expect (ring.view != nullptr);
            if (ring.view != nullptr)
            {
                const std::array<float, 3> tone { 0.2f, -0.4f, 0.6f };
                sender.write (tone.data(), tone.data(), (int) tone.size());
                expectEquals (lm_obs_load_acquire (&ring.header()->write_frames), int64_t (tone.size()));
                expectEquals (ring.pcm()[4], tone[2]);
            }
            if (denied != nullptr) CloseHandle (denied);
        }

        beginTest ("both mappings grant interactive users access in their protected DACL");
        {
            const auto testName = mappingName();
            ObsSender sender (testName);
            sender.setEnabled (true);
            for (const auto& mapping : { testName, testName + ".Readers" })
            {
                HANDLE handle = OpenFileMappingW (READ_CONTROL, FALSE, mapping.toWideCharPointer());
                expect (handle != nullptr);
                if (handle == nullptr) continue;
                PSECURITY_DESCRIPTOR descriptor = nullptr;
                PACL acl = nullptr;
                expectEquals ((int) GetSecurityInfo (handle, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &descriptor), (int) ERROR_SUCCESS);
                BYTE interactive[SECURITY_MAX_SID_SIZE];
                DWORD bytes = sizeof (interactive);
                CreateWellKnownSid (WinInteractiveSid, nullptr, interactive, &bytes);
                bool found = false;
                if (acl != nullptr)
                    for (DWORD i = 0; i < acl->AceCount; ++i)
                    {
                        void* raw = nullptr;
                        if (GetAce (acl, i, &raw))
                        {
                            const auto* ace = static_cast<ACCESS_ALLOWED_ACE*> (raw);
                            found |= ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid ((PSID) &ace->SidStart, interactive) != FALSE;
                        }
                    }
                expect (found);
                if (descriptor != nullptr) LocalFree (descriptor);
                CloseHandle (handle);
            }
        }

       #endif
        beginTest ("read-only mapping exposes the complete v1 header; OFF retains it and ON increments the epoch");
        {
            const auto testName = mappingName();
            ObsSender sender (testName);
            { Mapping absent (testName, ringBytes); expect (absent.handle == nullptr); }
            sender.deviceStarted (44100.0);
            sender.setEnabled (true);
            expect (sender.isEnabled());
            Mapping ring (testName, ringBytes, false, true);
            expect (ring.view != nullptr);
            if (ring.view != nullptr)
            {
                auto* h = ring.header();
                expectEquals ((int) h->magic, (int) LM_OBS_MAGIC);
                expectEquals ((int) h->protocol_major, LM_OBS_PROTOCOL_MAJOR);
                expectEquals ((int) h->protocol_minor, 0);
                expectEquals ((int) h->header_bytes, (int) sizeof (*h));
                expectEquals ((int) h->mapping_bytes, (int) ringBytes);
                expectEquals ((int) h->data_offset, (int) sizeof (*h));
                expectEquals ((int) h->channels, LM_OBS_CHANNELS);
                expectEquals ((int) h->capacity_frames, (int) LM_OBS_CAPACITY_FRAMES);
                expectEquals (lm_obs_load_acquire (&h->sample_rate), int64_t (44100));
                expectEquals (lm_obs_load_acquire (&h->writer_pid), int64_t (lm_obs_pid()));
                expectEquals (lm_obs_load_acquire (&h->qpc_frequency), lm_obs_frequency());
                const auto epoch = lm_obs_load_acquire (&h->epoch);
                expect (epoch > 0);
                const std::array<float, 3> left { 0.2f, 0.3f, 0.4f }, right { -0.1f, -0.2f, -0.3f };
                sender.write (left.data(), right.data(), 3);
                expectEquals (lm_obs_load_acquire (&h->write_frames), int64_t (3));
                expectEquals (lm_obs_load_acquire ((const volatile int64_t*) h->reserved), int64_t (3));
                const auto beat = lm_obs_load_acquire (&h->heartbeat_qpc);
                expect (beat > 0 && nowQpc() - beat < lm_obs_frequency() / 2);
                for (int i = 0; i < 3; ++i)
                {
                    expectEquals (ring.pcm()[i * 2], left[(size_t) i]);
                    expectEquals (ring.pcm()[i * 2 + 1], right[(size_t) i]);
                }
                sender.setEnabled (false);
                expect (! sender.isEnabled());
                sender.write (left.data(), right.data(), 3);
                sender.writeSilence (127);
                expectEquals (lm_obs_load_acquire (&h->send_enabled), int64_t (0));
                expectEquals (lm_obs_load_acquire (&h->write_frames), int64_t (3));
                expectEquals (lm_obs_load_acquire (&h->heartbeat_qpc), beat);
                sender.setEnabled (true);
                expectEquals (lm_obs_load_acquire (&h->epoch), epoch + 1);
                expectEquals (lm_obs_load_acquire (&h->write_frames), int64_t (0));
                expectEquals (lm_obs_load_acquire ((const volatile int64_t*) h->reserved), int64_t (0));
                expectEquals (lm_obs_load_acquire (&h->send_enabled), int64_t (1));
                sender.setEnabled (true); // repeated value edits must not reset the stream
                expectEquals (lm_obs_load_acquire (&h->epoch), epoch + 1);
                sender.deviceStarted (48000.0);
                expectEquals (lm_obs_load_acquire (&h->epoch), epoch + 2);
                expectEquals (lm_obs_load_acquire (&h->sample_rate), int64_t (48000));
            }
        }

       #if ! defined (LM_OBS_TEST_CORE_ONLY)
        beginTest ("busy graph renders three unequal blocks of OBS silence without stalling the audio clock");
        {
            const auto testName = mappingName();
            MixEngine engine (testName);
            MixSession session;
            session.addChannel();
            engine.prepare (48000.0, 64);
            engine.applySession (session);
            engine.getObsSender().setEnabled (true);
            Mapping ring (testName, ringBytes, false, true);
            expect (ring.view != nullptr);
            if (ring.view != nullptr)
            {
                {
                    const juce::ScopedLock held (MixEngineTestAccess::graphLock (engine));
                    std::thread audio ([&]
                    {
                        for (const int n : { 37, 128, 511 })
                            engine.renderBlock (nullptr, 0, nullptr, 0, n);
                    });
                    audio.join();
                }
                constexpr int total = 37 + 128 + 511;
                expectEquals (lm_obs_load_acquire (&ring.header()->write_frames), int64_t (total));
                expectEquals (lm_obs_load_acquire (&ring.header()->silent_frames), int64_t (total));
                expect (lm_obs_load_acquire (&ring.header()->heartbeat_qpc) > 0);
                bool silent = true;
                for (int i = 0; i < total * 2; ++i) silent = silent && ring.pcm()[i] == 0.0f;
                expect (silent);
                // The ordinary input-only path sends the post-master-chain pair, chunking a large callback.
                engine.getMasterChain().addPlugin (std::make_unique<TestGainPlugin> (0.5f));
                std::array<float, 177> input; input.fill (0.4f);
                const float* inputs[] { input.data() };
                engine.renderBlock (inputs, 1, nullptr, 0, (int) input.size());
                expectEquals (lm_obs_load_acquire (&ring.header()->write_frames), int64_t (total + input.size()));
                for (int i = 0; i < (int) input.size() * 2; ++i)
                    expectWithinAbsoluteError (ring.pcm()[total * 2 + i], 0.2f, 0.00001f);
            }
        }

       #endif
        beginTest ("a surviving OBS handle preserves the old epoch and reader slots across sender restarts");
        {
            const auto testName = mappingName();
           #if JUCE_MAC
            auto initial = std::make_unique<Mapping> (testName, ringBytes, true);
            expect (initial->view != nullptr);
            if (initial->view != nullptr) lm_obs_store_release (&initial->header()->epoch, 81);
            Mapping oldRing (testName, ringBytes, false, true), readers (testName + ".Readers", sizeof (lm_obs_readers), true);
            initial.reset(); // OBS pins the read-only view while the exclusive writer restarts.
           #else
            Mapping oldRing (testName, ringBytes, true), readers (testName + ".Readers", sizeof (lm_obs_readers), true);
            if (oldRing.view != nullptr) lm_obs_store_release (&oldRing.header()->epoch, 81);
           #endif
            expect (oldRing.view != nullptr && readers.view != nullptr);
            if (oldRing.view != nullptr && readers.view != nullptr)
            {
                auto* presence = static_cast<lm_obs_readers*> (readers.view);
                presence->magic = LM_OBS_MAGIC; presence->protocol_major = LM_OBS_PROTOCOL_MAJOR;
                presence->slot_count = LM_OBS_MAX_READERS;
                lm_obs_store_release (&presence->slot[3].pid, lm_obs_pid());
                lm_obs_store_release (&presence->slot[3].heartbeat_qpc, nowQpc());
                {
                    ObsSender sender (testName);
                    sender.setReaderProcessCheck ([] (juce::uint32 pid) { return pid == lm_obs_pid(); });
                    sender.setEnabled (true);
                    expectEquals (lm_obs_load_acquire (&oldRing.header()->epoch), int64_t (82));
                    expect (sender.readerState() == ObsSender::ReaderState::connected);
                    sender.writeSilence (9);
                }
                ObsSender restarted (testName);
                restarted.setReaderProcessCheck ([] (juce::uint32 pid) { return pid == lm_obs_pid(); });
                restarted.setEnabled (true);
                expectEquals (lm_obs_load_acquire (&oldRing.header()->epoch), int64_t (83));
                expectEquals (lm_obs_load_acquire (&oldRing.header()->write_frames), int64_t (0));
                expect (restarted.readerState() == ObsSender::ReaderState::connected);
            }
        }

        beginTest ("a reused slot owned by a live non-OBS process is neither idle nor connected");
        {
            const auto testName = mappingName();
            ObsSender sender (testName);
            sender.setEnabled (true);
            Mapping readers (testName + ".Readers", sizeof (lm_obs_readers));
            expect (readers.view != nullptr);
            if (readers.view != nullptr)
            {
                auto& slot = static_cast<lm_obs_readers*> (readers.view)->slot[0];
                lm_obs_store_release (&slot.pid, lm_obs_pid());
                for (const auto beat : { int64_t (0), nowQpc() })
                {
                    lm_obs_store_release (&slot.heartbeat_qpc, beat);
                    expect (sender.readerState() == ObsSender::ReaderState::none);
                }
            }
        }

       #if JUCE_WINDOWS
        beginTest ("the native identity check accepts a live OBS64.EXE and rejects it after exit");
        {
            const auto directory = juce::File::createTempFile ("-obs-process");
            expect (directory.deleteFile());
            expect (directory.createDirectory().wasOk());
            wchar_t systemPath[MAX_PATH] {};
            GetSystemDirectoryW (systemPath, MAX_PATH);
            const auto executable = directory.getChildFile ("OBS64.EXE");
            expect (juce::File (juce::String (systemPath)).getChildFile ("cmd.exe").copyFileTo (executable));
            std::wstring command (executable.getFullPathName().quoted().toWideCharPointer());
            STARTUPINFOW startup {};
            startup.cb = sizeof (startup);
            PROCESS_INFORMATION child {};
            const bool created = CreateProcessW (executable.getFullPathName().toWideCharPointer(), command.data(), nullptr, nullptr, FALSE,
                CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, directory.getFullPathName().toWideCharPointer(), &startup, &child) != FALSE;
            expect (created);
            if (created)
            {
                const auto testName = mappingName();
                ObsSender sender (testName);
                sender.setEnabled (true);
                Mapping readers (testName + ".Readers", sizeof (lm_obs_readers));
                expect (readers.view != nullptr);
                if (readers.view != nullptr)
                {
                    auto& slot = static_cast<lm_obs_readers*> (readers.view)->slot[0];
                    lm_obs_store_release (&slot.pid, child.dwProcessId);
                    expect (sender.readerState() == ObsSender::ReaderState::idle);
                    lm_obs_store_release (&slot.heartbeat_qpc, nowQpc());
                    expect (sender.readerState() == ObsSender::ReaderState::connected);
                }
                expect (TerminateProcess (child.hProcess, 0) != FALSE);
                expectEquals ((int) WaitForSingleObject (child.hProcess, 5000), (int) WAIT_OBJECT_0);
                expect (sender.readerState() == ObsSender::ReaderState::none);
                CloseHandle (child.hThread);
                CloseHandle (child.hProcess);
            }
            expect (directory.deleteRecursively());
        }

       #endif
        beginTest ("presence distinguishes idle plugins, pulling readers and dead processes");
        {
            const auto testName = mappingName();
            ObsSender sender (testName); sender.setEnabled (true);
            sender.setReaderProcessCheck ([] (juce::uint32 pid) { return pid == lm_obs_pid(); });
            Mapping readers (testName + ".Readers", sizeof (lm_obs_readers));
            expect (readers.view != nullptr);
            if (readers.view != nullptr)
            {
                auto& slot = static_cast<lm_obs_readers*> (readers.view)->slot[0];
                expect (sender.readerState() == ObsSender::ReaderState::none);
                lm_obs_store_release (&slot.pid, lm_obs_pid());
                expect (sender.readerState() == ObsSender::ReaderState::idle);
                lm_obs_store_release (&slot.heartbeat_qpc, nowQpc());
                expect (sender.readerState() == ObsSender::ReaderState::connected);
                lm_obs_store_release (&slot.heartbeat_qpc, nowQpc() - 3 * lm_obs_frequency());
                expect (sender.readerState() == ObsSender::ReaderState::idle);
                auto& active = static_cast<lm_obs_readers*> (readers.view)->slot[1];
                lm_obs_store_release (&active.pid, lm_obs_pid());
                lm_obs_store_release (&active.heartbeat_qpc, nowQpc());
                expect (sender.readerState() == ObsSender::ReaderState::connected); // an earlier idle slot cannot hide it
                lm_obs_store_release (&active.pid, 0);
                sender.setReaderProcessCheck ({});
               #if JUCE_WINDOWS
                // Hold a finished process handle so Windows cannot reuse its pid during this assertion.
                wchar_t systemPath[MAX_PATH] {}; GetSystemDirectoryW (systemPath, MAX_PATH);
                const auto executable = juce::String (systemPath) + "\\cmd.exe";
                std::wstring command = L"cmd.exe /d /c exit 0";
                STARTUPINFOW startup {}; startup.cb = sizeof (startup);
                PROCESS_INFORMATION process {};
                const bool created = CreateProcessW (executable.toWideCharPointer(), command.data(), nullptr, nullptr, FALSE,
                                                     CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE;
                expect (created);
                if (created)
                {
                    expectEquals ((int) WaitForSingleObject (process.hProcess, 5000), (int) WAIT_OBJECT_0);
                    lm_obs_store_release (&slot.pid, process.dwProcessId);
                    lm_obs_store_release (&slot.heartbeat_qpc, nowQpc());
                    expect (sender.readerState() == ObsSender::ReaderState::none);
                    lm_obs_store_release (&slot.heartbeat_qpc, 0);
                    expect (sender.readerState() == ObsSender::ReaderState::none);
                    CloseHandle (process.hThread); CloseHandle (process.hProcess);
                }
               #endif
            }
        }

        beginTest ("an undersized pre-existing audio mapping is rejected without modifying it");
        {
            const auto testName = mappingName();
            Mapping tiny (testName, 64, true);
            expect (tiny.view != nullptr);
            ObsSender sender (testName); sender.setEnabled (true); sender.writeSilence (10);
            expect (! sender.isEnabled());
            if (tiny.view != nullptr) expectEquals (*static_cast<int*> (tiny.view), 0);
        }
    }
};
static LiveMixObsSenderTests liveMixObsSenderTests;
}
