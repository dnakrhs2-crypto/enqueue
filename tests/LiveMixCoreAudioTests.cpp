#include "AudioBackends.h"
#include "MonitorOutput.h"

namespace gocue::livemix
{
namespace
{
struct OutputType final : juce::AudioIODeviceType
{
    explicit OutputType (const juce::String& type = "CoreAudio") : AudioIODeviceType (type) {}
    juce::Array<int> sizes { 128, 256, 512 }, requests;
    int current = 512, refuseOpen = 0, refuseStart = 0, actual = 0, starts = 0;
    double rate = 48000;

    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool) const override { return { "Phones" }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    int getIndexOfDevice (juce::AudioIODevice*, bool) const override { return 0; }
    struct Device final : juce::AudioIODevice
    {
        explicit Device (OutputType& t) : AudioIODevice ("Phones", t.getTypeName()), owner (t), period (t.current), rate (t.rate) {}
        OutputType& owner;
        int period;
        double rate;
        bool opened = false, playing = false;
        juce::AudioIODeviceCallback* attached = nullptr;
        juce::StringArray getInputChannelNames() override { return {}; }
        juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
        juce::Array<double> getAvailableSampleRates() override { return { 44100, 48000 }; }
        juce::Array<int> getAvailableBufferSizes() override { return owner.sizes; }
        int getDefaultBufferSize() override { return 512; }
        juce::String open (const juce::BigInteger&, const juce::BigInteger&, double hz, int frames) override
        {
            owner.requests.add (frames);
            if (frames == owner.refuseOpen) return "driver refused period";
            rate = hz;
            owner.current = period = owner.actual ? owner.actual : frames;
            opened = true;
            return {};
        }
        void close() override { opened = false; }
        bool isOpen() override { return opened; }
        void start (juce::AudioIODeviceCallback* callback) override
        {
            ++owner.starts;
            playing = period != owner.refuseStart;
            if (playing)
            {
                attached = callback;
                callback->audioDeviceAboutToStart (this);
            }
        }
        void stop() override
        {
            if (attached) attached->audioDeviceStopped();
            attached = nullptr;
            playing = false;
        }
        bool isPlaying() override { return playing; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return period; }
        double getCurrentSampleRate() override { return rate; }
        int getCurrentBitDepth() override { return 32; }
        juce::BigInteger getActiveInputChannels() const override { return {}; }
        juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (3); }
        int getInputLatencyInSamples() override { return 0; }
        int getOutputLatencyInSamples() override { return 96; }
    };
    juce::AudioIODevice* createDevice (const juce::String&, const juce::String&) override { return new Device (*this); }
};
}

class LiveMixCoreAudioTests final : public juce::UnitTest
{
public:
    LiveMixCoreAudioTests() : UnitTest ("LiveMix CoreAudio device list", "LiveMix") {}

    void runTest() override
    {
        beginTest ("list input and output endpoints independently without opening a device");
        juce::AudioDeviceManager manager;
        expect (AudioBackends::availableTypes (manager).contains ("CoreAudio"));
        for (auto* type : manager.getAvailableDeviceTypes())
        {
            if (type->getTypeName() != "CoreAudio") continue;
            type->scanForDevices();
            for (bool input : { true, false })
            {
                const auto names = type->getDeviceNames (input);
                const int index = type->getDefaultDeviceIndex (input);
                logMessage (juce::String (input ? "inputs: " : "outputs: ") + names.joinIntoString (", ")
                            + " (default: " + names[index] + ")");
                expect (names.isEmpty() || juce::isPositiveAndBelow (index, names.size()));
                const auto endpoints = AudioBackends::coreAudioEndpoints (input);
                expectEquals (endpoints.size(), names.size());
                for (int i = 0; i < endpoints.size(); ++i)
                {
                    const auto& entry = endpoints.getReference (i);
                    expectEquals (entry.name, names[i]);
                    expect (entry.id != 0 && entry.channels > 0);
                    auto current = AudioBackends::coreAudioEndpoint (names[i], input);
                    current.bits = -1;
                    current.rate = -1.0;
                    current.floatingPoint = ! entry.floatingPoint;
                    current.refreshFormat (input);
                    expect (current.id == entry.id && current.bits == entry.bits && current.rate == entry.rate
                            && current.floatingPoint == entry.floatingPoint);
                    if (! input)
                        expect (current.bufferFrames > 0 && current.nominalRate > 0.0 && current.outputLatency >= current.bufferFrames);
                    if (input)
                        for (const auto& output : AudioBackends::coreAudioEndpoints (false))
                            expect (AudioBackends::sameContainer (entry.name, output.name) == (entry.id == output.id));
                    logMessage (entry.name + " id=" + juce::String (entry.id) + " channels=" + juce::String (entry.channels)
                                + " rate=" + juce::String (entry.rate) + " bits=" + juce::String (entry.bits)
                                + (entry.floatingPoint ? " float" : " integer") + " nominal=" + juce::String (entry.nominalRate)
                                + " output frames=" + juce::String (entry.bufferFrames));
                }
            }
        }
        expect (manager.getCurrentAudioDevice() == nullptr);

        beginTest ("an automatic output matches the producer without lengthening a shorter period");
        OutputType type, phones, sticky;
        OutputType windows ("Windows Audio");
        MonitorOutput monitor;
        auto start = [&] (double hz, int frames, int explicitPeriod = 0)
        {
            type.requests.clear();
            expect (monitor.start (type, "Phones", hz, frames, explicitPeriod).isEmpty());
            expect (monitor.isRunning());
            expectEquals (monitor.getOutputSampleRate(), type.rate);
        };
        start (48000, 256);
        expectEquals (monitor.getOutputPeriod(), 256);
        start (48000, 128);
        expectEquals (monitor.getOutputPeriod(), 128);
        start (48000, 128, 512);
        expectEquals (monitor.getOutputPeriod(), 512);
        type.current = 128;
        start (48000, 256);
        expectEquals (monitor.getOutputPeriod(), 128);

        beginTest ("fallback to the closest supported duration uses the output clock");
        type.current = 512;
        type.sizes = { 96, 192, 512 };
        start (48000, 128);
        expectEquals (monitor.getOutputPeriod(), 96);
        type.sizes = { 441, 480, 512 };
        start (44100, 441);
        expectEquals (monitor.getOutputPeriod(), 480);
        type.sizes = { 512 };
        start (48000, 256);
        expectEquals (monitor.getOutputPeriod(), 512);

        beginTest ("a refused open or start retries the previous period, and the next open chooses afresh");
        type.sizes = { 128, 256, 512 };
        type.refuseOpen = 256;
        start (48000, 256);
        expect (type.requests == juce::Array<int> { 256, 512 } && monitor.getOutputPeriod() == 512);
        type.refuseOpen = 0;
        type.refuseStart = 128;
        start (48000, 128);
        expect (type.requests == juce::Array<int> { 128, 512 } && monitor.getOutputPeriod() == 512);
        type.refuseStart = 0;
        start (48000, 128);
        expect (type.requests == juce::Array<int> { 128 } && monitor.getOutputPeriod() == 128);

        beginTest ("latency uses the actual output size and a Windows monitor retains its producer clock");
        type.actual = 256;
        start (48000, 128);
        expect (type.requests == juce::Array<int> { 128 } && monitor.getOutputPeriod() == 256);
        expectWithinAbsoluteError (monitor.getLatencyMs(), 3.0 + (96.0 + 2 * 256 + 128) / 48.0, 1.0e-6);
        windows.current = 128;
        expect (monitor.start (windows, "Phones", 44100, 256).isEmpty());
        expectEquals (monitor.getOutputSampleRate(), 44100.0);
        expectEquals (monitor.getOutputPeriod(), 256);

        beginTest ("CoreAudio keeps reporting the requested format while the output runs at another period or rate");
        expect (monitor.start (phones, "Phones", 48000, 128).isEmpty());
        auto checkClock = [&] (int frames, double nominal)
        {
            AudioBackends::CoreAudioEndpoint output;
            output.rate = 48000; // physical format, independent of the callback clock
            output.nominalRate = nominal;
            output.bufferFrames = frames;
            output.outputLatency = 96; // keep the latency contribution fixed to isolate the two ASRC periods
            phones.current = frames;
            expect (monitor.updateClock (output));
            const double target = 3.0 + 128.0 / 48.0 + 2000.0 * frames / nominal;
            logMessage (juce::String::formatted ("JUCE %d/%.0f HAL %d/%.0f ASRC %d/%.0f target %.6f ms latency %.6f ms opens %d starts %d",
                monitor.getDevice()->getCurrentBufferSizeSamples(), monitor.getDevice()->getCurrentSampleRate(),
                frames, nominal, monitor.getOutputPeriod(), monitor.getOutputSampleRate(),
                monitor.getTargetMs(), monitor.getLatencyMs(), phones.requests.size(), phones.starts));
            expectEquals (monitor.getOutputPeriod(), frames);
            expectEquals (monitor.getOutputSampleRate(), nominal);
            expectWithinAbsoluteError (monitor.getTargetMs(), target, 1.0e-6);
            expectWithinAbsoluteError (monitor.getLatencyMs(), target + 96000.0 / nominal, 1.0e-6);
        };
        checkClock (256, 48000);
        checkClock (256, 44100);
        const int starts = phones.starts;
        checkClock (256, 44100);
        expect (monitor.isRunning() && ! monitor.needsRestart() && phones.requests == juce::Array<int> { 128 } && phones.starts == starts);

        beginTest ("a device left at the automatic period follows a change back to a larger input buffer");
        auto select = [&] (int frames)
        {
            expect (monitor.start (sticky, "Phones", 48000, frames).isEmpty());
            logMessage ("input " + juce::String (frames) + " output " + juce::String (monitor.getOutputPeriod()));
            expectEquals (monitor.getOutputPeriod(), frames);
        };
        select (256);
        select (128);
        select (256);

        beginTest ("the same output follows a new session but an externally selected shorter period wins");
        select (128);
        monitor.stop();
        MonitorOutput next (&monitor);
        expect (next.start (sticky, "Phones", 48000, 256).isEmpty());
        expectEquals (next.getOutputPeriod(), 256);
        sticky.current = 128;
        expect (next.start (sticky, "Phones", 48000, 256).isEmpty());
        expectEquals (next.getOutputPeriod(), 128);
        next.stop();

        beginTest ("a refused change retries the period in use, not the original automatic limit");
        sticky.current = 512;
        select (128);
        sticky.requests.clear();
        sticky.refuseStart = 256;
        expect (monitor.start (sticky, "Phones", 48000, 256).isEmpty());
        expect (sticky.requests == juce::Array<int> { 256, 128 } && monitor.getOutputPeriod() == 128);
        sticky.refuseStart = 0;
        select (256);
        select (128);
        expect (monitor.start (sticky, "Other output", 48000, 256).isEmpty());
        expectEquals (monitor.getOutputPeriod(), 128);
    }
};
static LiveMixCoreAudioTests coreAudioTests;
}
