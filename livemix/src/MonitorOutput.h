#pragma once

#include "lm_asrc.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace gocue::livemix
{
#if JUCE_MAC
namespace AudioBackends { struct CoreAudioEndpoint; }
#endif
/** One producer (the graph) and one consumer (the output device). All storage and filter coefficients are
    prepared before either callback runs. start/stop require the producer to have been detached first. */
class MonitorOutput : private juce::AudioIODeviceCallback
{
public:
    explicit MonitorOutput ([[maybe_unused]] const MonitorOutput* previous = nullptr)
    {
       #if JUCE_MAC
        if (previous != nullptr) automatic = previous->automatic;
       #endif
    }
    ~MonitorOutput() override;
    juce::String start (juce::AudioIODeviceType& type, const juce::String& outputName,
                        double inputRate, int inputPeriod, int preferredOutputPeriod = 0, double preferredOutputRate = 0.0);
    void stop();
    /** Null channels produce silence, including blocks skipped by a busy graph. Full FIFO drops this block. */
    void push (const float* left, const float* right, int frames) noexcept;
    void pushChannels (const float* const* channels, int count, int frames) noexcept;
    int getOutputChannels() const noexcept { return width; }
    double getLatencyMs() const noexcept { return latencyMs; }
    double getTargetMs() const noexcept { return 1000.0 * target / inputRate; }
    /** FIFO fill immediately before a pull is the drift controller's measurement point. */
    double getFillMs() const noexcept;
    std::uint64_t getUnderruns() const noexcept { return underruns.load (std::memory_order_relaxed); }
    std::uint64_t getOverruns() const noexcept { return overruns.load (std::memory_order_relaxed); }
    double getOutputSampleRate() const noexcept { return outputRate; }
    int getOutputPeriod() const noexcept { return outputPeriod; }
   #if JUCE_MAC
    bool needsClockUpdate (const AudioBackends::CoreAudioEndpoint&) const;
    int getRequestedPeriod() const noexcept { return automatic.requested; }
    /** Message thread only, with the producer detached. Keep the device open at the period it actually took. */
    bool updateClock (const AudioBackends::CoreAudioEndpoint&);
   #endif
    bool isRunning() const noexcept { return running.load (std::memory_order_acquire); }
    /** Message thread only, for the format shown by the UI. */
    juce::AudioIODevice* getDevice() const noexcept { return device.get(); }
    double getInputSampleRate() const noexcept { return inputRate; }
    int getInputPeriod() const noexcept { return inputPeriod; }
    void requestRestart() noexcept;
    bool needsRestart() const noexcept { return restartRequested.load (std::memory_order_acquire); }
    double getRestartOutputRate() const noexcept { return restartOutputRate.load (std::memory_order_acquire); }
    int getRestartOutputPeriod() const noexcept { return restartOutputPeriod.load (std::memory_order_acquire); }

    /** Offline seam: no AudioIODevice. The nominal rates configure the ASRC; callers schedule independent clocks. */
    void prepareForTest (double producerRate, int producerPeriod, double consumerRate, int consumerPeriod, int channels = 2);
    void pullForTest (float* interleavedOutput, int frames) noexcept { pull (interleavedOutput, frames); }

private:
    friend struct MonitorOutputTestAccess;
    size_t sampleIndex (int frame, int channel = 0) const noexcept { return (size_t) frame * (size_t) width + (size_t) channel; }
    void prepare (double producerRate, int producerPeriod, double consumerRate, int consumerPeriod, int outputLatency);
    void resetConsumer() noexcept;
    void fadeOut (float* output, int made, int frames) noexcept;
    void releaseTail (float* output, int offset, int frames) noexcept;
    void pull (float* interleavedOutput, int frames) noexcept;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override { requestRestart(); }
    void audioDeviceError (const juce::String&) override { requestRestart(); }

    std::unique_ptr<juce::AudioIODevice> device;
   #if JUCE_MAC
    struct { juce::String name; int requested = 0, limit = 0; } automatic;
   #endif
    std::vector<float> fifo, outputScratch;
    std::vector<double> asrcStorage; // double alignment required by the shared C module
    lm_asrc* asrc = nullptr;
    lm_drift drift {};
    double inputRate = 48000.0, outputRate = 48000.0, target = 0.0, latencyMs = 0.0;
    int inputPeriod = 256, outputPeriod = 256;
    int fadeFrames = 240, fadeInRemaining = 0, fadeOutRemaining = 0;
    int width = 2;
    std::vector<float> lastOutput, tail;
    std::uint64_t capacity = 0;
    std::atomic<std::uint64_t> writePosition { 0 };
    std::atomic<std::uint64_t> readPosition { 0 };
    std::atomic<std::uint64_t> underruns { 0 }, overruns { 0 };
    std::atomic<bool> running { false };
    std::atomic<bool> restartRequested { false };
    std::atomic<double> restartOutputRate { 48000.0 };
    std::atomic<int> restartOutputPeriod { 256 };
    std::uint64_t observedOverruns = 0; // consumer only
    bool prefill = true;              // consumer only
    bool reseatingFill = false;
    double fillBias = 0.0, reseatSum = 0.0, reseatSeconds = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MonitorOutput)
};
} // namespace gocue::livemix
