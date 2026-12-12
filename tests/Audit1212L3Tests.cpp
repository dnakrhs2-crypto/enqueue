#include "LiveMixI18nShots.h"
#include "livemix017/r5/RecorderChecks.h"
#include "../livemix/src/ui/MainComponent.h"
#include "ui/studio/StudioTimeline.h"
#include "ui/studio/StudioWindow.h"
#include "studio/StudioAudio.h"

namespace gocue::tests
{
namespace
{
using namespace livemix;
using namespace livemix::studio;
namespace rc = livemix::recording::checks;
using Point = juce::Point<float>;
constexpr int rate = 48000, block = rate / 100;   // 10 ms
constexpr float original = 0.125f, marker = 0.5f;

// Two-input version of LiveMixI18nShotsTests' fake device. The driver delivers blocks
// offline through JUCE and can disappear from the list while LiveMix retries the open.
class Interface final : public juce::AudioIODevice
{
public:
    Interface() : AudioIODevice ("USB", "ASIO") {}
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
    juce::StringArray getDeviceNames (bool) const override { return connected ? juce::StringArray { "USB" } : juce::StringArray(); }
    int getDefaultDeviceIndex (bool) const override { return connected ? 0 : -1; }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    int getIndexOfDevice (juce::AudioIODevice*, bool) const override { return getDefaultDeviceIndex (true); }
    juce::AudioIODevice* createDevice (const juce::String&, const juce::String&) override { return connected ? new Interface : nullptr; }
    bool connected = true;
};

bool pumpUntil (const std::function<bool()>& done)
{
    return rc::waitFor ([&] { i18nshots::dispatch(); return done(); }, 5000);
}

template <typename T>
T& component (juce::Component& parent, const juce::String& id)
{
    auto* found = i18nshots::findComponent (parent, [&] (auto& c) { return c.getComponentID() == id; });
    if (auto* control = dynamic_cast<T*> (found)) return *control;
    throw std::runtime_error ("Missing control " + id.toStdString());
}

juce::MouseEvent mouse (juce::Component& target, Point at, Point down, bool pressed, bool dragged)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), at,
             juce::ModifierKeys (pressed ? juce::ModifierKeys::leftButtonModifier : 0),
             1.0f, 0, 0, 0, 0, &target, &target, now, down, now, 1, dragged };
}

struct Mixer
{
    rc::Temp temp;
    LiveMixSettings settings { temp.path.getChildFile ("settings") };
    MixEngine engine { "Local\\LiveMix.AuditL3." + juce::Uuid().toString() };
    MixDocument doc { engine };
    std::unique_ptr<livemix::MainComponent> main;
    rc::Result& check;

    explicit Mixer (rc::Result& r) : check (r)
    {
        settings.setRecordingOptions ({ recording::Format::wav, 320, temp.path.getFullPathName().toStdString() });
        engine.getDeviceManager().addAudioDeviceType (std::make_unique<InterfaceType>());
        const auto error = engine.openDevice ({ "ASIO", "USB", "USB", block, rate });
        check.require (error.isEmpty() && engine.isDeviceRunning() && engine.getNumDeviceInputs() == 2,
                       "Open both inputs " + error.toStdString());
        doc.applyToEngine();
        const auto id = doc.getSession().channels.front().id;
        doc.renameChannel (id, "Vocal");
        doc.setChannelInput (id, 0, false);
        ObsPluginActions obs;
        obs.roots = [root = temp.path] { return ObsPluginInstaller::Roots { root, root, root, [] { return false; }, {} }; };
        main = std::make_unique<livemix::MainComponent> (doc, settings, obs);
        main->setSize (1440, 900);
        main->setVisible (true);
    }

    // As in LiveMixStudioTests, measure playback with silent inputs.
    float render (int ms, float left = 0, float right = 0)
    {
        auto* device = dynamic_cast<Interface*> (engine.getDeviceManager().getCurrentAudioDevice());
        if (! device || ! device->isPlaying()) throw std::runtime_error ("No audio callback");
        juce::AudioBuffer<float> input (2, block), output (2, block);
        const double hz = left == original ? 500.0 : 1000.0;
        for (int i = 0; i < block; ++i)
        {
            const auto tone = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate);
            input.setSample (0, i, left * tone);
            input.setSample (1, i, right * tone);
        }
        float peak = 0;
        for (int t = 0; t < ms; t += 10)
        {
            device->process (input, output);
            peak = std::max (peak, output.getMagnitude (0, block));
        }
        return peak;
    }
};

struct Studio : Mixer
{
    StudioWindow& window = main->getStudioWindow();
    StudioController& control = window.getController();
    juce::Component& content = *window.getContentComponent();
    StudioTimeline& timeline = component<StudioTimeline> (content, "studio-timeline");

    explicit Studio (rc::Result& r) : Mixer (r)
    {
        const auto folder = temp.path.getChildFile ("Session");
        check.require (folder.createDirectory().wasOk() && control.useFolder (folder, false).wasOk(), "Create session");
        window.open (main.get());
        check.require (control.getSession().tracks.size() == 1 && ! track().stereo, "One mono Vocal track");
    }

    const Track& track() const { return control.getSession().tracks.front(); }

    void key (int code, int mods = 0)
    {
        check.require (content.keyPressed (juce::KeyPress (code, mods, 0)), "Studio shortcut");
        content.keyStateChanged (false);
    }

    void startTake()
    {
        if (! track().recArm)
        {
            auto& headers = component<juce::Component> (content, "studio-headers");
            const Point arm (38, (float) timeline.laneTop (0) + 32);
            headers.mouseDown (mouse (headers, arm, arm, true, false));
            headers.mouseUp (mouse (headers, arm, arm, false, false));
        }
        key ('R');
        check.require (track().recArm && control.isRecording(), "Arm Vocal and start with R");
    }

    void stop() { component<juce::Button> (content, "studio-stop").onClick(); }

    float play (Frames from, int ms)
    {
        control.setPlayhead (from);
        component<juce::Button> (content, "studio-play").onClick();
        check.require (control.isPlaying() && control.getPlayhead() == from, "Start playback at the insertion point");
        const auto peak = render (ms);
        stop();
        return peak;
    }
};

float peakFrom (const rc::Wave& wav, size_t first)
{
    if (first >= wav.left.size()) return 0;
    const auto peak = [first] (const auto& samples)
    {
        const auto [lo, hi] = std::minmax_element (samples.begin() + first, samples.end());
        return std::max (-*lo, *hi) / 8388608.0f;
    };
    return std::max (peak (wav.left), peak (wav.right));
}

void copiedSession (rc::Result& r)
{
    Studio s (r);
    s.startTake();
    s.render (3000, original);
    s.stop();
    s.key ('S', juce::ModifierKeys::ctrlModifier);
    r.require (! s.control.isDirty() && s.track().clips.size() == 1, "Save the first take");
    const auto first = s.track().clips.front();
    r.require (first.length == 3 * rate && peakFrom (rc::wave (r, first.file), 0) == original, "Original WAV");

    // The file chosen by 레코딩 > 불러오기 is the only file copied.
    const auto file = s.control.getFile();
    const auto copy = s.temp.path.getChildFile ("Copy").getChildFile (file.getFileName());
    r.require (copy.getParentDirectory().createDirectory().wasOk() && file.copyFileTo (copy)
               && s.control.open (copy).wasOk(), "Open the copied .lmrec");
    s.window.open (s.main.get());
    s.timeline.revealPlayhead();
    r.require (s.track().clips.size() == 1 && ! s.track().recArm && s.control.getPlayhead() == first.end(),
               "The new take starts after the old region");
    const auto missing = s.track().clips.front().file;
    r.require (missing.isAChildOf (copy.getParentDirectory()) && ! missing.exists(), "Missing local source");

    s.startTake();
    s.render (2000, marker);
    // Five offline seconds exceed the four-second FIFO. Let the writer checkpoint the first second.
    const auto live = s.engine.getStudio().takesInProgress();
    r.require (live.size() == 1 && rc::waitFor ([&]
    {
        auto reader = audio::openWave (live.front().second.file);
        return reader && reader->lengthInSamples >= rate;
    }), "First checkpoint of the new take");
    s.render (3000, marker);
    s.stop();
    r.require (s.track().clips.size() == 2 && s.track().clips.back().position == first.end()
               && s.track().clips.back().length == 5 * rate, "Five seconds appended without overlap");
    const auto next = s.track().clips.back().file;
    const auto appended = rc::wave (r, next);
    r.require (appended.left.size() == 5 * rate && peakFrom (appended, 0) == marker, "New five-second WAV");
    const float beforeUndo = s.play (0, 3000);
    s.key ('Z', juce::ModifierKeys::ctrlModifier);
    r.require (s.track().clips.size() == 1 && s.track().clips.front().id == first.id, "Undo removed only the new region");
    const float afterUndo = s.play (0, 3000);

    ExportOptions options;
    options.folder = s.temp.path.getChildFile ("Export");
    s.control.exportAsync (options, {}, {});
    r.require (pumpUntil ([&] { return ! s.control.isExporting(); }), "Export after undo completed");
    const auto files = rc::paths (options.folder);
    // A missing source can fail export. No exported audio may come from the undone take.
    const float exported = files.empty() ? 0 : peakFrom (rc::wave (r, files.front()), 0);
    juce::String observed;
    observed << "Missing " << missing.getFileName() << ", new " << next.getFileName()
             << ", first 3 s peaks before undo " << beforeUndo << ", after undo " << afterUndo
             << ", exported WAVs " << (int) files.size() << ", export peak " << exported;
    r.require (next != missing && beforeUndo == 0 && afterUndo == 0 && exported == 0, observed.toStdString());
}

void stereoSwitch (rc::Result& r)
{
    Studio s (r);
    s.startTake();
    s.render (1000, original);
    auto* toggle = dynamic_cast<juce::ToggleButton*> (i18nshots::findComponent (*s.main, [] (juce::Component& c)
    {
        auto* b = dynamic_cast<juce::ToggleButton*> (&c);
        return b && b->findParentComponentOfClass<ChannelCard>() && b->getButtonText() == tr ("스테레오");
    }));
    r.require (toggle && toggle->isVisible() && ! toggle->getToggleState(), "Mic 1 is mono");
    if (toggle->isEnabled())
    {
        toggle->triggerClick();
        r.require (pumpUntil ([&] { return s.doc.getSession().channels.front().stereo && s.track().stereo; }),
                   "Mixer and recording track switched to stereo");
    }
    const bool stereo = s.doc.getSession().channels.front().stereo;
    const bool continued = s.control.isRecording();
    const auto id = s.track().id;
    s.control.readInputLevel (id, 0);
    s.control.readInputLevel (id, 1);
    s.render (2000, 0, marker);
    const auto left = s.control.readInputLevel (id, 0), right = s.control.readInputLevel (id, 1);
    if (stereo) r.require (left == 0 && right == marker, "Only input 2 reaches the recording meters");
    if (s.control.isRecording()) s.stop();
    r.require (! s.track().clips.empty(), "Keep the mono audio captured before switching");
    const auto wav = rc::wave (r, s.track().clips.front().file);
    r.require (wav.left.size() >= rate && *std::max_element (wav.left.begin(), wav.left.begin() + rate) == rc::q24 (original),
               "The first second contains input 1");
    const float recorded = peakFrom (wav, rate);
    const float played = s.play (rate, 500);
    juce::String observed;
    observed << "Stereo " << (int) stereo << ", still recording " << (int) continued
             << ", input L/R " << left << "/" << right << ", WAV channels " << (int) wav.channels
             << ", frames " << (int) wav.left.size() << ", after switch WAV peak " << recorded << ", playback " << played;
    r.require (! stereo || (! continued && wav.left.size() == rate) || (recorded == marker && played == marker),
               observed.toStdString());
}

void stoppedDevice (rc::Result& r)
{
    Mixer m (r);
    m.render (100, original);
    auto& manager = m.engine.getDeviceManager();
    auto& status = component<juce::Label> (*m.main, "device-status");
    auto& master = component<RecordingButton> (*m.main, "recording");
    dynamic_cast<InterfaceType&> (*manager.getCurrentDeviceTypeObject()).connected = false;
    manager.closeAudioDevice();   // JUCE forwards audioDeviceStopped to the live engine
    m.main->deviceChanged();
    r.require (pumpUntil ([&] { return ! m.engine.isDeviceRunning() && status.getText() == tr ("오디오 멈춤"); }),
               "Main window shows stopped audio after disconnect");
    r.require (master.isVisible() && master.isEnabled(), "Open simple recording from the master");
    master.onClick();
    RecordingWindow* window = nullptr;
    for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* w = dynamic_cast<RecordingWindow*> (juce::TopLevelWindow::getTopLevelWindow (i)))
            window = w;
    r.require (window && window->isVisible(), "Recording window opened");
    auto& panel = *window->getContentComponent();
    auto& record = component<RecordingButton> (panel, "record");
    auto& error = component<juce::Label> (panel, "recording-error");
    auto& wav = component<juce::Button> (panel, "format-wav");
    wav.onClick();
    r.require (wav.getToggleState() && record.isEnabled(), "WAV selected and record enabled");
    record.onClick();
    r.require (pumpUntil ([&] { return ! window->isVisible() || error.isVisible(); }), "Recording request resolved");
    const bool hidden = ! window->isVisible();
    const auto start = juce::Time::getMillisecondCounterHiRes();
    if (hidden)
        r.require (pumpUntil ([&] { return juce::Time::getMillisecondCounterHiRes() - start >= 2000; }),
                   "Two seconds with the device still disconnected");
    const auto live = m.engine.getRecorder().snapshot();
    const bool red = master.red;
    const auto label = master.getButtonText();
    r.require (! m.engine.isDeviceRunning(), "Device stayed disconnected");
    if (live.state == recording::State::recording)
    {
        if (hidden) master.onClick();
        r.require (window->isVisible() && record.stop && record.isEnabled(), "Reopen and stop");
        record.onClick();
        r.require (pumpUntil ([&] { return m.engine.getRecorder().snapshot().state == recording::State::idle; }),
                   "Writer finished");
    }
    const auto files = rc::paths (m.temp.path);
    juce::String observed;
    observed << "Window hidden " << (int) hidden << ", master red after 2 s " << (int) red << " (" << label
             << "), captured " << (juce::int64) live.capturedFrames << " frames, WAVs " << (int) files.size();
    if (! files.empty())
    {
        auto reader = audio::openWave (files.front());
        observed << ", " << files.front().getSize() << " bytes, WAV frames " << (reader ? reader->lengthInSamples : -1);
    }
    r.require (! hidden && error.isVisible() && ! red && live.state != recording::State::recording && files.empty(),
               observed.toStdString());
}

void dragDuringPlayback (rc::Result& r)
{
    Studio s (r);
    const auto take = [&] (Frames start, int ms)
    {
        s.control.setPlayhead (start);
        s.startTake();
        s.render (ms, original);
        s.stop();
    };
    take (rate / 2, 1000);
    take (2 * rate, 500);
    take (4 * rate, 500);
    r.require (s.track().clips.size() == 3, "Three separate regions");
    const auto first = s.track().clips.front(), last = s.track().clips.back();
    auto& view = s.timeline;
    s.window.setSize (s.window.getWidth() + 960 - view.getWidth(), s.window.getHeight());
    s.control.setPlayhead (0);
    for (int i = 0; i < 5; ++i) s.key ('H');
    r.require (view.getStart() == 0 && view.getPixelsPerSecond() == 320 && std::abs (view.visibleSeconds() - 3) < 0.2,
               "About three seconds visible after H");
    s.key (juce::KeyPress::spaceKey);
    s.render (1000);
    view.tick (false);
    r.require (s.control.isPlaying() && s.control.getPlayhead() == rate, "Space starts playback");

    const Point down (320, (float) view.laneTop (0) + 68);  // lower half of the first region
    const auto held = down.translated (32, 0);              // 100 ms to the right
    view.mouseDown (mouse (view, down, down, true, false));
    view.mouseDrag (mouse (view, held, down, true, true));
    const auto expected = first.position + rate / 10;
    r.require (s.track().clips.front().position == expected, "Preview moved by 100 ms");

    // StudioWindow ticks at 30 Hz. mouseDown requests JUCE drag auto-repeat every 40 ms,
    // including a stationary pointer. Drive both from the offline audio clock.
    for (int ms = 10; ms <= 2400; ms += 10)
    {
        s.render (10);
        if (ms * 30 / 1000 != (ms - 10) * 30 / 1000) view.tick (false);
        if (ms % 40 == 0) view.mouseDrag (mouse (view, held, down, true, true));
    }
    const double page = view.getStart();
    view.mouseUp (mouse (view, held, down, false, true));
    const auto& session = s.control.getSession();
    const auto* moved = session.findClip (first.id).second;
    const auto* neighbour = session.findClip (last.id).second;
    const auto position = moved ? moved->position : -1;
    const bool intact = neighbour && neighbour->position == last.position && neighbour->length == last.length;
    juce::String observed;
    observed << "View " << view.visibleSeconds() << " s, page start " << page << " s, preview "
             << (double) expected / rate << " s, drop " << (double) position / rate
             << " s, region at 4 s intact " << (int) intact << ", regions " << (int) s.track().clips.size();
    s.stop();
    s.key ('Z', juce::ModifierKeys::ctrlModifier);
    r.require (s.track().clips.size() == 3 && s.track().clips.front().position == first.position
               && s.track().clips.back().id == last.id, "One undo restores the drag");
    r.require (position == expected && intact, observed.toStdString());
}

class Audit1212L3Tests final : public juce::UnitTest
{
public:
    Audit1212L3Tests() : UnitTest ("Audit1212 L3", "LiveMix") {}

    void runTest() override
    {
        const auto report = [this] (const rc::Result& result)
        {
            beginTest (juce::String (result.name));
            for (const auto& assertion : result.assertions)
                expect (assertion.first, juce::String (assertion.second));
        };
        rc::run (report, "audit1212 L3-1: 세션만 복사한 뒤 누락된 리전에 새 녹음이 섞이지 않는다", copiedSession);
        rc::run (report, "audit1212 L3-2: 스테레오 전환 시 오른쪽 입력을 보존하거나 테이크를 끝낸다", stereoSwitch);
        rc::run (report, "audit1212 L3-3: 오디오 멈춤 상태에서 간단 레코딩 시작을 거부한다", stoppedDevice);
        rc::run (report, "audit1212 L3-4: 재생 중에도 드래그한 거리만큼만 리전이 이동한다", dragDuringPlayback);
    }
};

static Audit1212L3Tests audit1212L3Tests;
} // namespace
} // namespace gocue::tests
