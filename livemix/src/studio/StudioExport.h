#pragma once

#include "StudioModel.h"
#include "../recording/RecordingTypes.h"

#include <functional>
#include <vector>

namespace gocue::livemix::studio
{

struct ExportOptions
{
    recording::Format format = recording::Format::wav;   // WAV 24-bit or MP3 (the 간단 레코딩 window's formats)
    unsigned mp3Kbps = 320;
    juce::File folder;                                     // the 저장 위치 picked in the export window
    bool soloBounce = false;                               // mix the solo tracks into one file
};

struct ExportResult
{
    juce::Result result = juce::Result::ok();
    juce::File folder;            // <options.folder>/<yyyy-MM-dd_HH-mm-ss>
    juce::Array<juce::File> files;
};

/** Nonempty, unmuted solo tracks in session order. The pointers refer to tracks in the supplied session. */
std::vector<const Track*> soloBounceTracks (const Session&);
bool canSoloBounce (const Session&);

/** 내보내기 (gom 2026-12-09: "파형 길이 지정할 필요 없이 오디오 리전 길이대로 각각 파트별로 다 알아서"): one file per
    track that has clips - '<track name>.wav' / '.mp3' in a new '<yyyy-MM-dd_HH-mm-ss>' folder - from that track's first
    clip start to its last clip end, gaps silent, fades applied, the takes as recorded (no plugins), mute / solo
    ignored. A track with any stereo region exports stereo, otherwise mono.
    With soloBounce, the unmuted solo tracks mix into one file from their earliest clip start to their latest clip end.
    Any stereo clip in that mix makes it stereo. Runs on the calling thread.
    'progress' receives 0..1 and can return false to cancel and remove the output. */
ExportResult exportTracks (const Session&, const ExportOptions&, const std::function<bool (double progress)>& progress = {});

} // namespace gocue::livemix::studio
