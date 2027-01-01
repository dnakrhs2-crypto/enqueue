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
    int current = 512, refuseOpen = 0, refuseStart = 0, actual = 0;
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
            period = owner.actual ? owner.actual : frames;
            opened = true;
            return {};
        }
        void close() override { opened = false; }
        bool isOpen() override { return opened; }
        void start (juce::AudioIODeviceCallback* callback) override
        {
            playing = period != owner.refuseStart;
            if (playing) callback->audioDeviceAboutToStart (this);
        }
        void stop() override { playing = false; }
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
                    if (input)
                        for (const auto& output : AudioBackends::coreAudioEndpoints (false))
                            expect (AudioBackends::sameContainer (entry.name, output.name) == (entry.id == output.id));
                    logMessage (entry.name + " id=" + juce::String (entry.id) + " channels=" + juce::String (entry.channels)
                                + " rate=" + juce::String (entry.rate) + " bits=" + juce::String (entry.bits)
                                + (entry.floatingPoint ? " float" : " integer"));
                }
            }
        }
        expect (manager.getCurrentAudioDevice() == nullptr);

        beginTest ("an automatic output matches the producer without lengthening a shorter period");
        OutputType type;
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
    }
};
static LiveMixCoreAudioTests coreAudioTests;
}
