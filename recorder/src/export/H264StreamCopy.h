#pragma once
#include "media/MediaIndex.h"
#include "record/Ffmpeg.h"

namespace gocue::recorder
{
struct ExportControl;
struct ExportInput
{
    AVFormatContext* p = nullptr;
    ExportInput() = default;
    ExportInput(const ExportInput&) = delete;
    ~ExportInput() { avformat_close_input(&p); }
    void openCamera(const VideoIndex&);
};

// Empty if every packet can represent one output frame under this encoder's avcC.
juce::String h264CopyIncompatibility(const AVCodecParameters& source, const AVCodecContext& encoder, const VideoIndex&);
std::size_t framesBeforeIdr(const VideoIndex&, std::size_t first, std::size_t count);
// Convert every 4-byte length in place and report whether the access unit contains an IDR slice.
bool avccPacketToAnnexB(AVPacket&);

class IndexedPacketReader
{
public:
    IndexedPacketReader(const VideoIndex&, AVRational outputTimeBase);
    const AVPacket& read(std::size_t sourcePacket, Sample outputFrame, const ExportControl&);
private:
    const VideoIndex& index;
    AVRational timeBase;
    ExportInput input;
    PacketPtr packet = ffPacket();
    std::size_t next = 0;
};
}
