#include "Localisation.h"
#include "MonitorOutput.h"
#include "MixModel.h"
#if JUCE_MAC
#include "AudioBackends.h"
#endif

#include <algorithm>
#include <cmath>

namespace gocue::livemix
{
static_assert (std::atomic<std::uint64_t>::is_always_lock_free);
static_assert (std::atomic<bool>::is_always_lock_free);
static_assert (std::atomic<double>::is_always_lock_free && std::atomic<int>::is_always_lock_free);

MonitorOutput::~MonitorOutput() { stop(); }

juce::String MonitorOutput::start (juce::AudioIODeviceType& type, const juce::String& outputName,
                                  double producerRate, int producerPeriod, int preferredOutputPeriod, double preferredOutputRate)
{
    stop();
    inputRate = producerRate;
    inputPeriod = producerPeriod;
    restartRequested.store (false, std::memory_order_release);
    if (outputName.isEmpty() || ! std::isfinite (producerRate) || producerRate <= 0.0 || producerPeriod <= 0)
        return tr ("모니터 장치 설정이 올바르지 않습니다.");
    device.reset (type.createDevice (outputName, {}));
    if (device == nullptr)
        return trf ("모니터 장치를 만들지 못했습니다: {0}", outputName);

    const auto availableChannels = device->getOutputChannelNames().size();
    if (availableChannels < 2)
    {
        stop();
        return tr ("모니터 장치에 출력 1-2가 필요합니다.");
    }
    const bool coreAudio = type.getTypeName() == "CoreAudio";
    width = coreAudio ? juce::jmin (MixSession::maxDeviceChannels, availableChannels) : 2;
    // Leave the separate output's clock alone. The ASRC bridges the rates.
    const bool automaticPeriod = coreAudio && preferredOutputPeriod <= 0;
    if (coreAudio && preferredOutputRate <= 0) preferredOutputRate = device->getCurrentSampleRate();
    if (automaticPeriod)
    {
        preferredOutputPeriod = device->getCurrentBufferSizeSamples();
        if (preferredOutputPeriod <= 0) preferredOutputPeriod = device->getDefaultBufferSize();
    }
    const auto rates = device->getAvailableSampleRates();
    double rate = preferredOutputRate > 0.0 ? preferredOutputRate : producerRate;
    if (! rates.contains (rate))
    {
        rate = device->getCurrentSampleRate();
        if (! rates.contains (rate)) rate = rates.isEmpty() ? producerRate : rates[0];
    }
    const auto sizes = device->getAvailableBufferSizes();
    const int wantedPeriod = preferredOutputPeriod > 0 ? preferredOutputPeriod : producerPeriod;
    const int originalPeriod = sizes.contains (wantedPeriod) ? wantedPeriod : device->getDefaultBufferSize();
    int period = originalPeriod;
    int limit = originalPeriod;
    if (automaticPeriod)
    {
       #if JUCE_MAC
        // Only our own previous automatic reduction can be undone, up to the pre-adjustment size.
        if (automatic.name == outputName && automatic.requested == preferredOutputPeriod)
            limit = automatic.limit;
       #endif
        // Match callback durations, including 44.1/48 kHz pairs. Never lengthen
        // an already shorter output period to match a larger input buffer.
        const double targetFrames = producerPeriod * rate / producerRate;
        for (const int size : sizes)
            if (size > 0 && size <= limit
                && std::abs (size - targetFrames) < std::abs (period - targetFrames))
                period = size;
    }
    const auto fail = [&] (const juce::String& error)
    {
        stop();
        // Some drivers list a size but refuse it on open or start. Retry once
        // with the original period as an explicit choice on a fresh device.
        if (period != originalPeriod && originalPeriod > 0)
            return start (type, outputName, producerRate, producerPeriod, originalPeriod, rate);
        return error;
    };
    juce::BigInteger outputs;
    outputs.setRange (0, width, true);
    const auto error = device->open ({}, outputs, rate, period);
    if (error.isNotEmpty()) return fail (error);
    if (! device->isOpen() || device->getActiveOutputChannels() != outputs
        || device->getCurrentSampleRate() <= 0.0 || device->getCurrentBufferSizeSamples() <= 0)
        return fail (tr ("모니터 장치의 출력 1-2를 열지 못했습니다."));
    prepare (producerRate, producerPeriod, device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples(),
             device->getOutputLatencyInSamples());
    device->start (this);
    const auto startError = device->getLastError();
    if (startError.isNotEmpty()) return fail (startError);
    if (! device->isPlaying() || ! isRunning())
        return fail (tr ("모니터 장치를 시작하지 못했습니다."));
   #if JUCE_MAC
    // CoreAudio's reopen() deliberately reports the requested values, even after a successful start.
    if (coreAudio && ! updateClock (AudioBackends::coreAudioEndpoint (outputName, false)))
        return fail (tr ("모니터 장치를 시작하지 못했습니다."));
    if (automaticPeriod) automatic = { outputName, period, limit };
    else if (period != automatic.requested || automatic.name != outputName) automatic = {};
   #endif
    return {};
}

#if JUCE_MAC
bool MonitorOutput::needsClockUpdate (const AudioBackends::CoreAudioEndpoint& output) const
{
    return output.bufferFrames > 0 && output.nominalRate > 0.0
        && (output.bufferFrames != outputPeriod || ! juce::approximatelyEqual (output.nominalRate, outputRate)
            || ! juce::approximatelyEqual (latencyMs, 1000.0 * output.outputLatency / outputRate + getTargetMs()));
}

bool MonitorOutput::updateClock (const AudioBackends::CoreAudioEndpoint& output)
{
    if (! needsClockUpdate (output)) return true;
    if (output.bufferFrames == outputPeriod && juce::approximatelyEqual (output.nominalRate, outputRate))
        latencyMs = 1000.0 * output.outputLatency / outputRate + getTargetMs();
    else
    {
        // CoreAudio stop() detaches and joins just the callback. Do not close/open the device
        // or write the rejected size again. Both FIFO users are now detached.
        device->stop();
        prepare (inputRate, inputPeriod, output.nominalRate, output.bufferFrames, output.outputLatency);
        device->start (this);
    }
    return device->isPlaying() && isRunning() && device->getLastError().isEmpty();
}
#endif

void MonitorOutput::stop()
{
    if (device != nullptr)
    {
        device->stop(); // joins the consumer before its storage can be reused
        device->close();
        device.reset();
    }
    running.store (false, std::memory_order_release);
    restartRequested.store (false, std::memory_order_release); // an owner stop/failure is not a driver restart request
}

void MonitorOutput::prepare (double producerRate, int producerPeriod, double consumerRate, int consumerPeriod, int outputLatency)
{
    inputRate = producerRate;
    inputPeriod = producerPeriod;
    outputRate = consumerRate;
    outputPeriod = consumerPeriod;
    restartOutputRate.store (consumerRate, std::memory_order_relaxed);
    restartOutputPeriod.store (consumerPeriod, std::memory_order_relaxed);
    restartRequested.store (false, std::memory_order_release);
    fadeFrames = juce::jmax (1, (int) (0.005 * outputRate));
    fadeOutRemaining = 0;
    lastOutput.assign ((size_t) width, 0.0f);
    tail.assign ((size_t) width, 0.0f);
    target = 2.0 * consumerPeriod * producerRate / consumerRate + producerPeriod + 0.003 * producerRate;
    capacity = 1;
    const double required = juce::jmax (0.25 * inputRate, 2.0 * target + producerPeriod);
    while ((double) capacity < required) capacity <<= 1;
    fifo.assign ((size_t) capacity * (size_t) width, 0.0f);
    outputScratch.assign (sampleIndex (outputPeriod), 0.0f);
    asrcStorage.resize ((lm_asrc_size (width) + sizeof (double) - 1) / sizeof (double));
    asrc = reinterpret_cast<lm_asrc*> (asrcStorage.data());
    lm_asrc_init (asrc, width, inputRate, outputRate);
    writePosition.store (0, std::memory_order_relaxed);
    readPosition.store (0, std::memory_order_relaxed);
    underruns.store (0, std::memory_order_relaxed);
    overruns.store (0, std::memory_order_relaxed);
    observedOverruns = 0;
    fillBias = 0.0;
    lm_drift_init (&drift, target, outputRate / outputPeriod);
    resetConsumer();
    latencyMs = 1000.0 * outputLatency / outputRate + getTargetMs();
}

void MonitorOutput::prepareForTest (double producerRate, int producerPeriod, double consumerRate, int consumerPeriod, int channels)
{
    stop();
    jassert (producerRate > 0.0 && consumerRate > 0.0 && producerPeriod > 0 && consumerPeriod > 0);
    width = channels;
    prepare (producerRate, producerPeriod, consumerRate, consumerPeriod, 0);
    running.store (true, std::memory_order_release);
}

void MonitorOutput::push (const float* left, const float* right, int frames) noexcept
{
    const float* stereo[] { left, right };
    pushChannels (stereo, 2, frames);
}

void MonitorOutput::pushChannels (const float* const* channels, int count, int frames) noexcept
{
    if (frames <= 0 || capacity == 0) return;
    const auto write = writePosition.load (std::memory_order_relaxed);
    const auto read = readPosition.load (std::memory_order_acquire);
    if ((std::uint64_t) frames > capacity - (write - read))
    {
        overruns.fetch_add (1, std::memory_order_release);
        return; // never overwrite PCM the consumer might be reading
    }
    for (int i = 0; i < frames; ++i)
    {
        const auto index = (size_t) ((write + (std::uint64_t) i) & (capacity - 1)) * (size_t) width;
        for (int ch = 0; ch < width; ++ch)
            fifo[index + (size_t) ch] = ch < count && channels[ch] != nullptr ? channels[ch][i] : 0.0f;
    }
    writePosition.store (write + (std::uint64_t) frames, std::memory_order_release);
}

double MonitorOutput::getFillMs() const noexcept
{
    const auto read = readPosition.load (std::memory_order_acquire);
    const auto write = writePosition.load (std::memory_order_acquire);
    return 1000.0 * (double) juce::jmin (capacity, write >= read ? write - read : 0) / inputRate;
}

void MonitorOutput::resetConsumer() noexcept
{
    prefill = true;
    lm_asrc_reset (asrc);
    // A discontinuity changes fill, not either device's clock. Preserve ppm, integral and acquisition age.
    drift.lp = (drift.ppm - drift.integ) / drift.kp;
    drift.primed = 1;
    reseatingFill = drift.elapsed > 0.0;
    reseatSum = reseatSeconds = 0.0;
    fadeInRemaining = fadeFrames;
}

void MonitorOutput::releaseTail (float* output, int offset, int frames) noexcept
{
    for (int i = offset; i < frames && fadeOutRemaining > 0; ++i)
    {
        const float gain = (float) --fadeOutRemaining / (float) fadeFrames;
        for (int ch = 0; ch < width; ++ch) output[sampleIndex (i, ch)] = tail[(size_t) ch] * gain;
    }
    std::copy_n (output + sampleIndex (frames - 1), width, lastOutput.data());
}

void MonitorOutput::fadeOut (float* output, int made, int frames) noexcept
{
    const int start = juce::jmax (0, made - fadeFrames);
    std::copy_n (made > 0 ? output + sampleIndex (made - 1) : lastOutput.data(), width, tail.data());
    fadeOutRemaining = fadeFrames;
    for (int i = start; i < made; ++i)
    {
        const float gain = (float) --fadeOutRemaining / (float) fadeFrames;
        for (int ch = 0; ch < width; ++ch) output[sampleIndex (i, ch)] *= gain;
    }
    // Too few produced samples: continue the release from their last value, including across short callbacks.
    releaseTail (output, made, frames);
}

void MonitorOutput::pull (float* output, int frames) noexcept
{
    if (frames <= 0) return;
    std::fill_n (output, sampleIndex (frames), 0.0f);
    if (asrc == nullptr || ! running.load (std::memory_order_acquire)) return;
    const auto over = overruns.load (std::memory_order_acquire);
    const auto write = writePosition.load (std::memory_order_acquire);
    auto read = readPosition.load (std::memory_order_relaxed);
    if (over != observedOverruns)
    {
        observedOverruns = over;
        readPosition.store (write, std::memory_order_release);
        resetConsumer();
        fadeOut (output, 0, frames);
        return;
    }
    double fill = (double) (write - read);
    if (prefill)
    {
        if (fill < target || fadeOutRemaining > 0)
        {
            releaseTail (output, 0, frames);
            return;
        }
        // Re-seat to the same measurement point instead of feeding a whole producer-period overshoot into PI.
        read = write - (std::uint64_t) std::ceil (target);
        fill = (double) (write - read);
        prefill = false;
    }
    const double dt = frames / outputRate;
    if (reseatingFill)
    {
        // A refill moves the FIFO's operating point by a fraction of a producer period. Measure that offset
        // using the learned clock before resuming PI, so the controller does not pitch-bend to undo a seek.
        reseatSum += fill * dt;
        reseatSeconds += dt;
        drift.elapsed += dt;
        if (reseatSeconds >= 2.0) // two controller time constants average the producer's block phase
        {
            fillBias = reseatSum / reseatSeconds - target - drift.lp;
            reseatingFill = false;
        }
    }
    else
        lm_drift_update (&drift, fill - fillBias, dt);
    lm_asrc_set_correction_ppm (asrc, drift.ppm);
    int made = 0;
    while (made < frames)
    {
        const auto index = read & (capacity - 1);
        const int available = (int) juce::jmin (write - read, capacity - index);
        int used = 0;
        const int produced = lm_asrc_process (asrc, fifo.data() + (size_t) index * (size_t) width, available, &used,
                                              output + sampleIndex (made), frames - made);
        read += (std::uint64_t) used;
        made += produced;
        if (used == 0 && produced == 0) break;
    }
    for (int i = 0; i < made && fadeInRemaining > 0; ++i)
    {
        const float ramp = 1.0f - (float) --fadeInRemaining / (float) fadeFrames;
        const float gain = ramp * ramp; // quiet the freshly reset sinc history before the audible part of the fade
        for (int ch = 0; ch < width; ++ch) output[sampleIndex (i, ch)] *= gain;
    }
    if (made < frames)
    {
        underruns.fetch_add (1, std::memory_order_relaxed);
        fadeOut (output, made, frames);
        read = write;
        resetConsumer();
    }
    std::copy_n (output + sampleIndex (frames - 1), width, lastOutput.data());
    readPosition.store (read, std::memory_order_release);
}

void MonitorOutput::audioDeviceAboutToStart (juce::AudioIODevice* starting)
{
    // A driver format change requires a message-thread restart to rebuild the filter and storage.
    restartOutputRate.store (starting->getCurrentSampleRate(), std::memory_order_relaxed);
    restartOutputPeriod.store (starting->getCurrentBufferSizeSamples(), std::memory_order_relaxed);
   #if JUCE_MAC
    // Reattaching after a HAL read can still announce the original request.
    if (starting->getTypeName() == "CoreAudio" && starting->isOpen())
    {
        running.store (! needsRestart(), std::memory_order_release);
        return;
    }
   #endif
    if (! starting->isOpen() || starting->getCurrentSampleRate() != outputRate
        || starting->getCurrentBufferSizeSamples() != outputPeriod)
        requestRestart();
    else
        running.store (! needsRestart(), std::memory_order_release);
}

void MonitorOutput::requestRestart() noexcept
{
    running.store (false, std::memory_order_release);
    restartRequested.store (true, std::memory_order_release);
}

void MonitorOutput::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int channels,
                                                      int frames, const juce::AudioIODeviceCallbackContext&)
{
    const juce::ScopedNoDenormals noDenormals;
    for (int ch = 0; ch < channels; ++ch)
        if (outputs[ch] != nullptr) juce::FloatVectorOperations::clear (outputs[ch], frames);
    for (int offset = 0; offset < frames; offset += outputPeriod)
    {
        const int count = juce::jmin (outputPeriod, frames - offset);
        pull (outputScratch.data(), count);
        for (int ch = 0; ch < juce::jmin (width, channels); ++ch)
            if (outputs[ch] != nullptr)
                for (int i = 0; i < count; ++i)
                    outputs[ch][offset + i] = outputScratch[sampleIndex (i, ch)];
    }
}
} // namespace gocue::livemix
