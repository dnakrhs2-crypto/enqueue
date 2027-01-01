#include "MfMp3Sink.h"
#include "../../shared/lm_asrc.h"
#include <lame/lame.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace gocue::livemix::recording
{
// The same writer-thread API is used by Recorder and StudioExport on both platforms.
struct MfMp3Sink::Impl
{
    explicit Impl(int numChannels) : channels(numChannels) {}
    const int channels;
    lame_t encoder = nullptr;
    std::unique_ptr<RecordingRecovery::Stream> stream;
    RecordingRecovery recovery;
    std::vector<double> asrcMemory;
    lm_asrc* asrc = nullptr;
    static constexpr int block = 4096;
    std::array<float, block * 2> resampled {};
    std::array<short, block * 2> samples {};
    // LAME needs 1.25 * samples per channel + 7200 bytes. Keep room for a split MPEG-1 frame.
    static constexpr int outputSize = block * 5 / 4 + 7200;
    static constexpr int maxFrame = 144000 * 320 / 32000 + 1;
    std::array<unsigned char, outputSize + maxFrame> bytes {};
    size_t pending = 0;
    std::uint64_t inputFrames = 0, pcmFrames = 0, encodedFrames = 0, clips = 0;
    std::uint32_t random = 0x7e35a19b;
    unsigned rate = 48000, bitrate = 0;
    double sourceRate = 48000;
    int skip = 0;
    bool closed = false;
    Error failure = Error::none;
    juce::String detail;

    bool fail(Error code, const juce::String& message)
    {
        if (failure == Error::none) { failure = code; detail = message; }
        return false;
    }
    float uniform() noexcept
    {
        random ^= random << 13; random ^= random >> 17; random ^= random << 5;
        return static_cast<float>(random >> 8) / 16777216.0f;
    }
    short pcm(float x, float noise)
    {
        bool clipped = !std::isfinite(x);
        if (clipped) x = 0;
        clipped = clipped || x < -1.0f || x > 32767.0f / 32768.0f;
        const auto q = std::lround(std::clamp(static_cast<double>(x), -1.0, 1.0) * 32768.0 + noise);
        if (clipped || q < -32768 || q > 32767) ++clips;
        return static_cast<short>(std::clamp(q, -32768L, 32767L));
    }
    bool output(int produced)
    {
        if (produced < 0) return fail(Error::encoderFailed, "LAME encode error " + juce::String(produced));
        pending += static_cast<size_t>(produced);
        // One LAME call can end anywhere in a frame, even inside its header.
        // Checkpoint only a prefix a decoder can consume without the next call.
        constexpr unsigned bitrates[] { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0 };
        constexpr unsigned rates[] { 44100,48000,32000,0 };
        size_t pos = 0;
        unsigned frames = 0;
        while (pending - pos >= 4)
        {
            const auto* header = bytes.data() + pos;
            if (header[0] != 0xff || (header[1] & 0xfe) != 0xfa || bitrates[header[2] >> 4] != bitrate
                || rates[(header[2] >> 2) & 3] != rate || ((header[3] >> 6) == 3) != (channels == 1))
                return fail(Error::encoderFailed, "invalid MP3 frame from LAME");
            const auto length = 144000 * bitrate / rate + ((header[2] >> 1) & 1);
            if (length > pending - pos) break;
            pos += length;
            frames += 1152;
        }
        if (pos > 0)
        {
            if (!stream->write(bytes.data(), pos)) return fail(Error::writeFailed, stream->error());
            encodedFrames += frames;
            pending -= pos;
            std::memmove(bytes.data(), bytes.data() + pos, pending);
        }
        return true;
    }
    bool submit(const float* data, int n)
    {
        while (n > 0)
        {
            const int count = std::min(n, block);
            for (int i = 0; i < count; ++i)
            {
                // Same PCM16 TPDF and dual-mono treatment as Media Foundation.
                const float noise = uniform() - uniform();
                const auto first = static_cast<size_t>(channels * i);
                samples[first] = pcm(data[first], noise);
                if (channels == 2)
                    samples[first+1] = pcm(data[first+1], data[first] == data[first+1] ? noise : uniform() - uniform());
            }
            auto* out = bytes.data() + pending;
            const auto produced = channels == 1
                ? lame_encode_buffer(encoder, samples.data(), samples.data(), count, out, outputSize)
                : lame_encode_buffer_interleaved(encoder, samples.data(), count, out, outputSize);
            if (!output(produced)) return false;
            pcmFrames += static_cast<unsigned>(count);
            data += count * channels;
            n -= count;
        }
        return true;
    }
    bool resample(const float* data, int n, std::uint64_t target)
    {
        int used = 0;
        while (used < n)
        {
            int consumed = 0;
            const int made = lm_asrc_process(asrc, data + used * channels, n - used, &consumed,
                                             resampled.data(), block);
            used += consumed;
            const int discard = std::min(skip, made);
            skip -= discard;
            const auto available = static_cast<std::uint64_t>(made - discard);
            const auto count = static_cast<int>(std::min(available, target - pcmFrames));
            if (!submit(resampled.data() + discard * channels, count)) return false;
        }
        return true;
    }
    bool close()
    {
        if (closed) return failure == Error::none;
        closed = true;
        if (encoder && failure == Error::none)
        {
            if (asrc)
            {
                const auto target = static_cast<std::uint64_t>(std::llround(inputFrames * rate / sourceRate));
                std::array<float, 512> silence {};
                while (pcmFrames < target && failure == Error::none)
                    resample(silence.data(), 256, target);
            }
            if (failure == Error::none && output(lame_encode_flush(encoder, bytes.data() + pending, outputSize))
                && pending != 0)
                fail(Error::encoderFailed, "incomplete final MP3 frame from LAME");
        }
        if (encoder)
        {
            if (lame_close(encoder) != 0) fail(Error::encoderFailed, "LAME close failed");
            encoder = nullptr;
        }
        if (stream)
        {
            if (!recovery.finish(*stream, encodedFrames)) fail(Error::writeFailed, stream->error());
            stream.reset();
        }
        return failure == Error::none;
    }
};

MfMp3Sink::MfMp3Sink() : MfMp3Sink(2) {}
MfMp3Sink::MfMp3Sink(int channels) : impl(std::make_unique<Impl>(channels)) {}
MfMp3Sink::~MfMp3Sink() { impl->close(); }
bool MfMp3Sink::open(const juce::File& file, double sourceRate, unsigned kbps, std::uint64_t failBytes, bool unavailable)
{
    auto& p = *impl;
    if (p.encoder || p.closed || (p.channels != 1 && p.channels != 2) || !std::isfinite(sourceRate) || sourceRate <= 0
        || std::find(mp3BitratesKbps.begin(), mp3BitratesKbps.end(), kbps) == mp3BitratesKbps.end())
        return p.fail(Error::invalidOptions, "invalid MP3 format");
    p.sourceRate = sourceRate;
    p.rate = sourceRate == 32000 || sourceRate == 44100 || sourceRate == 48000
        ? static_cast<unsigned>(sourceRate) : mp3FallbackRate;
    p.bitrate = kbps;
    if (unavailable || !(p.encoder = lame_init())) return p.fail(Error::encoderUnavailable, "LAME is unavailable");
    // Raw CBR stream. No leading placeholder frame or metadata to rewrite after a crash.
    lame_set_write_id3tag_automatic(p.encoder, 0);
    if (lame_set_in_samplerate(p.encoder, static_cast<int>(p.rate)) != 0
        || lame_set_out_samplerate(p.encoder, static_cast<int>(p.rate)) != 0
        || lame_set_num_channels(p.encoder, p.channels) != 0
        || lame_set_mode(p.encoder, p.channels == 1 ? MONO : JOINT_STEREO) != 0
        || lame_set_VBR(p.encoder, vbr_off) != 0
        || lame_set_brate(p.encoder, static_cast<int>(kbps)) != 0
        || lame_set_bWriteVbrTag(p.encoder, 0) != 0 || lame_init_params(p.encoder) < 0)
        return p.fail(Error::encoderFailed, "LAME initialisation failed");
    if (file.exists()) return p.fail(Error::openFailed, "MP3 destination already exists");
    p.stream = std::make_unique<RecordingRecovery::Stream>(file, failBytes);
    if (!p.stream->ok()) return p.fail(Error::openFailed, p.stream->error());
    if (p.rate != sourceRate)
    {
        p.asrcMemory.resize((lm_asrc_size(p.channels) + sizeof(double) - 1) / sizeof(double));
        p.asrc = reinterpret_cast<lm_asrc*>(p.asrcMemory.data());
        lm_asrc_init(p.asrc, p.channels, sourceRate, p.rate);
        p.skip = static_cast<int>(std::llround(lm_asrc_latency_input_frames(p.asrc) * p.rate / sourceRate));
    }
    return checkpoint();
}
bool MfMp3Sink::write(const float* samples, int frames)
{
    auto& p = *impl;
    if (!p.encoder || p.closed || p.failure != Error::none || frames < 0) return false;
    p.inputFrames += static_cast<unsigned>(frames);
    if (p.asrc) return p.resample(samples, frames, RecordingRecovery::unlimited);
    return p.submit(samples, frames);
}
bool MfMp3Sink::checkpoint()
{
    auto& p = *impl;
    return p.stream && (p.recovery.checkpoint(*p.stream, p.encodedFrames) || p.fail(Error::writeFailed, p.stream->error()));
}
bool MfMp3Sink::close() { return impl->close(); }
unsigned MfMp3Sink::sampleRate() const noexcept { return impl->rate; }
std::uint64_t MfMp3Sink::writtenFrames() const noexcept { return impl->encodedFrames; }
std::uint64_t MfMp3Sink::checkpointFrames() const noexcept { return impl->recovery.completedFrames(); }
std::uint64_t MfMp3Sink::clippedSamples() const noexcept { return impl->clips; }
Error MfMp3Sink::errorCode() const noexcept { return impl->failure; }
juce::String MfMp3Sink::error() const { return impl->detail; }
}
