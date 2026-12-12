#include "StudioEngine.h"
#include "StudioAudio.h"
#include "../Localisation.h"
#include "../recording/RecordingTypes.h"
#include <juce_events/juce_events.h>
#include <array>

namespace gocue::livemix::studio
{
namespace
{
using Takes = std::vector<std::pair<juce::Uuid, Clip>>;

// The disk worker writes a bounded stereo mix in session frames. The callback only reads published
// frames and advances the read floor; until then the worker cannot recycle those ring positions.
class Playback final : private juce::Thread
{
public:
    Playback (const Session& s, const Takes& recording, Frames from, double ratio, int block)
        : Thread ("LiveMix Studio playback"), floor (from), ready (from),
          capacity (std::max (32768, 2 * (static_cast<int> (std::ceil (block * ratio)) + 2)))
    {
        const bool solo = std::any_of (s.tracks.begin(), s.tracks.end(), [] (const auto& t) { return t.solo; });
        for (const auto& t : s.tracks)
            if (! t.clips.empty() && t.clips.back().end() > from && ! t.mute && (! solo || t.solo)
                && std::none_of (recording.begin(), recording.end(), [&] (const auto& take) { return take.first == t.id; }))
            {
                readers.emplace_back (t);
                end = std::max (end, t.clips.back().end());
            }
        if (readers.empty()) return;
        ring.setSize (2, capacity);
        scratch.setSize (2, pageSize);
        while (fill()) {} // prime before publishing, including when the very first callback is offline
        if (ready.load() < end) startThread();
    }
    ~Playback() override { stopThread (-1); }

    bool render (juce::AudioBuffer<float>& out, Frames origin, Frames elapsed, double ratio, int n) noexcept
    {
        if (readers.empty()) return false;
        const Frames available = ready.load (std::memory_order_acquire);
        const auto position = [=] (int i) { return static_cast<double> (elapsed + i) * ratio; };
        const double first = position (0);
        if (origin + static_cast<Frames> (first) >= end) return false;
        out.clear (0, n);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* data = ring.getReadPointer (ch);
            float* dest = out.getWritePointer (ch);
            for (int i = 0; i < n; ++i)
            {
                const double pos = position (i);
                const auto whole = static_cast<Frames> (pos);
                const auto index = origin + whole;
                if (index >= available) break;
                const auto slot = static_cast<int> (index % capacity);
                const auto frac = static_cast<float> (pos - static_cast<double> (whole));
                const float a = data[slot];
                const float b = index + 1 < available ? data[(slot + 1) % capacity] : 0.0f;
                dest[i] = a + frac * (b - a);
            }
        }
        floor.store (origin + static_cast<Frames> (position (n)), std::memory_order_release);
        return true;
    }
private:
    bool fill()
    {
        const auto consumed = floor.load (std::memory_order_acquire);
        const auto first = std::max (ready.load (std::memory_order_relaxed), consumed);
        const auto slot = static_cast<int> (first % capacity);
        const int n = static_cast<int> (std::min<Frames> ({ end - first, capacity - (first - consumed),
                                                            capacity - slot, pageSize }));
        if (n <= 0) return false;
        scratch.clear (0, n);
        for (auto& reader : readers) reader.add (first, n, scratch);
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::copy (ring.getWritePointer (ch, slot), scratch.getReadPointer (ch), n);
        ready.store (first + n, std::memory_order_release);
        return true;
    }
    void run() override
    {
        while (! threadShouldExit() && ready.load() < end && floor.load() < end)
            if (! fill()) wait (3);
    }
    static constexpr int pageSize = 4096;
    std::vector<audio::TrackReader> readers;
    std::atomic<Frames> floor, ready;
    Frames end = 0;
    const int capacity;
    juce::AudioBuffer<float> ring, scratch;
};

enum class End { running, stop, device, overflow, disk };

// JUCE packs enabled physical inputs into the callback's pointer array, in device order.
int inputBufferIndex (juce::uint64 active, int first) noexcept
{
    return juce::countNumberOfBits (active & ((juce::uint64 (1) << first) - 1));
}

class Capture final : private juce::Thread
{
public:
    Capture (PeakStore& p, double rateIn, int block, std::function<void (End)> interrupted)
        : Thread ("LiveMix Studio take writer"), peaks (p), rate (rateIn),
          fifo (std::max (2 * block + 1, static_cast<int> (rate * recording::queueSeconds) + 1)),
          onInterrupted (std::move (interrupted)) {}
    ~Capture() override
    {
        finish();
        for (auto& t : tracks)
        {
            t->writer.close();
            if (t->writer.createdFile() && t->written.load() == 0) t->clip.file.deleteFile();
        }
    }
    juce::Result open (const Session& s, const juce::File& folder, Frames from, juce::uint64 activeInputs,
                       const std::set<juce::File>& reserved)
    {
        const auto cannotWrite = [&] { return juce::Result::fail (trf ("녹음 폴더에 쓸 수 없습니다. {0}", folder.getFullPathName())); };
        if (folder == juce::File() || folder.createDirectory().failed()) return cannotWrite();
        int lanes = 0;
        for (const auto& t : s.tracks)
            if (t.recArm && t.hasRecordingInput (activeInputs))
            {
                if (tracks.size() == Session::maxRecordingTracks) break;
                auto& dest = *tracks.emplace_back (std::make_unique<Target>());
                dest.trackId = t.id;
                dest.channelId = t.channelId;
                if (t.kind() == TrackKind::deviceInput) dest.deviceBuffer = inputBufferIndex (activeInputs, t.deviceInputFirst);
                dest.clip.fileChannels = t.stereo ? 2 : 1;
                dest.clip.position = from;
                dest.lane = lanes;
                lanes += dest.clip.fileChannels;
                const auto stem = audio::fileStem (t.name);
                for (juce::uint64 number = 1;; ++number)
                {
                    const auto path = folder.getChildFile (stem + "_" + juce::String (number).paddedLeft ('0', 2) + ".wav");
                    if (reserved.count (path) != 0 || path.exists()) continue;
                    dest.clip.file = path;
                    dest.clip.name = path.getFileNameWithoutExtension();
                    break;
                }
                if (! dest.writer.open (dest.clip.file, rate, dest.clip.fileChannels)) return cannotWrite();
            }
        samples.setSize (lanes, fifo.getTotalSize());
        return startThread() ? juce::Result::ok() : juce::Result::fail (tr ("테이크 쓰기 스레드를 시작할 수 없습니다."));
    }
    void end (End reason) noexcept
    {
        auto expected = End::running;
        ending.compare_exchange_strong (expected, reason);
    }
    bool running() const noexcept { return ending.load() == End::running; }
    bool recordsChannel (const juce::Uuid& id) const noexcept
    {
        return std::any_of (tracks.begin(), tracks.end(), [&] (const auto& t) {
            return t->deviceBuffer < 0 && t->channelId == id;
        });
    }

    // The graph lock already covers begin/input/commit. One FIFO reservation covers every armed track.
    void begin (const float* const* inputs, int numInputs, int offset, int n) noexcept
    {
        count1 = count2 = 0;
        if (! running()) return;
        fifo.prepareToWrite (n, index1, count1, index2, count2);
        if (count1 + count2 != n)
        {
            count1 = count2 = 0;
            end (End::overflow);
            return;
        }
        for (auto& t : tracks)
        {
            t->received = false;
            if (inputs && t->deviceBuffer >= 0 && t->deviceBuffer + t->clip.fileChannels <= numInputs)
                receive (*t, inputs + t->deviceBuffer, offset);
        }
    }
    void input (const juce::Uuid& channelId, const juce::AudioBuffer<float>& source) noexcept
    {
        if (count1 + count2 == 0) return;
        for (auto& t : tracks)
            if (t->deviceBuffer < 0 && t->channelId == channelId)
                receive (*t, source.getArrayOfReadPointers(), 0);
    }
    void commit() noexcept
    {
        if (count1 + count2 == 0) return;
        for (auto& t : tracks)
            if (! t->received)
                for (int ch = 0; ch < t->clip.fileChannels; ++ch)
                {
                    samples.clear (t->lane + ch, index1, count1);
                    if (count2) samples.clear (t->lane + ch, index2, count2);
                }
        fifo.finishedWrite (count1 + count2);
        captured += count1 + count2;
    }
    Takes clips (bool final) const
    {
        Takes result;
        for (const auto& t : tracks)
        {
            auto clip = t->clip;
            clip.length = clip.fileLength = final ? t->written.load() : captured.load();
            if (! final || clip.length > 0) result.emplace_back (t->trackId, std::move (clip));
        }
        return result;
    }
    void finish()
    {
        end (End::stop);
        notify();
        waitForThreadToExit (-1);
    }
private:
    struct Target
    {
        juce::Uuid trackId, channelId;
        int deviceBuffer = -1;
        Clip clip;
        int lane = 0;
        bool received = false;
        audio::WaveWriter writer;
        std::atomic<Frames> written { 0 };
    };
    void receive (Target& t, const float* const* inputs, int offset) noexcept
    {
        if (! inputs[0] || (t.clip.fileChannels == 2 && ! inputs[1])) return;
        for (int ch = 0; ch < t.clip.fileChannels; ++ch)
        {
            samples.copyFrom (t.lane + ch, index1, inputs[ch] + offset, count1);
            if (count2) samples.copyFrom (t.lane + ch, index2, inputs[ch] + offset + count1, count2);
        }
        t.received = true;
    }
    bool write (int start, int count)
    {
        for (auto& t : tracks)
        {
            const float* l = samples.getReadPointer (t->lane, start);
            const float* r = t->clip.fileChannels == 2 ? samples.getReadPointer (t->lane + 1, start) : nullptr;
            if (! t->writer.write (l, r, count)) return false;
            peaks.appendLive (t->clip.file, t->clip.fileChannels, t->writer.frames() - count, l, r, count);
            t->written.store (t->writer.frames());
        }
        return true;
    }
    void run() override
    {
        Frames sinceHeader = 0;
        auto checkpointTime = juce::Time::getMillisecondCounter();
        for (;;)
        {
            // Acquire stop before checking the FIFO: the final committed block belongs to the take.
            const auto reason = ending.load();
            int a, na, b, nb;
            fifo.prepareToRead (8192, a, na, b, nb);
            if (na + nb > 0)
            {
                if ((na && ! write (a, na)) || (nb && ! write (b, nb))) { ending = End::disk; break; }
                fifo.finishedRead (na + nb);
                sinceHeader += na + nb;
            }
            else if (reason != End::running) break;
            const auto now = juce::Time::getMillisecondCounter();
            if (sinceHeader > 0 && (sinceHeader >= static_cast<Frames> (rate) || now - checkpointTime >= recording::checkpointMs))
            {
                for (auto& t : tracks)
                    if (! t->writer.checkpoint()) ending = End::disk;
                if (ending.load() == End::disk) break;
                checkpointTime = now;
                sinceHeader = 0;
            }
            if (na + nb == 0) wait (3);
        }
        for (auto& t : tracks)
        {
            if (! t->writer.close()) ending = End::disk;
            if (ending.load() == End::disk)
            {
                // Only advertise frames that can actually be reopened after a short write or failed flush.
                auto check = audio::openWave (t->clip.file);
                t->written.store (check ? std::min (check->lengthInSamples, t->written.load()) : 0);
            }
            peaks.finishLive (t->clip.file);
        }
        if (const auto reason = ending.load(); reason != End::stop) onInterrupted (reason);
    }
    PeakStore& peaks;
    const double rate;
    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> samples;
    std::vector<std::unique_ptr<Target>> tracks;
    std::atomic<End> ending { End::running };
    std::atomic<Frames> captured { 0 };
    int index1 = 0, count1 = 0, index2 = 0, count2 = 0;
    std::function<void (End)> onInterrupted;
};
}

struct StudioEngine::Impl
{
    juce::CriticalSection ownLock;
    juce::CriticalSection* lock = &ownLock;
    PeakStore peaks;
    Session session;
    std::shared_ptr<int> lifetime = std::make_shared<int> (0);
    std::unique_ptr<Playback> player;
    std::unique_ptr<Capture> capture;
    std::atomic<int> source { -1 };
    std::atomic<juce::uint64> activeInputs { 0 }, meteredInputs { 0 };
    std::array<std::atomic<float>, MixSession::maxDeviceChannels> inputPeaks {};
    double rate = 0, ratio = 1, recordedRate = 0;
    int block = 0;
    unsigned generation = 0;
    Frames from = 0, elapsed = 0;
    std::atomic<bool> playing { false };
    std::atomic<Frames> cursor { 0 };
    Frames position() const noexcept { return from + static_cast<Frames> (static_cast<double> (elapsed) * ratio); }
};

StudioEngine::StudioEngine() : impl (std::make_unique<Impl>()) {}
StudioEngine::~StudioEngine()
{
    stop();
    impl->lifetime.reset();
}
PeakStore& StudioEngine::getPeaks() noexcept { return impl->peaks; }
void StudioEngine::useGraphLock (juce::CriticalSection& lock) { impl->lock = &lock; }
void StudioEngine::prepare (double rate, int block, const juce::BigInteger& activeInputs)
{
    const auto mask = activeInputs.getBitRangeAsInt (0, 32) | (juce::uint64 (activeInputs.getBitRangeAsInt (32, 32)) << 32);
    bool notifyController;
    {
        const juce::ScopedLock guard (*impl->lock);
        if (impl->capture) impl->capture->end (End::device);
        notifyController = (impl->playing && ! impl->capture) || (rate > 0 && rate != impl->rate) || mask != activeDeviceInputs();
        impl->activeInputs.store (mask, std::memory_order_relaxed);
        for (auto& peak : impl->inputPeaks) peak.store (0.0f, std::memory_order_relaxed);
        impl->playing = false;   // keep the last rendered cursor until the controller handles the stop
        impl->rate = rate;
        impl->block = block;
    }
    if (notifyController)
    {
        auto* messages = juce::MessageManager::getInstanceWithoutCreating();
        if (messages && messages->isThisTheMessageThread()) deviceChanges.sendSynchronousChangeMessage();
        else deviceChanges.sendChangeMessage();
    }
}
void StudioEngine::deviceStopped() { prepare (0, 0, {}); }
void StudioEngine::stopIfRecordingChannel (const juce::Uuid& id)
{
    if (! isRecording() || ! impl->capture->recordsChannel (id)) return;
    // The writer and its FIFO have a fixed layout for the whole take. Drain the last complete
    // block and let the controller place it before the mixer changes the source.
    {
        const juce::ScopedLock guard (*impl->lock);
        impl->capture->end (End::stop);
        impl->playing = false;
    }
    if (onTakeInterrupted) onTakeInterrupted ({});
}
juce::uint64 StudioEngine::activeDeviceInputs() const noexcept { return impl->activeInputs.load (std::memory_order_relaxed); }
float StudioEngine::readDeviceInputLevel (int first) noexcept
{
    return impl->inputPeaks[static_cast<size_t> (first)].exchange (0.0f, std::memory_order_relaxed);
}
double StudioEngine::takeRate() const noexcept { return impl->recordedRate; }
double StudioEngine::deviceRate() const
{
    const juce::ScopedLock guard (*impl->lock);
    return impl->rate;
}

void StudioEngine::setSession (const Session& s)
{
    impl->session = s;
    juce::uint64 metered = 0;
    for (const auto& t : s.tracks) metered |= t.deviceInputMask();
    impl->meteredInputs.store (metered, std::memory_order_relaxed);
    Frames position;
    int block;
    double ratio;
    Takes takes;
    {
        const juce::ScopedLock guard (*impl->lock);
        if (! impl->playing) return;
        position = impl->position();
        block = impl->block;
        ratio = impl->ratio;
        if (impl->capture) takes = impl->capture->clips (false);
    }
    auto next = std::make_unique<Playback> (s, takes, position, ratio, block);
    const juce::ScopedLock guard (*impl->lock);
    impl->player.swap (next);
}

bool StudioEngine::play (Frames from)
{
    if (impl->capture) return false;
    double rate;
    int block;
    {
        const juce::ScopedLock guard (*impl->lock);
        rate = impl->rate; block = impl->block;
    }
    if (rate <= 0) return false;
    from = std::max<Frames> (0, from);
    const double ratio = impl->session.sampleRate / rate;
    auto next = std::make_unique<Playback> (impl->session, Takes(), from, ratio, block);
    const juce::ScopedLock guard (*impl->lock);
    if (impl->rate != rate || impl->block != block) return false;
    impl->player.swap (next);
    impl->from = from; impl->elapsed = 0; impl->ratio = ratio;
    impl->cursor = from;
    ++impl->generation;
    impl->playing = true;
    return true;
}

juce::String StudioEngine::record (Frames from, const juce::File& folder, std::set<juce::File> historyFiles)
{
    if (impl->capture) return tr ("이전 테이크를 먼저 정지해 주세요.");
    double rate;
    int block;
    juce::uint64 activeInputs;
    {
        const juce::ScopedLock guard (*impl->lock);
        rate = impl->rate; block = impl->block;
        activeInputs = activeDeviceInputs();
    }
    if (rate <= 0) return tr ("오디오 장치가 멈춰 있습니다.");
    const auto& s = impl->session;
    if ((s.rateEstablished || s.length() > 0) && s.sampleRate != rate)
        return trf ("장치 레이트({0} Hz)가 세션 레이트({1} Hz)와 다릅니다.", juce::String (rate), juce::String (s.sampleRate));
    if (std::none_of (s.tracks.begin(), s.tracks.end(), [activeInputs] (const auto& t) { return t.recArm && t.hasRecordingInput (activeInputs); }))
        return tr ("녹음 대기 중인 마이크 트랙이 없습니다.");
    const auto serial = impl->generation + 1;
    auto next = std::make_unique<Capture> (impl->peaks, rate, block,
        [this, weak = std::weak_ptr<int> (impl->lifetime), serial] (End end)
        {
            juce::MessageManager::callAsync ([this, weak, serial, end]
            {
                if (weak.expired() || serial != impl->generation || ! onTakeInterrupted) return;
                const auto reason = end == End::device ? tr ("오디오 장치가 멈춰 테이크를 종료했습니다.")
                    : end == End::overflow ? tr ("디스크 쓰기가 입력을 따라가지 못해 테이크를 종료했습니다.")
                    : tr ("오디오 파일 쓰기에 실패해 테이크를 종료했습니다.");
                onTakeInterrupted (reason);
            });
        });
    from = std::max<Frames> (0, from);
    audio::collectFiles (s, historyFiles);
    if (const auto result = next->open (s, folder, from, activeInputs, historyFiles); result.failed()) return result.getErrorMessage();
    auto player = std::make_unique<Playback> (s, next->clips (false), from, 1.0, block);
    const juce::ScopedLock guard (*impl->lock);
    if (impl->rate != rate || impl->block != block || activeInputs != activeDeviceInputs()) return tr ("녹음 준비 중 오디오 장치가 바뀌었습니다.");
    impl->generation = serial;
    impl->capture = std::move (next);
    impl->player.swap (player);
    impl->recordedRate = rate;
    impl->from = from; impl->elapsed = 0; impl->ratio = 1;
    impl->cursor = from;
    impl->playing = true;
    return {};
}

Takes StudioEngine::stop()
{
    std::unique_ptr<Capture> capture;
    std::unique_ptr<Playback> player;
    {
        const juce::ScopedLock guard (*impl->lock);
        impl->playing = false; impl->elapsed = 0;
        impl->cursor = impl->from;
        capture.swap (impl->capture);
        player.swap (impl->player);
        if (capture) capture->end (End::stop);
    }
    if (! capture) return {};
    capture->finish();
    auto takes = capture->clips (true);
    if (! takes.empty())
    {
        impl->session.sampleRate = impl->recordedRate;
        impl->session.rateEstablished = true;
    }
    return takes;
}
bool StudioEngine::isPlaying() const noexcept
{
    return impl->playing && (! impl->capture || impl->capture->running());
}
bool StudioEngine::isRecording() const noexcept
{
    return impl->capture && impl->capture->running();
}
Frames StudioEngine::getPosition() const noexcept
{
    return impl->cursor.load();
}
Takes StudioEngine::takesInProgress() const
{
    return impl->capture ? impl->capture->clips (false) : Takes();
}
void StudioEngine::setCollabSource (std::optional<CollabSource> s)
{
    impl->source.store (s ? static_cast<int> (*s) : -1, std::memory_order_relaxed);
}
std::optional<StudioEngine::CollabSource> StudioEngine::collabSource() const noexcept
{
    const auto s = impl->source.load (std::memory_order_relaxed);
    return s < 0 ? std::nullopt : std::optional (static_cast<CollabSource> (s));
}
void StudioEngine::beginChunk (const float* const* inputs, int numInputs, int offset, int n) noexcept
{
    if (impl->capture) impl->capture->begin (inputs, numInputs, offset, n);
    if (! inputs || ! collabSource()) return;   // meters run while the studio window is open
    const auto active = activeDeviceInputs();
    auto metered = impl->meteredInputs.load (std::memory_order_relaxed) & active;
    for (int first = 0; metered != 0; ++first, metered >>= 1)
    {
        if ((metered & 1) == 0) continue;
        const int index = inputBufferIndex (active, first);
        if (index >= numInputs || ! inputs[index]) continue;
        const auto range = juce::FloatVectorOperations::findMinAndMax (inputs[index] + offset, n);
        const float peak = std::max (-range.getStart(), range.getEnd());
        auto& cell = impl->inputPeaks[static_cast<size_t> (first)];
        float held = cell.load (std::memory_order_relaxed);
        while (std::isfinite (peak) && peak > held && ! cell.compare_exchange_weak (held, peak, std::memory_order_relaxed)) {}
    }
}
void StudioEngine::captureRaw (const juce::Uuid& channelId, const juce::AudioBuffer<float>& input) noexcept
{
    if (impl->capture) impl->capture->input (channelId, input);
}
bool StudioEngine::finishChunk (juce::AudioBuffer<float>& output, int n) noexcept
{
    if (! impl->playing) return false;
    if (impl->capture)
    {
        impl->capture->commit();
        if (! impl->capture->running()) return false;
    }
    const bool audio = impl->player && impl->player->render (output, impl->from, impl->elapsed, impl->ratio, n);
    impl->elapsed += n;
    impl->cursor.store (impl->position(), std::memory_order_relaxed);
    return audio;
}
}
