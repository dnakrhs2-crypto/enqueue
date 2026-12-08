#include "H264StreamCopy.h"
#include "ExportJob.h"
extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <algorithm>

namespace gocue::recorder
{
void ExportInput::openCamera(const VideoIndex& index)
{
    exportRequire(index.current(), "내보낼 영상의 색인이 오래되었습니다.");
    ffCheckLocalized(avformat_open_input(&p, index.file.getFullPathName().toRawUTF8(), nullptr, nullptr), "내보낼 영상 소재를 열 수 없습니다.");
    ffCheckLocalized(avformat_find_stream_info(p, nullptr), "내보낼 영상의 설정을 읽을 수 없습니다.");
    exportRequire(unsigned(index.stream) < p->nb_streams, "내보낼 카메라 스트림을 찾을 수 없습니다.");
    const auto& c = *p->streams[index.stream]->codecpar;
    exportRequire(c.codec_id == AV_CODEC_ID_H264 && c.width == 1920 && c.height == 1080 && c.color_range == AVCOL_RANGE_MPEG
        && c.color_space == AVCOL_SPC_BT709 && c.color_primaries == AVCOL_PRI_BT709 && c.color_trc == AVCOL_TRC_BT709,
        "내보낼 카메라 소재는 탤리의 1080p BT.709 제한 범위 SDR 영상이어야 합니다.");
}

namespace
{
using NalList = std::vector<std::vector<std::uint8_t>>;
struct ParameterSets { NalList sps, pps; };

bool readAvccList(const std::uint8_t*& p, const std::uint8_t* end, unsigned count, unsigned type, NalList& list)
{
    for (unsigned i = 0; i < count; ++i)
    {
        if (end - p < 2) return false;
        const auto bytes = AV_RB16(p);
        p += 2;
        if (!bytes || end - p < bytes || (*p & 31) != type) return false;
        list.emplace_back(p, p + bytes);
        p += bytes;
    }
    return count != 0;
}

ParameterSets annexBParameterSets(const std::uint8_t* data, int bytes)
{
    if (!data || bytes < 4) return {};
    constexpr std::uint8_t prefix[]{0, 0, 1};
    const auto end = data + bytes;
    auto start = std::search(data, end, std::begin(prefix), std::end(prefix));
    if (!std::all_of(data, start, [](auto b) { return b == 0; })) return {};
    ParameterSets result;
    while (start != end)
    {
        const auto nal = start + sizeof(prefix);
        start = std::search(nal, end, std::begin(prefix), std::end(prefix));
        auto last = start;
        while (last > nal && last[-1] == 0) --last; // trailing_zero_8bits and the optional fourth start-code byte
        if (last == nal) return {};
        if ((*nal & 31) == 7) result.sps.emplace_back(nal, last);
        if ((*nal & 31) == 8) result.pps.emplace_back(nal, last);
    }
    return result;
}
}

juce::String h264CopyIncompatibility(const AVCodecParameters& source, const AVCodecContext& encoder, const VideoIndex& index)
{
    const auto data = source.extradata;
    if (!data || source.extradata_size < 7 || data[0] != 1) return "Source avcC is missing or invalid";
    if ((data[4] & 3) != 3) return "Source NAL lengths are not four bytes";
    const auto end = data + source.extradata_size;
    const std::uint8_t* p = data + 6;
    ParameterSets avcc;
    if (!readAvccList(p, end, data[5] & 31, 7, avcc.sps) || p == end) return "Invalid avcC SPS list";
    const auto ppsCount = *p++;
    if (!readAvccList(p, end, ppsCount, 8, avcc.pps)) return "Invalid avcC PPS list";
    const auto annexB = annexBParameterSets(encoder.extradata, encoder.extradata_size);
    if (annexB.sps.empty() || annexB.pps.empty()) return "Encoder Annex-B SPS/PPS unavailable";
    if (avcc.sps != annexB.sps) return "Source SPS differs from encoder";
    if (avcc.pps != annexB.pps) return "Source PPS differs from encoder";
    for (const auto& packet : index.packets)
        if (av_compare_ts(packet.duration, {index.timeBaseNum, index.timeBaseDen}, 1, encoder.time_base) != 0)
            return "Source packet duration differs from one output frame";
    return {};
}

std::size_t framesBeforeIdr(const VideoIndex& index, std::size_t first, std::size_t count)
{
    const auto idr = std::lower_bound(index.idrs.begin(), index.idrs.end(), first);
    return idr == index.idrs.end() ? count : (std::min)(count, *idr - first);
}

bool avccPacketToAnnexB(AVPacket& packet)
{
    exportRequire(packet.data && packet.size > 0, "복사할 H.264 패킷이 비어 있습니다.");
    ffCheckLocalized(av_packet_make_writable(&packet), "복사할 H.264 패킷을 준비할 수 없습니다.");
    bool idr = false;
    auto* p = packet.data;
    const auto end = p + packet.size;
    while (p != end)
    {
        exportRequire(end - p >= 4, "복사할 H.264 NAL 길이 정보가 잘렸습니다.");
        const auto bytes = AV_RB32(p);
        exportRequire(bytes > 0 && bytes <= std::size_t(end - p - 4), "복사할 H.264 NAL 크기가 올바르지 않습니다.");
        AV_WB32(p, 1);
        p += 4;
        idr |= (*p & 31) == 5;
        p += bytes;
    }
    return idr;
}

IndexedPacketReader::IndexedPacketReader(const VideoIndex& source, AVRational outputTimeBase)
    : index(source), timeBase(outputTimeBase) { input.openCamera(index); }
const AVPacket& IndexedPacketReader::read(std::size_t k, Sample n, const ExportControl& control)
{
    exportRequire(index.current(), "복사 중 영상 소재가 변경되었습니다.");
    const auto& wanted = index.packets.at(k);
    const bool seek = k != next;
    if (seek)
        ffCheckLocalized(av_seek_frame(input.p, index.stream, wanted.pts, AVSEEK_FLAG_BACKWARD), "복사할 IDR 패킷으로 이동할 수 없습니다.");
    do
    {
        control.checkpoint();
        av_packet_unref(packet.get());
        ffCheckLocalized(av_read_frame(input.p, packet.get()), "복사할 영상 패킷을 읽을 수 없습니다.");
    } while (packet->stream_index != index.stream || (seek && packet->pts < wanted.pts));
    exportRequire(packet->pts == wanted.pts && packet->dts == wanted.dts && packet->duration == wanted.duration
        && packet->pos == wanted.offset && packet->size == wanted.bytes && bool(packet->flags & AV_PKT_FLAG_KEY) == wanted.keyframe,
        "복사할 H.264 패킷이 소재 색인과 맞지 않습니다.");
    exportRequire(avccPacketToAnnexB(*packet) == wanted.idr, "복사할 H.264 패킷의 IDR 표시가 색인과 맞지 않습니다.");
    av_packet_free_side_data(packet.get());
    packet->flags &= AV_PKT_FLAG_KEY;
    packet->pts = packet->dts = n;
    packet->duration = 1;
    packet->time_base = timeBase;
    packet->pos = -1;
    next = k + 1;
    return *packet;
}
}
