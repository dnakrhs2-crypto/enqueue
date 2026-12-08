#pragma once
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/display.h>
}
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

namespace gocue::recorder
{
inline void ffCheck(int code, const char* operation)
{
    if (code >= 0) return;
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, message, sizeof(message));
    throw std::runtime_error(std::string(operation) + ": " + message);
}
inline void ffCheckLocalized(int code, const char* operation)
{
    if (code >= 0) return;
    throw std::runtime_error(std::string(operation) + " (FFmpeg 오류 " + std::to_string(code) + ")");
}
struct CodecDelete { void operator()(AVCodecContext* p) const { avcodec_free_context(&p); } };
struct FrameDelete { void operator()(AVFrame* p) const { av_frame_free(&p); } };
struct PacketDelete { void operator()(AVPacket* p) const { av_packet_free(&p); } };
using CodecPtr = std::unique_ptr<AVCodecContext, CodecDelete>;
using FramePtr = std::unique_ptr<AVFrame, FrameDelete>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDelete>;
inline FramePtr ffFrame() { FramePtr p(av_frame_alloc()); if (!p) throw std::bad_alloc(); return p; }
inline PacketPtr ffPacket() { PacketPtr p(av_packet_alloc()); if (!p) throw std::bad_alloc(); return p; }
// Borrowed for the duration of the call. A consumer that queues it must av_packet_ref.
using PacketSink = std::function<void(const AVPacket&)>;
struct Dictionary
{
    AVDictionary* value = nullptr;
    ~Dictionary() { av_dict_free(&value); }
    void set(const char* key, const char* text) { ffCheckLocalized(av_dict_set(&value, key, text, 0), "FFmpeg 설정을 적용할 수 없습니다."); }
    Dictionary() = default;
    Dictionary(const Dictionary&) = delete;
    Dictionary& operator=(const Dictionary&) = delete;
};
// Camera rotation as MP4 display rotation (tkhd matrix). Tally speaks clockwise 0/90/180/270. av_display_rotation_set
// takes the clockwise angle; av_display_rotation_get returns the counterclockwise one (FFmpeg's autorotate negates it).
// 0 writes nothing, so an unturned take stays what earlier versions wrote.
inline void setDisplayRotation(AVCodecParameters& par, int clockwiseDegrees)
{
    if (clockwiseDegrees != 90 && clockwiseDegrees != 180 && clockwiseDegrees != 270) return;
    auto* data = av_packet_side_data_new(&par.coded_side_data, &par.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(std::int32_t), 0);
    if (!data) throw std::bad_alloc();
    av_display_rotation_set(reinterpret_cast<std::int32_t*>(data->data), double(clockwiseDegrees));
}
inline int displayRotation(const AVCodecParameters& par)
{
    const auto* data = av_packet_side_data_get(par.coded_side_data, par.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!data || data->size < 9 * sizeof(std::int32_t)) return 0;
    const auto counterclockwise = av_display_rotation_get(reinterpret_cast<const std::int32_t*>(data->data));
    if (std::isnan(counterclockwise)) return 0;
    return ((int(std::lround(-counterclockwise / 90.0)) % 4 + 4) % 4) * 90;
}
}
