#include "MixEngine.h"
#include "MixDocument.h"
#include "LiveMixSettings.h"
#include "LiveMixPlaybackMonitorTestAccess.h"
#include "CollabTransport.h"
#include "studio/StudioController.h"
#include "livemix017/r5/RecorderChecks.h"

#include <juce_audio_devices/juce_audio_devices.h>

#if JUCE_WINDOWS && JUCE_ASIO
 #include <windows.h>
 #include <objbase.h>
 #include <malloc.h>
 #include <iasiodrv.h>

 #include <atomic>
 #include <cstdio>
 #include <cstring>
 #include <cwchar>
 #include <memory>
 #include <string>
 #include <thread>
 #include <vector>
#endif

namespace gocue::tests
{

using namespace gocue::livemix;

#if JUCE_WINDOWS && JUCE_ASIO
namespace
{
    class FakeAsio;

    /** The "hardware" behind every driver instance (JUCE loads a new one for each device object): its clock, and the
        channel count of an ADAT interface - fewer channels at 88.2 / 96 kHz than at 44.1 / 48 kHz. */
    struct FakeAsioHardware
    {
        const char* name;
        CLSID clsid;
        FakeAsio* driver = nullptr;
        int attempts = 0, loads = 0, duplicateLoads = 0;
        bool connected = true;
        std::atomic<double> rate { 96000.0 };
        std::atomic<int> arraysTooSmall { 0 };   // createBuffers() got more channels than its array holds
        std::atomic<int> biggestRequest { 0 };
        static long inputsAt (double r)  { return r > 48000.0 ? 4 : 18; }
        static long outputsAt (double r) { return r > 48000.0 ? 4 : 20; }
    };

    class FakeAsio : public IASIO
    {
    public:
        explicit FakeAsio (FakeAsioHardware& h) : hardware (h) { hardware.driver = this; ++hardware.loads; }
        ~FakeAsio() { joinCallbacks(); hardware.driver = nullptr; }

        HRESULT STDMETHODCALLTYPE QueryInterface (REFIID iid, void** out) override
        {
            if (iid == IID_IUnknown || iid == hardware.clsid)
            {
                *out = this;
                AddRef();
                return S_OK;
            }
            *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG) ++refs; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const auto left = --refs;
            if (left == 0) delete this;
            return (ULONG) left;
        }

        ASIOBool init (void*) override { return ASIOTrue; }
        void getDriverName (char* name) override { strcpy_s (name, 32, hardware.name); }
        long getDriverVersion() override { return 1; }
        void getErrorMessage (char* text) override { text[0] = 0; }

        // A few callbacks right after start are what JUCE waits for; stop never waits for them (JUCE calls it while
        // holding the lock its callback takes), and the buffers they touch live as long as the driver.
        ASIOError start() override
        {
            joinCallbacks();
            if (callbacks == nullptr) return ASE_NotPresent;
            running = true;
            auto* cb = callbacks;
            thread = std::thread ([this, cb]
            {
                for (long half = 0; half < 4 && running; ++half)
                {
                    cb->bufferSwitch (half & 1, ASIOTrue);
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
                }
            });
            return ASE_OK;
        }
        ASIOError stop() override { running = false; return ASE_OK; }

        // After JUCE's startup callbacks, the test advances each device clock explicitly. Read back
        // the driver's physical output channels after JUCE has converted/copied the callback buffers.
        juce::AudioBuffer<float> render (float leftInput = 0, float rightInput = 0)
        {
            joinCallbacks();
            halfIndex ^= 1;
            for (const auto& info : activeBuffers)
                if (info.isInput)
                    std::fill_n (static_cast<float*> (info.buffers[halfIndex]), frames,
                                 info.channelNum == 0 ? leftInput : info.channelNum == 1 ? rightInput : 0.0f);
            callbacks->bufferSwitch (halfIndex, ASIOTrue);
            juce::AudioBuffer<float> output ((int) FakeAsioHardware::outputsAt (hardware.rate), frames);
            output.clear();
            for (const auto& info : activeBuffers)
                if (! info.isInput)
                    output.copyFrom (info.channelNum, 0, static_cast<const float*> (info.buffers[halfIndex]), frames);
            return output;
        }
        void requestReset() { callbacks->asioMessage (kAsioResetRequest, 0, nullptr, nullptr); }

        ASIOError getChannels (long* ins, long* outs) override
        {
            const double r = hardware.rate;
            *ins = FakeAsioHardware::inputsAt (r);
            *outs = FakeAsioHardware::outputsAt (r);
            return ASE_OK;
        }
        ASIOError getLatencies (long* in, long* out) override { *in = *out = 256; return ASE_OK; }
        ASIOError getBufferSize (long* smallest, long* largest, long* preferred, long* granularity) override
        {
            *smallest = 64;
            *largest = 1024;
            *preferred = 256;
            *granularity = -1;
            return ASE_OK;
        }
        ASIOError canSampleRate (ASIOSampleRate r) override
        {
            return r == 44100.0 || r == 48000.0 || r == 88200.0 || r == 96000.0 ? ASE_OK : ASE_NoClock;
        }
        ASIOError getSampleRate (ASIOSampleRate* r) override { *r = hardware.rate; return ASE_OK; }
        ASIOError setSampleRate (ASIOSampleRate r) override
        {
            if (canSampleRate (r) != ASE_OK) return ASE_NoClock;
            hardware.rate = r;
            return ASE_OK;
        }
        ASIOError getClockSources (ASIOClockSource* clocks, long* numSources) override
        {
            clocks[0] = {};
            clocks[0].associatedChannel = clocks[0].associatedGroup = -1;
            clocks[0].isCurrentSource = ASIOTrue;
            strcpy_s (clocks[0].name, sizeof (clocks[0].name), "Internal");
            *numSources = 1;
            return ASE_OK;
        }
        ASIOError setClockSource (long) override { return ASE_OK; }
        ASIOError getSamplePosition (ASIOSamples* position, ASIOTimeStamp* stamp) override
        {
            std::memset (position, 0, sizeof (*position));
            std::memset (stamp, 0, sizeof (*stamp));
            return ASE_OK;
        }
        ASIOError getChannelInfo (ASIOChannelInfo* info) override
        {
            const double r = hardware.rate;
            if (info->channel < 0 || info->channel >= (info->isInput ? FakeAsioHardware::inputsAt (r) : FakeAsioHardware::outputsAt (r)))
                return ASE_InvalidParameter;
            info->isActive = ASIOFalse;
            info->channelGroup = 0;
            info->type = ASIOSTFloat32LSB;
            sprintf_s (info->name, sizeof (info->name), "%s %ld", info->isInput ? "In" : "Out", info->channel + 1);
            return ASE_OK;
        }
        ASIOError createBuffers (ASIOBufferInfo* infos, long numChannels, long bufferSize, ASIOCallbacks* cb) override
        {
            // JUCE filled 'infos' for every channel before this call: the array must hold them all
            const auto capacity = (long) (_msize (infos) / sizeof (ASIOBufferInfo));
            if (numChannels > hardware.biggestRequest) hardware.biggestRequest = (int) numChannels;
            if (numChannels > capacity)
            {
                ++hardware.arraysTooSmall;
                return ASE_InvalidMode;
            }
            for (long i = 0; i < numChannels; ++i)
                for (int half = 0; half < 2; ++half)
                {
                    buffers.push_back (std::make_unique<float[]> ((size_t) bufferSize));
                    infos[i].buffers[half] = buffers.back().get();
                }
            callbacks = cb;
            activeBuffers.assign (infos, infos + numChannels);
            frames = (int) bufferSize;
            return ASE_OK;
        }
        ASIOError disposeBuffers() override { callbacks = nullptr; activeBuffers.clear(); return ASE_OK; }   // storage kept until the driver goes
        ASIOError controlPanel() override { return ASE_OK; }
        ASIOError future (long, void*) override { return ASE_InvalidParameter; }
        ASIOError outputReady() override { return ASE_NotPresent; }

    private:
        void joinCallbacks()
        {
            running = false;
            if (thread.joinable()) thread.join();
        }

        FakeAsioHardware& hardware;
        std::vector<ASIOBufferInfo> activeBuffers;
        int frames = 0, halfIndex = 0;
        std::atomic<long> refs { 1 };
        std::atomic<bool> running { false };
        std::thread thread;
        ASIOCallbacks* callbacks = nullptr;
        std::vector<std::unique_ptr<float[]>> buffers;
    };

    class FakeAsioFactory : public IClassFactory
    {
    public:
        explicit FakeAsioFactory (FakeAsioHardware& h) : hardware (h) {}
        HRESULT STDMETHODCALLTYPE QueryInterface (REFIID iid, void** out) override
        {
            if (iid == IID_IUnknown || iid == IID_IClassFactory)
            {
                *out = this;
                return S_OK;
            }
            *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 2; }    // lives as long as the test
        ULONG STDMETHODCALLTYPE Release() override { return 1; }
        HRESULT STDMETHODCALLTYPE CreateInstance (IUnknown* outer, REFIID iid, void** out) override
        {
            if (outer != nullptr) return CLASS_E_NOAGGREGATION;
            ++hardware.attempts;
            if (! hardware.connected) return E_FAIL;
            if (hardware.driver != nullptr) { ++hardware.duplicateLoads; return E_FAIL; }
            auto* driver = new FakeAsio (hardware);
            const auto result = driver->QueryInterface (iid, out);
            driver->Release();
            return result;
        }
        HRESULT STDMETHODCALLTYPE LockServer (BOOL) override { return S_OK; }
    private:
        FakeAsioHardware& hardware;
    };

    /** Build the volatile HKCU test keys in a private temporary hive. Even a restricted test desktop can
        create them there. JUCE scans those keys as HKLM and HKCR; COM serves both classes from memory. */
    struct FakeAsioRegistration
    {
        FakeAsioRegistration()
        {
            const bool comReady = SUCCEEDED (comResult = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED)) || comResult == RPC_E_CHANGED_MODE;
            const auto file = temp.path.getChildFile ("asio.hiv").getFullPathName();
            if (! comReady || RegLoadAppKeyW (file.toWideCharPointer(), &hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0) != ERROR_SUCCESS
                || RegOverridePredefKey (HKEY_CURRENT_USER, hive) != ERROR_SUCCESS) return;
            const bool keysReady = createDeviceKeys (a) && createDeviceKeys (b)
                && RegOpenKeyExW (HKEY_CURRENT_USER, L"LM", 0, KEY_READ, &machine) == ERROR_SUCCESS
                && RegOpenKeyExW (HKEY_CURRENT_USER, L"CR", 0, KEY_READ, &classes) == ERROR_SUCCESS;
            RegOverridePredefKey (HKEY_CURRENT_USER, nullptr);
            ok = keysReady
                 && SUCCEEDED (CoRegisterClassObject (a.clsid, &factoryA, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookieA))
                 && SUCCEEDED (CoRegisterClassObject (b.clsid, &factoryB, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookieB));
        }
        ~FakeAsioRegistration()
        {
            if (cookieA != 0) CoRevokeClassObject (cookieA);
            if (cookieB != 0) CoRevokeClassObject (cookieB);
            if (machine != nullptr) RegCloseKey (machine);
            if (classes != nullptr) RegCloseKey (classes);
            if (hive != nullptr) RegCloseKey (hive);
            if (SUCCEEDED (comResult)) CoUninitialize();
        }

        static bool createDeviceKeys (const FakeAsioHardware& hardware)
        {
            wchar_t clsid[40] {};
            const juce::String name (hardware.name);
            return StringFromGUID2 (hardware.clsid, clsid, 40) != 0
                   && createKey (std::wstring (L"LM\\software\\asio\\") + name.toWideCharPointer(),
                                 { { L"clsid", clsid }, { L"description", name.toWideCharPointer() } })
                   && createKey (std::wstring (L"CR\\clsid\\") + clsid + L"\\InprocServer32", { { L"", L"livemix-fake-asio.dll" } });
        }

        void scan (juce::AudioIODeviceType& type) const
        {
            RegOverridePredefKey (HKEY_LOCAL_MACHINE, machine);
            RegOverridePredefKey (HKEY_CLASSES_ROOT, classes);
            type.scanForDevices();
            RegOverridePredefKey (HKEY_CLASSES_ROOT, nullptr);
            RegOverridePredefKey (HKEY_LOCAL_MACHINE, nullptr);
        }

        static bool createKey (const std::wstring& path, std::initializer_list<std::pair<const wchar_t*, const wchar_t*>> values)
        {
            HKEY key = nullptr;
            if (RegCreateKeyExW (HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &key, nullptr) != ERROR_SUCCESS)
                return false;
            bool written = true;
            for (const auto& [name, text] : values)
                written = written && RegSetValueExW (key, name, 0, REG_SZ, (const BYTE*) text, (DWORD) ((wcslen (text) + 1) * sizeof (wchar_t))) == ERROR_SUCCESS;
            RegCloseKey (key);
            return written;
        }

        recording::checks::Temp temp;
        HRESULT comResult = E_FAIL;
        HKEY hive = nullptr, machine = nullptr, classes = nullptr;
        FakeAsioHardware a { "LiveMix Fake ASIO", { 0x7c1f0e53, 0x9b2a, 0x4e4b, { 0x8f, 0x2d, 0x4c, 0x1a, 0x5e, 0x0b, 0x9d, 0x11 } } };
        FakeAsioHardware b { "LiveMix Fake ASIO B", { 0x40ec6e31, 0x34d4, 0x4a55, { 0xa1, 0x33, 0x80, 0xd9, 0xc2, 0x3d, 0xe2, 0x18 } } };
        DWORD cookieA = 0, cookieB = 0;
        FakeAsioFactory factoryA { a }, factoryB { b };
        bool ok = false;
    };

    /** JUCE's real ASIO device type, with only the test drivers visible on every scan. */
    class FakeScannedAsioType : public juce::AudioIODeviceType
    {
    public:
        explicit FakeScannedAsioType (const FakeAsioRegistration& r)
            : AudioIODeviceType ("ASIO"), registration (r), inner (juce::AudioIODeviceType::createAudioIODeviceType_ASIO()) {}

        void scanForDevices() override
        {
            registration.scan (*inner);
        }
        juce::StringArray getDeviceNames (bool input) const override { return inner->getDeviceNames (input); }
        int getDefaultDeviceIndex (bool input) const override { return inner->getDefaultDeviceIndex (input); }
        int getIndexOfDevice (juce::AudioIODevice* device, bool input) const override { return inner->getIndexOfDevice (device, input); }
        bool hasSeparateInputsAndOutputs() const override { return inner->hasSeparateInputsAndOutputs(); }
        juce::AudioIODevice* createDevice (const juce::String& output, const juce::String& input) override { return inner->createDevice (output, input); }

    private:
        const FakeAsioRegistration& registration;
        std::unique_ptr<juce::AudioIODeviceType> inner;
    };

    void useFakeAsio (MixEngine& engine, const FakeAsioRegistration& registration)
    {
        auto& manager = engine.getDeviceManager();
        while (! manager.getAvailableDeviceTypes().isEmpty())
            manager.removeAudioDeviceType (manager.getAvailableDeviceTypes().getLast());
        manager.addAudioDeviceType (std::make_unique<FakeScannedAsioType> (registration));
    }

    bool onlyPair (const juce::AudioBuffer<float>& output, int first, float left, float right)
    {
        if (output.getNumChannels() <= first + 1 || output.getNumSamples() == 0) return false;
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
        {
            const float wanted = ch == first ? left : ch == first + 1 ? right : 0.0f;
            const auto range = output.findMinMax (ch, 0, output.getNumSamples());
            if (std::abs (range.getStart() - wanted) > 1.0e-5f || std::abs (range.getEnd() - wanted) > 1.0e-5f)
                return false;
        }
        return true;
    }
}
#endif

/** JUCE sized its ASIO buffer arrays once, when the driver loaded: a rate change that gives an ADAT interface more
    channels (96 -> 48 kHz) wrote past them (LiveMix patch in juce_ASIO_windows.cpp, 2026-09-29). A fake driver whose
    channel count follows its rate checks the array JUCE hands it. */
class LiveMixAsioChannelTests : public juce::UnitTest
{
public:
    LiveMixAsioChannelTests() : juce::UnitTest ("LiveMix ASIO channel count across rates", "LiveMix") {}

    void runTest() override
    {
        beginTest ("a rate change that adds channels opens them all, with names, without outgrowing JUCE's arrays");
       #if JUCE_WINDOWS && JUCE_ASIO
        FakeAsioRegistration registration;
        expect (registration.ok, "the fake ASIO driver could not be registered for this process");
        if (! registration.ok) return;
        {
            MixEngine engine;
            auto& manager = engine.getDeviceManager();
            useFakeAsio (engine, registration);

            const MixDevice at96 { "ASIO", registration.a.name, registration.a.name, 256, 96000.0 };
            auto at48 = at96;
            at48.sampleRate = 48000.0;
            auto check = [&] (const MixDevice& wanted, int ins, int outs)
            {
                const auto error = engine.openDevice (wanted);
                expect (error.isEmpty(), error);
                auto* device = manager.getCurrentAudioDevice();
                expect (device != nullptr && device->isOpen());
                if (device == nullptr) return;
                expectEquals (juce::roundToInt (device->getCurrentSampleRate()), juce::roundToInt (wanted.sampleRate));
                expectEquals (device->getInputChannelNames().size(), ins);
                expectEquals (device->getOutputChannelNames().size(), outs);
                expectEquals (device->getActiveInputChannels().countNumberOfSetBits(), ins);
                expectEquals (device->getActiveOutputChannels().countNumberOfSetBits(), outs);
                expectEquals (engine.getOpenDevice().input, juce::String (registration.a.name));
                expectEquals (registration.a.arraysTooSmall.load(), 0);
            };

            check (at96, 4, 4);
            check (at48, 18, 20);   // the driver loads at 96 kHz (8 channels), then opens at 48 kHz with 38
            expectGreaterOrEqual (registration.a.biggestRequest.load(), 38);
            check (at96, 4, 4);
            check (at48, 18, 20);
            engine.shutdown();
        }
       #else
        expect (true);   // no ASIO in this build
       #endif
    }
};

static LiveMixAsioChannelTests liveMixAsioChannelTests;

class LiveMixStudioPlaybackAsioTests final : public juce::UnitTest
{
public:
    LiveMixStudioPlaybackAsioTests() : UnitTest ("LiveMix Studio ASIO playback monitor", "LiveMix") {}

    void runTest() override
    {
        beginTest ("enumerating devices reads names only and excludes the running ASIO input");
       #if JUCE_WINDOWS && JUCE_ASIO
        FakeAsioRegistration registration;
        expect (registration.ok);
        if (! registration.ok) return;
        auto& a = registration.a;
        auto& b = registration.b;
        recording::checks::Temp temp;
        const auto prefs = temp.path.getChildFile ("settings");
        LiveMixSettings settings (prefs);
        settings.setRecordingOptions ({ recording::Format::wav, 320, temp.path.getFullPathName().toStdString() });
        MixEngine mix ("Local\\LiveMix.AsioTest." + juce::Uuid().toString());
        useFakeAsio (mix, registration);
        MixDocument doc (mix);
        studio::StudioController control (mix.getStudio(), doc, settings);
        int changes = 0;
        juce::String message;
        control.onChanged = [&] { ++changes; };
        control.onMessage = [&] (const juce::String& text) { message = text; };
        auto names = control.getPlaybackMonitorDevices();
        expect (names.size() == 2 && names.contains (a.name) && names.contains (b.name));
        expect (a.loads == 0 && b.loads == 0);
        MixDevice main { "ASIO", a.name, a.name, 256, 48000 };
        const auto openError = mix.openDevice (main);
        expect (openError.isEmpty() && a.driver != nullptr, openError);
        if (! a.driver) return;
        const int mainLoads = a.loads;
        expect (control.getPlaybackMonitorDevices() == juce::StringArray { b.name });
        expect (a.loads == mainLoads && b.loads == 0);
        doc.applyToEngine();
        const auto mic = doc.getSession().channels.front().id;
        doc.setChannelInput (mic, 0, true);
        control.windowOpened();
        expect (control.getPlaybackMonitor().deviceName.isEmpty() && control.getPlaybackMonitor().firstOutput == 0);
        control.setRecArm (mic, true);
        const auto recordError = control.record();
        expect (recordError.isEmpty(), recordError);
        if (recordError.isNotEmpty()) return;
        for (int i = 0; i < 192; ++i) a.driver->render (0.25f, -0.125f);
        control.stop();

        beginTest ("the region reaches B's physical 3-4 only, live mic stays on A, and a refused choice preserves the route");
        const auto latency = mix.getLatencyMs();
        const int xruns = mix.getXRunCount();
        const auto format = mix.getDeviceFormat();
        const auto selected = control.setPlaybackMonitor ({ b.name, 2 });
        expect (selected.isEmpty() && b.driver != nullptr, selected);
        if (! b.driver) return;
        names = control.getPlaybackMonitorChannelNames();
        expect (names.size() == 20 && names[2] == "Out 3" && names[3] == "Out 4");
        const int monitorLoads = b.loads;
        auto checkSelection = [&] (int first)
        {
            const auto state = control.getPlaybackMonitorState();
            expect (state.running && state.choice.deviceName == b.name && state.choice.firstOutput == first);
            expect (mix.getPlaybackMonitor().deviceName == b.name && mix.getPlaybackMonitor().firstOutput == first);
        };
        checkSelection (2);
        for (const auto& choice : { PlaybackMonitorChoice { "Missing ASIO", 0 }, PlaybackMonitorChoice { b.name, 20 } })
        {
            const int before = changes;
            const auto error = control.setPlaybackMonitor (choice);
            expect (error.isNotEmpty() && error == control.getPlaybackMonitorState().lastError && changes > before);
            checkSelection (2);
        }
        auto checkAudio = [&] (int first)
        {
            control.setPlayhead (0); control.togglePlay();
            bool mainOnly = true, playbackOnly = true;
            for (int block = 0; block < 16; ++block)
            {
                mainOnly &= onlyPair (a.driver->render (0.0625f, 0.125f), 0, 0.0625f, 0.125f);
                const auto output = b.driver->render();
                if (block >= 10) playbackOnly &= onlyPair (output, first, 0.25f, -0.125f);
            }
            control.stop();
            expect (mainOnly, "main physical outputs");
            expect (playbackOnly, "monitor physical outputs");
        };
        checkAudio (2);
        expect (control.setPlaybackMonitor ({ b.name, 0 }).isEmpty());
        checkAudio (0);
        expect (control.setPlaybackMonitor ({ b.name, 2 }).isEmpty());
        expect (b.loads == monitorLoads && b.duplicateLoads == 0);
        for (int i = 0; i < 10; ++i) b.driver->render(); // underrun B without disturbing A
        expect (PlaybackMonitorTestAccess::output (mix)->getUnderruns() > 0);
        expect (mix.getLatencyMs() == latency && mix.getXRunCount() == xruns && mix.getDeviceFormat().kind == format.kind
                && mix.getDeviceFormat().outputStreamRate == format.outputStreamRate);

        beginTest ("settings survive window close, failed restore and reconnect; failed restore plays on the main pair");
        auto waitForRebuild = [&] (int previousLoads, int timeoutMs = 5000)
        {
            return recording::checks::waitFor ([&]
            {
                juce::Timer::callPendingTimersSynchronously();
                return b.loads > previousLoads && control.getPlaybackMonitorState().running;
            }, timeoutMs);
        };
        settings.saveIfNeeded();
        const auto saved = LiveMixSettings (prefs).getStudioPlaybackMonitor();
        expect (saved.deviceName == b.name && saved.firstOutput == 2);
        control.windowClosed();
        expect (! b.driver && ! control.getPlaybackMonitorState().running && control.getPlaybackMonitorChannelNames().isEmpty());
        b.connected = false;
        control.windowOpened();
        const auto missing = control.getPlaybackMonitorState();
        expect (! missing.running && missing.choice.deviceName == b.name && missing.choice.firstOutput == 2
                && missing.lastError.isNotEmpty() && message == missing.lastError);
        control.setPlayhead (0); control.togglePlay();
        expect (onlyPair (a.driver->render(), 0, 0.25f, -0.125f));
        control.windowClosed();
        const int closedAttempts = b.attempts;
        PlaybackMonitorTestAccess::service (mix);
        expect (mix.getPlaybackMonitor().deviceName.isEmpty() && PlaybackMonitorTestAccess::retryDue (mix) == 0.0
                && b.attempts == closedAttempts && control.getPlaybackMonitor().deviceName == b.name);
        control.windowOpened();
        expect (b.attempts > closedAttempts && ! control.getPlaybackMonitorState().running);
        b.connected = true; // Studio stays open after this failed restore
        expect (waitForRebuild (b.loads, 2500));
        checkSelection (2);
        expect (control.getPlaybackMonitorState().lastError.isEmpty());
        if (! b.driver) return;

        beginTest ("Studio opened without a producer retains B, then starts B when A comes back");
        control.windowClosed();
        mix.getDeviceManager().closeAudioDevice();
        const int attemptsWithoutMain = b.attempts;
        message.clear();
        control.windowOpened();
        PlaybackMonitorTestAccess::service (mix);
        expect (! mix.isDeviceRunning() && ! control.getPlaybackMonitorState().running);
        expect (message.isNotEmpty() && control.getPlaybackMonitorState().lastError == message);
        expect (mix.getPlaybackMonitor().deviceName == b.name && control.getPlaybackMonitor().firstOutput == 2);
        expect (b.attempts == attemptsWithoutMain && PlaybackMonitorTestAccess::retryDue (mix) == 0.0);
        const int loadsWithoutMain = b.loads;
        expect (mix.openDevice (main).isEmpty());
        expect (waitForRebuild (loadsWithoutMain, 1000));
        checkSelection (2);
        expect (control.getPlaybackMonitorState().lastError.isEmpty());
        if (! a.driver || ! b.driver) return;

        checkRecovery (mix, control, a, b, changes);
        if (! b.driver) return;

        beginTest ("main buffer, rate and driver resets rebuild the playback monitor with the current producer clock");
        int before = b.loads;
        expect (mix.setBufferSize (512).isEmpty());
        expect (waitForRebuild (before));
        auto producerMatches = [&] (double rate, int period)
        {
            const auto* output = PlaybackMonitorTestAccess::output (mix);
            return output && output->getInputSampleRate() == rate && output->getInputPeriod() == period;
        };
        expect (producerMatches (48000, 512));
        before = b.loads;
        main.sampleRate = 44100;
        expect (mix.openDevice (main).isEmpty());
        expect (waitForRebuild (before));
        expect (producerMatches (44100, 256));
        if (! a.driver || ! b.driver) return;
        before = b.loads;
        a.driver->requestReset();
        expect (waitForRebuild (before));
        if (! b.driver) return;
        before = b.loads;
        const int changedBeforeReset = changes;
        b.driver->requestReset();
        // JUCE reloads B for its own reset, then LiveMix rebuilds its FIFO and callback.
        expect (waitForRebuild (before + 1));
        expect (changes > changedBeforeReset && producerMatches (44100, 256));

        beginTest ("the main device takes ownership of B before opening it and the controller persists the default");
        main.input = main.output = b.name;
        const int changedBeforeSwitch = changes;
        const auto switched = mix.openDevice (main);
        expect (switched.isEmpty(), switched);
        expect (mix.isDeviceRunning() && mix.getOpenDevice().input == b.name && b.driver && ! a.driver);
        expect (b.duplicateLoads == 0 && changes > changedBeforeSwitch);
        const auto state = control.getPlaybackMonitorState();
        expect (! state.running && state.choice.deviceName.isEmpty() && state.choice.firstOutput == 0 && state.lastError.isEmpty());
        expect (mix.getPlaybackMonitor().deviceName.isEmpty());
        settings.saveIfNeeded();
        expect (LiveMixSettings (prefs).getStudioPlaybackMonitor().deviceName.isEmpty());
        control.windowClosed();
        settings.setStudioPlaybackMonitor ({ b.name, 2 }); // e.g. the main device was changed while Studio was closed
        control.windowOpened();
        expect (control.getPlaybackMonitor().deviceName.isEmpty() && ! control.getPlaybackMonitorState().running);
        expectEquals (b.duplicateLoads, 0);
        expect (control.setPlaybackMonitor ({ a.name, 2 }).isEmpty());
        const int changedBeforeShutdown = changes;
        mix.shutdown();
        expect (! a.driver && ! b.driver && ! control.getPlaybackMonitorState().running && changes > changedBeforeShutdown);
        expectEquals (control.getPlaybackMonitor().deviceName, juce::String (a.name));
        expect (mix.getPlaybackMonitor().deviceName == a.name && control.getPlaybackMonitorState().lastError.isNotEmpty());
        control.windowClosed();
       #else
        expect (true);
       #endif
    }

private:
   #if JUCE_WINDOWS && JUCE_ASIO
    void checkRecovery (MixEngine& mix, studio::StudioController& control, FakeAsioHardware& a,
                        FakeAsioHardware& b, const int& changes)
    {
        using Access = PlaybackMonitorTestAccess;
        const auto now = juce::Time::getMillisecondCounterHiRes;
        auto retry = [&]
        {
            Access::retryDue (mix) = 1.0; // advance to this deadline, as in the main-device recovery test
            Access::service (mix);
        };
        auto expectDelay = [&] (double start, double delay)
        {
            const auto due = Access::retryDue (mix);
            expect (due >= start + delay && due <= now() + delay, "next retry in " + juce::String (delay) + " ms");
        };

        beginTest ("silent output callbacks keep B healthy even when the producer overruns the FIFO");
        for (int cycle = 0; cycle < 2; ++cycle)
        {
            for (int block = 0; block < 72; ++block) a.driver->render();
            b.driver->render();
        }
        Access::service (mix);
        expect (control.getPlaybackMonitorState().running && Access::output (mix)->getOverruns() > 0);

        beginTest ("half a second without B callbacks restores the region to A and reports the stop");
        collab::CollabTransport transport;
        mix.getCollab().attach (transport);
        mix.getCollab().setConnected (true);
        control.setPlayhead (0);
        control.togglePlay();
        std::array<float, collab::framesPerPacket> left, right;
        left.fill (0.25f);
        right.fill (-0.125f);
        std::array<uint8_t, collab::audioBytes> expectedPcm;
        collab::packPcm24 (expectedPcm.data(), left.data(), right.data(), collab::framesPerPacket);
        int renderedFrames = 0, sentFrames = 0;
        bool pcmMatches = true;
        auto renderMain = [&]
        {
            auto output = a.driver->render();
            renderedFrames += output.getNumSamples();
            mix.getCollab().drain ([&] (const collab::Header& h, const uint8_t* payload)
            {
                pcmMatches &= h.firstFrame == (uint64_t) sentFrames && h.payloadBytes == expectedPcm.size()
                           && std::equal (expectedPcm.begin(), expectedPcm.end(), payload);
                sentFrames += h.frames;
            });
            return output;
        };
        bool mainSilent = true;
        for (int i = 0; i < 93; ++i) mainSilent &= onlyPair (renderMain(), 0, 0.0f, 0.0f);
        expect (mainSilent && mix.isPlaybackMonitorRunning());
        for (int i = 0; i < 3; ++i) renderMain();
        expect (onlyPair (renderMain(), 0, 0.25f, -0.125f));
        const auto stopped = control.getPlaybackMonitorState();
        expect (! stopped.running && stopped.lastError.isNotEmpty() && stopped.choice.firstOutput == 2);
        const int beforeStop = changes;
        const double stopTime = now();
        Access::service (mix);
        expectDelay (stopTime, 1000);
        expect (changes > beforeStop);

        beginTest ("B is tried every second and every five seconds from the tenth failure; reselect starts a new schedule");
        b.connected = false;
        control.setCollabSource (studio::StudioEngine::CollabSource::raw);
        for (int failure = 1; failure <= 11; ++failure)
        {
            const int attempts = b.attempts, previousChanges = changes;
            Access::service (mix);
            expectEquals (b.attempts, attempts); // before the deadline
            const double start = now();
            retry();
            expect (b.attempts > attempts && ! b.driver && ! mix.isPlaybackMonitorRunning());
            expectDelay (start, failure < 10 ? 1000 : 5000);
            const auto state = control.getPlaybackMonitorState();
            expect (state.choice.deviceName == b.name && state.choice.firstOutput == 2
                    && state.lastError.isNotEmpty() && state.lastError != stopped.lastError);
            expect (failure == 1 ? changes > previousChanges : changes == previousChanges);
            expect (onlyPair (renderMain(), 0, 0.25f, -0.125f));
        }
        const auto selected = control.getPlaybackMonitor();
        int attempts = b.attempts;
        const double manual = now();
        expect (control.setPlaybackMonitor (selected).isNotEmpty() && b.attempts > attempts);
        expectDelay (manual, 1000);

        beginTest ("reconnecting restores physical B 3-4 automatically and clears the error");
        auto checkRecoveredAudio = [&]
        {
            const auto state = control.getPlaybackMonitorState();
            expect (state.running && state.lastError.isEmpty() && state.choice.firstOutput == 2 && Access::retryDue (mix) == 0.0);
            bool routed = true;
            for (int i = 0; i < 15; ++i)
            {
                routed &= onlyPair (renderMain(), 0, 0.0f, 0.0f);
                const auto output = b.driver->render();
                if (i >= 10) routed &= onlyPair (output, 2, 0.25f, -0.125f);
            }
            expect (routed);
        };
        b.connected = true;
        const int beforeRecovery = changes;
        retry();
        expect (b.driver && changes > beforeRecovery);
        if (! b.driver) return;
        checkRecoveredAudio();

        beginTest ("B's ASIO reset followed by a failed reopen falls back; reselect immediately reopens B");
        const int beforeReset = b.loads;
        b.driver->requestReset();
        expect (recording::checks::waitFor ([&]
        {
            juce::Timer::callPendingTimersSynchronously();
            return b.loads > beforeReset && ! mix.isPlaybackMonitorRunning();
        }, 3000));
        Access::service (mix);
        expect (onlyPair (renderMain(), 0, 0.25f, -0.125f));
        b.connected = false;
        attempts = b.attempts;
        const double firstRetry = now();
        retry();
        expect (b.attempts > attempts && ! b.driver && ! mix.isPlaybackMonitorRunning());
        expectDelay (firstRetry, 1000);
        expect (control.getPlaybackMonitorState().lastError.isNotEmpty() && onlyPair (renderMain(), 0, 0.25f, -0.125f));
        b.connected = true;
        attempts = b.attempts;
        expect (control.setPlaybackMonitor (selected).isEmpty() && b.attempts > attempts && b.driver);
        if (! b.driver) return;
        checkRecoveredAudio();
        expectEquals (b.duplicateLoads, 0);

        beginTest ("every collab PCM packet keeps the region across callback loss, retries, reset and recovery");
        while (renderedFrames % collab::framesPerPacket != 0) renderMain();
        expect (pcmMatches && sentFrames == renderedFrames && sentFrames > 0);
        control.stop();
    }
   #endif
};

static LiveMixStudioPlaybackAsioTests liveMixStudioPlaybackAsioTests;

} // namespace gocue::tests
