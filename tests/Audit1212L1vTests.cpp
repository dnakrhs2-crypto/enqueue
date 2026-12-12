#include "LiveMixI18nShots.h"
#include "TestGainPlugin.h"
#include "livemix017/r5/RecorderChecks.h"
#include "../livemix/src/ui/MainComponent.h"
#include "ui/SettingsDialog.h"
#include "CollabTransport.h"
#include "ControlState.h"
#include "lm_obs_protocol.h"
#include <windows.h>

namespace gocue::tests
{
namespace
{
using namespace livemix;
namespace rc = livemix::recording::checks;
constexpr int rate = 48000, block = rate / 100;   // one period of a 100 Hz tone
constexpr float epsilon = 1.0e-6f;

// LiveMixI18nShotsTests' ASIO fixture with two selectable interfaces. Both remain
// available while the real device manager switches callbacks between them.
class Interface final : public juce::AudioIODevice
{
public:
    explicit Interface (const juce::String& name) : AudioIODevice (name, "ASIO") {}
    juce::StringArray getInputChannelNames() override { return { "1", "2" }; }
    juce::StringArray getOutputChannelNames() override { return { "1", "2" }; }
    juce::Array<double> getAvailableSampleRates() override { return { rate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { block }; }
    int getDefaultBufferSize() override { return block; }
    juce::String open (const juce::BigInteger& in, const juce::BigInteger& out, double, int) override
    {
        inputs = in & juce::BigInteger (3);
        outputs = out & juce::BigInteger (3);
        opened = true;
        return {};
    }
    void close() override { stop(); opened = false; }
    bool isOpen() override { return opened; }
    void start (juce::AudioIODeviceCallback* cb) override { callback = cb; if (cb) cb->audioDeviceAboutToStart (this); }
    void stop() override { if (callback) callback->audioDeviceStopped(); callback = nullptr; }
    bool isPlaying() override { return opened && callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveInputChannels() const override { return inputs; }
    juce::BigInteger getActiveOutputChannels() const override { return outputs; }
    int getInputLatencyInSamples() override { return 0; }
    int getOutputLatencyInSamples() override { return 0; }

    void process (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& output)
    {
        callback->audioDeviceIOCallbackWithContext (input.getArrayOfReadPointers(), 2,
                                                    output.getArrayOfWritePointers(), 2, block, {});
    }

private:
    bool opened = false;
    juce::BigInteger inputs, outputs;
    juce::AudioIODeviceCallback* callback = nullptr;
};

struct InterfaceType final : juce::AudioIODeviceType
{
    InterfaceType() : AudioIODeviceType ("ASIO") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool) const override { return { "Device A", "Device B" }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool input) const override
    {
        return d ? getDeviceNames (input).indexOf (d->getName()) : -1;
    }
    juce::AudioIODevice* createDevice (const juce::String&, const juce::String& input) override
    {
        return new Interface (input);
    }
};

// As in AuditL1Tests, use the same plug-in for the original and restored chain.
class GainFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "Test"; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& id) override { return id == "test://gain"; }
    juce::String getNameOfPluginFromIdentifier (const juce::String&) override { return "TestGain"; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
private:
    void createPluginInstance (const juce::PluginDescription&, double, int, PluginCreationCallback callback) override
    {
        callback (std::make_unique<TestGainPlugin> (1.0f), {});
    }
};

template <typename T>
T& control (juce::Component& root, const juce::String& text = {})
{
    auto* found = i18nshots::findComponent (root, [&] (auto& c)
    {
        if (! dynamic_cast<T*> (&c) || ! c.isVisible()) return false;
        auto* b = dynamic_cast<juce::Button*> (&c);
        return text.isEmpty() || (b && b->getButtonText() == text);
    });
    if (! found) throw std::runtime_error ("Missing control " + text.toStdString());
    return *dynamic_cast<T*> (found);
}

void click (juce::Button& button)
{
    if (! button.isEnabled()) throw std::runtime_error ("Disabled button " + button.getButtonText().toStdString());
    button.triggerClick();
    i18nshots::dispatch();   // includes the drawer's deferred bypass change
}

// As in LiveMixStudioTests, read the real sender's mapping. The protocol reader
// advances once per callback, including across wraps of the shared buffer.
struct ObsRing
{
    explicit ObsRing (const juce::String& name)
    {
        handle = OpenFileMappingW (FILE_MAP_READ, FALSE, name.toWideCharPointer());
        if (handle) header = static_cast<const lm_obs_ring_header*> (MapViewOfFile (handle, FILE_MAP_READ, 0, 0, 0));
    }
    ~ObsRing() { if (header) UnmapViewOfFile (header); if (handle) CloseHandle (handle); }

    void read (float* samples)
    {
        if (! header) throw std::runtime_error ("Missing OBS mapping");
        const auto* pcm = reinterpret_cast<const float*> (reinterpret_cast<const char*> (header) + header->data_offset);
        if (lm_obs_read (header, pcm, lm_obs_load_acquire (&header->epoch), &position, samples, block) != block)
            throw std::runtime_error ("Missing OBS audio block");
    }

    HANDLE handle = nullptr;
    const lm_obs_ring_header* header = nullptr;
    int64_t position = 0;
};

struct Signal
{
    float first = 0, last = 0, peak = 0;
    void add (const float* samples, int stride, bool firstBlock)
    {
        if (firstBlock) first = samples[0];
        last = samples[(block - 1) * stride];
        for (int i = 0; i < block; ++i)
            peak = std::max (peak, std::abs (samples[i * stride]));
    }
};

struct Outputs
{
    Signal phones, obs;
    float collabPeak = 0;
    int collabFrames = 0;
};

struct Mixer : private juce::ChangeListener
{
    rc::Result& check;
    rc::Temp temp;
    LiveMixSettings settings { temp.path.getChildFile ("settings") };
    juce::String mapping { "Local\\LiveMix.AuditL1v." + juce::Uuid().toString() };
    MixEngine engine { mapping };
    MixDocument doc;
    std::unique_ptr<livemix::MainComponent> main;
    std::unique_ptr<ObsRing> obs;

    // Main opens the audio device before constructing the document. Its device
    // listener refreshes the window even if the operator made no explicit pick.
    MixEngine& startAudio()
    {
        settings.setRecordingOptions ({ recording::Format::wav, 320, temp.path.getFullPathName().toStdString() });
        engine.getDeviceManager().addAudioDeviceType (std::make_unique<InterfaceType>());
        const auto error = engine.initialise (nullptr);
        check.require (error.isEmpty() && engine.isDeviceRunning() && engine.getOpenDevice().input == "Device A"
                       && engine.getBlockSize() == block && engine.getSampleRate() == rate,
                       "Open Device A " + error.toStdString());
        return engine;
    }

    explicit Mixer (rc::Result& r) : check (r), doc (startAudio())
    {
        // LiveMixObsInstallerTests' current-version fixture, already in place in the
        // disposable roots so the OBS checkbox cannot cause an install or a warning.
        const auto bundled = temp.path.getChildFile ("bundle");
        const auto installed = temp.path.getChildFile ("obs-studio/plugins/livemix-obs");
        for (const auto& folder : { bundled, installed })
        {
            const auto dll = folder.getChildFile (folder == bundled ? "livemix-obs.dll" : "bin/64bit/livemix-obs.dll");
            const auto locale = folder.getChildFile ("data/locale/ko-KR.ini");
            check.require (dll.getParentDirectory().createDirectory().wasOk()
                           && juce::File (LM_OBS_TEST_CURRENT_DLL).copyFileTo (dll)
                           && locale.getParentDirectory().createDirectory().wasOk()
                           && locale.replaceWithText ("Source.Name=LiveMix\n"), "Temporary OBS fixture");
        }
        ObsPluginActions actions;
        actions.roots = [root = temp.path, bundled]
        {
            return ObsPluginInstaller::Roots { root, root, bundled, [] { return false; }, {} };
        };
        actions.elevate = [] (juce::String&) { return ObsPluginInstaller::Result::failed; };
        check.require (ObsPluginInstaller::isInstalledAndCurrent (actions.roots()), "OBS fixture current");
        main = std::make_unique<livemix::MainComponent> (doc, settings, actions);
        main->setSize (1440, 900);
        main->setVisible (true);
        engine.getDeviceManager().addChangeListener (this);
        doc.applyToEngine();
        i18nshots::dispatch();
    }

    ~Mixer() override { engine.getDeviceManager().removeChangeListener (this); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { main->deviceChanged(); }

    juce::Uuid mic() const { return doc.getSession().channels.at (0).id; }
    ChannelCard& card() { return control<ChannelCard> (*main); }
    void enableObs()
    {
        click (control<juce::ToggleButton> (control<MasterCard> (*main), tr ("OBS로 보내기")));
        check.require (doc.getSession().master.sendToObs, "Master sends to OBS");
    }

    PluginChain& chain()
    {
        auto* c = engine.getChannelChain (mic());
        if (! c) throw std::runtime_error ("Missing mic chain");
        return *c;
    }

    juce::File saveAs (const juce::String& name)
    {
        // MainComponent::saveSessionAs after the chooser returns a new filename.
        const auto file = temp.path.getChildFile (name + MixSession::fileExtension);
        const auto result = doc.save (file);
        check.require (result.wasOk(), "Session save " + result.getErrorMessage().toStdString());
        settings.setLastSessionFile (file);
        settings.addRecentSession (file);
        return file;
    }

    // One mono mic at centre pan. Read the left output of each identical stereo
    // pair, without skipping the first sample of a callback after a route change.
    Outputs render (int ms, float levelA, float levelB = 0)
    {
        auto* device = dynamic_cast<Interface*> (engine.getDeviceManager().getCurrentAudioDevice());
        if (! device || ! device->isPlaying()) throw std::runtime_error ("No audio callback");
        if (doc.getSession().master.sendToObs && ! obs) obs = std::make_unique<ObsRing> (mapping);
        juce::AudioBuffer<float> input (2, block), output (2, block);
        input.clear();
        const float level = device->getName() == "Device A" ? levelA : levelB;
        for (int i = 0; i < block; ++i)
            input.setSample (0, i, level * (float) std::cos (juce::MathConstants<double>::twoPi * i / block));

        Outputs out;
        for (int t = 0; t < ms; t += 10)
        {
            device->process (input, output);
            out.phones.add (output.getReadPointer (0), 1, t == 0);
            if (obs)
            {
                std::array<float, 2 * block> pcm;
                obs->read (pcm.data());
                out.obs.add (pcm.data(), 2, t == 0);
            }
            engine.getCollab().drain ([&] (const collab::Header& h, const uint8_t* data)
            {
                std::array<float, collab::framesPerPacket * 2> pcm;
                collab::unpackPcm24 (data, pcm.data(), h.frames);
                out.collabFrames += h.frames;
                for (int i = 0; i < h.frames; ++i)
                    out.collabPeak = std::max (out.collabPeak, std::abs (pcm[2 * i]));
            });
        }
        return out;
    }
};

void mutedDelay (rc::Result& r)
{
    Mixer m (r);
    m.enableObs();
    collab::CollabTransport transport;
    m.engine.getCollab().attach (transport);
    m.engine.getCollab().setConnected (true);

    auto delay = std::make_unique<TestGainPlugin> (1.0f, 3.0);
    delay->latencySamples = 3 * rate;
    delay->reportLatency = false;   // wet echo, not host-compensated latency
    m.chain().addPlugin (std::move (delay));
    m.doc.markDirty();

    m.main->menuItemSelected (1, 2);   // Settings
    i18nshots::dispatch();
    auto* dialog = i18nshots::dialogNamed (tr ("설정"));
    r.require (dialog != nullptr, "Open settings");
    click (control<juce::ToggleButton> (*dialog, tr ("꺼진 마이크는 플러그인도 멈춤")));
    SettingsDialog::closeIfOpen();
    r.require (! m.settings.getSkipPluginsWhenOff() && ! m.engine.getSkipChainWhenOff(), "Keep processing while off");

    auto& mute = control<juce::Button> (*m.main, tr ("마이크 뮤트"));
    click (mute);
    r.require (mute.getToggleState(), "All microphones muted");
    m.render (4000, 0);   // no pre-mute sound or tail
    const auto muted = m.render (500, 0.5f);
    m.render (1500, 0);
    click (mute);
    r.require (! mute.getToggleState(), "Microphones unmuted");
    const auto before = m.render (1000, 0);
    const auto echo = m.render (500, 0);   // exactly 3 s after the only non-silent input
    r.require (echo.collabFrames == rate / 2, "Receive the whole collab window");
    r.require (muted.phones.peak == 0 && muted.obs.peak == 0 && muted.collabPeak == 0
               && before.phones.peak == 0 && before.obs.peak == 0 && before.collabPeak == 0, "Quiet until the echo window");
    juce::String observed;
    observed << "Muted and first 1 s after release silent, peaks 1-1.5 s after release: OBS "
             << echo.obs.peak << ", collab " << echo.collabPeak << ", phones " << echo.phones.peak;
    r.require (echo.obs.peak < epsilon && echo.collabPeak < epsilon && echo.phones.peak < epsilon, observed.toStdString());
}

void sessionDevice (rc::Result& r)
{
    Mixer m (r);
    m.saveAs ("Default");
    m.main->newSession();
    r.require (! m.doc.hasFile() && m.engine.getOpenDevice().input == "Device A", "New session while A runs");
    m.enableObs();
    const auto fileA = m.saveAs ("A");
    MixSession saved;
    r.require (MixSession::load (fileA, saved).wasOk() && saved.master.sendToObs, "Save A with OBS enabled");

    m.main->newSession();
    auto& devices = control<juce::ComboBox> (control<TopBar> (*m.main));
    r.require (! m.doc.hasFile() && devices.getText() == "Device A" && devices.getItemText (1) == "Device B",
               "Both devices offered in the other session");
    devices.setSelectedItemIndex (1, juce::sendNotificationSync);
    i18nshots::dispatch();
    r.require (m.engine.getOpenDevice().input == "Device B" && m.doc.getSession().device.input == "Device B",
               "Select B in the other session");
    m.saveAs ("B");

    m.main->openSession (fileA);
    i18nshots::dispatch();
    r.require (m.doc.getFile() == fileA && m.doc.getSession().master.sendToObs && devices.getItemText (0) == "Device A",
               "Reopen A with OBS still enabled and A still available");
    const auto actual = m.engine.getOpenDevice().input;
    const auto inSession = m.doc.getSession().device.input;
    const bool dirty = m.doc.isDirty();
    const auto warning = i18nshots::findComponent (*m.main, [&] (auto& c)
    {
        auto* editor = dynamic_cast<juce::TextEditor*> (&c);
        return editor && c.getParentComponent() == m.main.get() && c.isVisible() && editor->getText().isNotEmpty();
    }) != nullptr;
    const auto audio = m.render (1000, 0.125f, 0.5f);   // distinguish A from B on the actual OBS feed
    MixSession resaved;
    r.require (m.main->saveSession() && MixSession::load (fileA, resaved).wasOk(), "Resave and read A");
    juce::String observed;
    observed << "Saved input '" << saved.device.input << "', reopened " << actual << ", document " << inSession
             << ", dirty " << (int) dirty << ", notice " << (int) warning << ", OBS peak " << audio.obs.peak
             << " (A=0.125 B=0.5), resaved " << resaved.device.input;
    r.require (saved.device.input == "Device A" && actual == "Device A" && inSession == "Device A"
               && std::abs (audio.obs.peak - 0.125f) < epsilon && resaved.device.input == "Device A", observed.toStdString());
}

void groupPower (rc::Result& r)
{
    Mixer m (r);
    m.engine.getPluginHost().getFormatManager().addFormat (std::make_unique<GainFormat>());
    m.chain().addPlugin (std::make_unique<TestGainPlugin> (0.5f));
    m.doc.markDirty();
    const auto slotId = m.chain().getSlot (0).state.slotId;
    r.require (m.doc.addPluginGroup (m.mic()) == 0, "Create group 1");
    m.doc.setPluginGroupMember (m.mic(), 0, slotId, true);

    const auto level = [&]
    {
        m.render (100, 0.5f);   // let the bypass transition finish
        return m.render (100, 0.5f).phones.peak;
    };
    r.require (std::abs (level() - 0.25f) < epsilon, "Audible half-gain effect");
    click (control<juce::TextButton> (m.card(), "1"));
    r.require (std::abs (level() - 0.5f) < epsilon, "Group OFF restores dry audio");
    click (control<juce::Button> (m.card(), tr ("체인 열기")));
    auto& drawer = control<ChainDrawer> (*m.main);
    auto& power = control<juce::ToggleButton> (drawer);
    r.require (! power.getToggleState(), "Power shows bypass before the click");
    if (power.isEnabled()) click (power);
    click (control<juce::Button> (drawer, juce::String::fromUTF8 ("✕")));
    r.require (! drawer.isVisible(), "Close chain");

    juce::String observed;
    const auto checkOff = [&]
    {
        r.require (m.chain().getNumSlots() == 1 && m.chain().getSlot (0).plugin != nullptr
                   && m.chain().getSlot (0).state.slotId == slotId, "Same live plug-in");
        const auto& group = m.doc.getSession().channels.at (0).pluginGroups.at (0);
        r.require (group.slots.size() == 1 && group.slots.front() == slotId, "Still in group 1");
        const auto state = ControlState::capture (m.doc, m.main->getMuteGroups(), m.engine.isDeviceRunning());
        const bool deckOff = state.projection.channels.at (0).pluginGroups.at (0).off;
        const bool cardOff = control<juce::TextButton> (m.card(), "1").getToggleState();
        const bool bypassed = m.chain().getSlot (0).bypassed.load();
        const float peak = level();
        observed << " card OFF " << (int) cardOff << ", Stream Deck OFF " << (int) deckOff
                 << ", bypass " << (int) bypassed << ", peak " << peak;
        return cardOff && deckOff && bypassed && std::abs (peak - 0.5f) < epsilon;
    };
    observed << "Dry 0.5, after power:";
    const bool afterPower = checkOff();
    const auto file = m.saveAs ("Group");
    const auto generation = m.doc.getSessionGeneration();
    m.main->openSession (file);
    r.require (m.doc.getSessionGeneration() != generation && m.doc.getFile() == file, "Reload saved group");
    observed << "; after reopen:";
    const bool afterReopen = checkOff();
    r.require (afterPower && afterReopen, observed.toStdString());
}

void masterToAux (rc::Result& r)
{
    Mixer m (r);
    m.enableObs();
    click (control<juce::Button> (*m.main, tr ("+ 억스 채널 추가")));
    r.require (m.doc.getSession().auxes.size() == 1, "Create AUX1");
    const auto direct = m.render (1000, 0.25f);
    click (control<juce::Button> (m.card(), "AUX1"));
    const auto both = m.render (1000, 0.25f);
    r.require (std::abs (direct.obs.peak - 0.25f) < epsilon && std::abs (both.obs.peak - 0.5f) < epsilon
               && std::abs (both.phones.peak - 0.5f) < epsilon, "Both paths at unity");
    click (control<juce::Button> (m.card(), tr ("마스터")));
    const auto change = m.render (10, 0.25f);
    const auto aux = m.render (1000, 0.25f);
    r.require (! m.doc.getSession().channels.at (0).output.master && m.doc.getSession().channels.at (0).auxSends.size() == 1
               && std::abs (aux.phones.peak - 0.25f) < epsilon && std::abs (aux.obs.peak - 0.25f) < epsilon,
               "Only AUX1 remains after settling");

    // Identical phase at every block start. A fade must retain some of the
    // original route on the first sample, before reaching the AUX-only level.
    juce::String observed;
    observed << "AUX1 on: OBS " << juce::String (direct.obs.last, 6) << " -> " << both.obs.first
             << ", master off: OBS " << juce::String (both.obs.last, 6) << " -> " << change.obs.first
             << ", phones " << juce::String (both.phones.last, 6) << " -> " << change.phones.first
             << " in one sample, settled AUX only " << aux.obs.first;
    r.require (change.obs.first > aux.obs.first + epsilon && change.phones.first > aux.phones.first + epsilon,
               observed.toStdString());
}

class Audit1212L1vTests final : public juce::UnitTest
{
public:
    Audit1212L1vTests() : UnitTest ("Audit1212 L1v", "LiveMix") {}

    void runTest() override
    {
        const auto report = [this] (const rc::Result& result)
        {
            beginTest (juce::String (result.name));
            for (const auto& assertion : result.assertions)
                expect (assertion.first, juce::String (assertion.second));
        };
        rc::run (report, "audit1212 L1v-1: 뮤트 중 입력한 소리가 딜레이로 새지 않는다", mutedDelay);
        rc::run (report, "audit1212 L1v-2: 새 세션을 다시 열면 저장 당시 장치로 OBS에 보낸다", sessionDevice);
        rc::run (report, "audit1212 L1v-4: 체인 전원을 눌러도 OFF 그룹의 효과는 꺼져 있다", groupPower);
        rc::run (report, "audit1212 L1v-7: AUX1만 남길 때 마스터 경로가 서서히 꺼진다", masterToAux);
    }
};

static Audit1212L1vTests audit1212L1vTests;
} // namespace
} // namespace gocue::tests
