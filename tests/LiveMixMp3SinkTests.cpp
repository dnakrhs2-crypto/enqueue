#include "livemix017/r5/RecorderChecks.h"
#if JUCE_MAC
 #include <lame/lame.h>
#endif
namespace gocue::tests
{
class LiveMixMp3SinkTests final : public juce::UnitTest
{
public:
    LiveMixMp3SinkTests() : UnitTest("LiveMix Recorder MP3 encoding and resampling", "LiveMix") {}
    void runTest() override
    {
        using namespace livemix::recording;
        const checks::Report report = [this](const auto& result)
        {
            beginTest(juce::String::fromUTF8(result.name.c_str()));
            for (const auto& assertion : result.assertions) expect(assertion.first, juce::String::fromUTF8(assertion.second.c_str()));
        };
        checks::mp3Tests(report);
       #if JUCE_MAC
        for (int rate : { 32000, 44100, 48000 })
            for (int channels : { 1, 2 })
                for (auto kbps : mp3BitratesKbps)
                    checkLame(report, rate, channels, kbps);
        checks::run(report, "A storage failure during the final MP3 drain remains a write error", [](auto& r)
        {
            checks::Temp temp;
            MfMp3Sink sink(1);
            std::array<float, 128> tail {};
            r.require(sink.open(temp.path.getChildFile("tail.mp3"), 44100, 128, 100), "open");
            r.require(sink.write(tail.data(), 128) && sink.writtenFrames() == 0, "codec buffered the short take");
            r.require(!sink.close() && sink.errorCode() == Error::writeFailed && sink.checkpointFrames() == 0, "drain");
        });
       #endif
    }
   #if JUCE_MAC
private:
    void checkLame(const livemix::recording::checks::Report& report, int rate, int channels, unsigned kbps)
    {
        using namespace livemix::recording;
        const auto name = "LAME " + std::to_string(rate) + " Hz / " + std::to_string(channels) + " ch / "
                        + std::to_string(kbps) + " kbps";
        checks::run(report, name, [&](auto& r)
        {
            checks::Temp temp;
            const auto file = temp.path.getChildFile("take.mp3");
            const int frames = rate + 173;
            const auto hz = static_cast<unsigned>(rate);
            const auto width = static_cast<unsigned>(channels);
            checks::Signal signal(hz, frames);
            const auto& audio = signal.audio[0];
            std::vector<float> samples;
            samples.reserve(static_cast<size_t>(frames) * width);
            for (int i = 0; i < frames; ++i)
                for (int ch = 0; ch < channels; ++ch) samples.push_back(audio.getSample(ch, i));

            // Same signal in one planar call to the SDK, independent of the sink's block sizes and frame parser.
            std::unique_ptr<lame_global_flags, decltype(&lame_close)> ref(lame_init(), lame_close);
            r.require(ref && lame_set_num_channels(ref.get(), channels) == 0
                      && lame_set_in_samplerate(ref.get(), rate) == 0 && lame_set_out_samplerate(ref.get(), rate) == 0
                      && lame_set_brate(ref.get(), static_cast<int>(kbps)) == 0 && lame_set_bWriteVbrTag(ref.get(), 0) == 0
                      && lame_init_params(ref.get()) == 0, "reference encoder");
            std::vector<unsigned char> bytes(2 * static_cast<size_t>(frames) + 7200);
            const int capacity = static_cast<int>(bytes.size());
            const int body = lame_encode_buffer_ieee_float(ref.get(), audio.getReadPointer(0), audio.getReadPointer(1),
                                                          frames, bytes.data(), capacity);
            r.require(body >= 0, "reference audio");
            const int tail = lame_encode_flush(ref.get(), bytes.data() + body, capacity - body);
            r.require(tail > 0, "reference tail");

            MfMp3Sink sink(channels);
            r.require(sink.open(file, rate, kbps), "open");
            const int cut = frames * 2 / 3;
            r.require(sink.write(samples.data(), cut) && sink.checkpoint(), "checkpoint during encode");
            auto prefix = checks::mp3(r, file, hz, kbps, width);
            r.require(prefix.mpegFrames > 0 && prefix.mpegFrames == sink.checkpointFrames(), "complete prefix");
            r.require(sink.write(samples.data() + cut * channels, frames - cut) && sink.close(), "final drain");
            const auto decoded = checks::mp3(r, file, hz, kbps, width);
            logMessage(juce::String(name) + " bytes=" + juce::String(file.getSize()) + "/" + juce::String(body + tail)
                       + " decoded=" + juce::String(decoded.audio.getNumSamples()));
            r.require(file.getSize() == body + tail, "every byte emitted by LAME, including delayed output");
            r.require(decoded.mpegFrames == sink.writtenFrames() && decoded.mpegFrames == sink.checkpointFrames()
                      && decoded.mpegFrames >= static_cast<unsigned>(frames)
                      && decoded.mpegFrames <= static_cast<unsigned>(frames + 3456)
                      && decoded.audio.getNumSamples() == static_cast<int>(decoded.mpegFrames), "decoded frame count");
            for (int ch = 0; ch < channels; ++ch)
                r.require(checks::tone(decoded.audio, hz, ch, 233 + ch * 53) > .075
                          && checks::tone(decoded.audio, hz, ch, 286 - ch * 53) < .012, "channel tone");
        });
    }
   #endif
};
static LiveMixMp3SinkTests liveMixMp3SinkTests;
}
