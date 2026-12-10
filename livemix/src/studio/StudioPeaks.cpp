#include "StudioPeaks.h"
#include "StudioAudio.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <mutex>

namespace gocue::livemix::studio
{
namespace
{
struct Peak { float low = 1, high = -1; };
using Columns = std::vector<std::array<Peak, 2>>;

void accumulate (Columns& columns, Frames first, const float* left, const float* right, int count)
{
    while (count > 0)
    {
        const auto index = static_cast<size_t> (first / PeakStore::framesPerPeak);
        const int n = std::min (count, PeakStore::framesPerPeak - static_cast<int> (first % PeakStore::framesPerPeak));
        if (index >= columns.size()) columns.resize (index + 1);
        const float* inputs[] { left, right };
        for (int ch = 0; ch < (right ? 2 : 1); ++ch)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (inputs[ch], n);
            auto& peak = columns[index][static_cast<size_t> (ch)];
            peak.low = std::min (peak.low, std::clamp (range.getStart(), -1.0f, 1.0f));
            peak.high = std::max (peak.high, std::clamp (range.getEnd(), -1.0f, 1.0f));
        }
        first += n;
        left += n;
        if (right) right += n;
        count -= n;
    }
}
}

struct PeakStore::Impl
{
    explicit Impl (PeakStore& ownerIn) : owner (ownerIn) {}
    ~Impl()
    {
        quitting = true;
        if (reader) reader->removeAllJobs (true, -1);
        lifetime.reset();
    }

    struct Entry
    {
        Columns columns;
        Frames frames = 0, bytes = -1;
        juce::Time modified;
        int channels = 0;
        bool live = false;
    };

    void changed()
    {
        if (pending.exchange (true)) return;
        juce::MessageManager::callAsync ([this, weak = std::weak_ptr<int> (lifetime)]
        {
            if (weak.expired()) return;
            pending = false;
            if (owner.onChange) owner.onChange();
        });
    }

    void request (const juce::File& file, const std::shared_ptr<Entry>& entry)
    {
        if (! reader) reader = std::make_unique<juce::ThreadPool> (1);
        reader->addJob (std::function<void()> ([this, file, entry]
        {
            auto source = audio::openWave (file);
            if (! source) return;
            const int channels = source->numChannels > 1 ? 2 : 1;
            juce::AudioBuffer<float> block (channels, 16384);
            Columns columns;
            for (Frames first = 0; first < source->lengthInSamples;)
            {
                const auto n = static_cast<int> (std::min<Frames> (block.getNumSamples(), source->lengthInSamples - first));
                if (quitting || ! source->read (&block, 0, n, first, true, true)) return;
                accumulate (columns, first, block.getReadPointer (0), channels == 2 ? block.getReadPointer (1) : nullptr, n);
                first += n;
            }
            {
                const std::lock_guard guard (lock);
                if (entry != files[file] || entry->live) return;
                entry->columns = std::move (columns);
                entry->channels = channels;
                entry->frames = source->lengthInSamples;
            }
            changed();
        }));
    }

    // readSamples(), message thread only: blocks of each file's samples, the least recently drawn dropped first
    struct SampleFile
    {
        juce::int64 bytes = -1;
        juce::Time modified;
        Frames length = 0;
        int channels = 0;
        std::map<Frames, std::pair<juce::AudioBuffer<float>, juce::uint64>> blocks;   // block index -> samples, last use
    };
    static constexpr int sampleBlock = 8192;
    // at most 64 MB of stereo blocks: the samples drawn up to 256 frames a pixel (StudioTimeline) of 8 stereo tracks
    // across a 2560 px view stay in, so a repaint does not read them again
    static constexpr size_t maxSampleBlocks = 1024;
    void dropOldestSampleBlock()
    {
        SampleFile* holder = nullptr;
        Frames index = 0;
        auto oldest = std::numeric_limits<juce::uint64>::max();
        for (auto& entry : samples)
            for (auto& block : entry.second.blocks)
                if (block.second.second < oldest)
                {
                    oldest = block.second.second;
                    holder = &entry.second;
                    index = block.first;
                }
        if (holder != nullptr)
        {
            holder->blocks.erase (index);
            --sampleBlocks;
        }
    }

    PeakStore& owner;
    std::map<juce::File, SampleFile> samples;
    size_t sampleBlocks = 0;
    juce::uint64 sampleClock = 0;
    std::shared_ptr<int> lifetime = std::make_shared<int> (0);
    std::atomic<bool> pending { false }, quitting { false };
    std::mutex lock;
    std::map<juce::File, std::shared_ptr<Entry>> files;
    std::unique_ptr<juce::ThreadPool> reader;
};

PeakStore::PeakStore() : impl (std::make_unique<Impl> (*this)) {}
PeakStore::~PeakStore() = default;

bool PeakStore::get (const juce::File& file, Frames start, Frames frames, int width, int channel,
                     std::vector<float>& mins, std::vector<float>& maxs)
{
    mins.assign (static_cast<size_t> (std::max (0, width)), 0);
    maxs = mins;
    if (width <= 0 || frames <= 0 || start < 0 || channel < 0 || channel > 1) return false;
    const std::lock_guard guard (impl->lock);
    auto& entry = impl->files[file];
    if (! entry || ! entry->live)
    {
        const auto bytes = file.getSize();
        const auto modified = file.getLastModificationTime();
        if (! entry || entry->bytes != bytes || entry->modified != modified)
        {
            entry = std::make_shared<Impl::Entry>();
            entry->bytes = bytes;
            entry->modified = modified;
            impl->request (file, entry);
        }
    }
    if (channel >= entry->channels || start >= entry->frames || frames > entry->frames - start) return false;
    // Integer pixel boundaries, including when a frame covers several pixels.
    const auto boundary = [=] (int x) { return start + (frames / width) * x + ((frames % width) * x) / width; };
    for (int x = 0; x < width; ++x)
    {
        const auto first = boundary (x);
        const auto last = std::max (first, boundary (x + 1) - 1);
        Peak range;
        for (auto i = first / framesPerPeak; i <= last / framesPerPeak; ++i)
        {
            const auto& p = entry->columns[static_cast<size_t> (i)][static_cast<size_t> (channel)];
            range.low = std::min (range.low, p.low);
            range.high = std::max (range.high, p.high);
        }
        mins[static_cast<size_t> (x)] = range.low;
        maxs[static_cast<size_t> (x)] = range.high;
    }
    return true;
}

bool PeakStore::readSamples (const juce::File& file, Frames start, int count, int channel, std::vector<float>& out)
{
    out.assign (static_cast<size_t> (std::max (0, count)), 0.0f);
    if (count <= 0 || start < 0 || channel < 0 || channel > 1) return false;
    {
        const std::lock_guard guard (impl->lock);   // a take still recording draws from its live peaks
        const auto it = impl->files.find (file);
        if (it != impl->files.end() && it->second && it->second->live) return false;
    }
    auto& s = impl->samples[file];
    const auto bytes = file.getSize();
    const auto modified = file.getLastModificationTime();
    std::unique_ptr<juce::AudioFormatReader> source;   // closed again on return
    if (s.bytes != bytes || s.modified != modified)
    {
        impl->sampleBlocks -= s.blocks.size();
        s = {};
        s.bytes = bytes;
        s.modified = modified;
        source = audio::openWave (file);
        if (source)
        {
            s.length = source->lengthInSamples;
            s.channels = source->numChannels > 1 ? 2 : 1;
        }
    }
    if (channel >= s.channels || start > s.length - count) return false;
    for (auto at = start; at < start + count;)
    {
        const auto index = at / Impl::sampleBlock;
        const auto first = index * Impl::sampleBlock;
        auto it = s.blocks.find (index);
        if (it == s.blocks.end())
        {
            if (! source) source = audio::openWave (file);
            const auto n = static_cast<int> (std::min<Frames> (Impl::sampleBlock, s.length - first));
            juce::AudioBuffer<float> block (s.channels, n);
            if (! source || ! source->read (&block, 0, n, first, true, true)) return false;
            if (impl->sampleBlocks >= Impl::maxSampleBlocks) impl->dropOldestSampleBlock();
            it = s.blocks.emplace (index, std::make_pair (std::move (block), juce::uint64 {})).first;
            ++impl->sampleBlocks;
        }
        it->second.second = ++impl->sampleClock;
        const auto& block = it->second.first;
        const auto from = static_cast<int> (at - first);
        const auto n = static_cast<int> (std::min<Frames> (block.getNumSamples() - from, start + count - at));
        if (n <= 0) return false;
        std::copy_n (block.getReadPointer (channel, from), n, out.data() + (at - start));
        at += n;
    }
    return true;
}

void PeakStore::appendLive (const juce::File& file, int channels, Frames first, const float* left, const float* right, int n)
{
    if (! left || first < 0 || n <= 0) return;
    {
        const std::lock_guard guard (impl->lock);
        auto& entry = impl->files[file];
        if (! entry || ! entry->live) entry = std::make_shared<Impl::Entry>();
        entry->live = true;
        entry->channels = channels;
        accumulate (entry->columns, first, left, channels == 2 ? right : nullptr, n);
        entry->frames = first + n;
    }
    impl->changed();
}

void PeakStore::finishLive (const juce::File& file)
{
    const std::lock_guard guard (impl->lock);
    const auto it = impl->files.find (file);
    if (it == impl->files.end() || ! it->second->live) return;
    it->second->bytes = file.getSize();
    it->second->modified = file.getLastModificationTime();
    it->second->live = false;
}
}
