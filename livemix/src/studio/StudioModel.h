#pragma once

#include <juce_core/juce_core.h>

#include <utility>
#include <vector>

/** The 레코딩 window's session: mic channels recorded as raw takes (before any plugin), cut-edited like a DAW and
    exported one file per track. Plain data and pure edits, message thread only; StudioEngine plays and records it.

    Every position and length is in frames at the session's sample rate (Session::sampleRate). Every audio file of a
    session has that rate: recording refuses a device running at another rate. */
namespace gocue::livemix::studio
{

using Frames = juce::int64;

struct Clip
{
    juce::Uuid id;
    juce::File file;            // the take's WAV (absolute in memory; SessionFile stores it relative when it can)
    int fileChannels = 1;       // 1 or 2
    Frames fileLength = 0;      // frames in the file
    Frames sourceStart = 0;     // first file frame the clip plays
    Frames length = 0;          // frames it plays
    Frames position = 0;        // where it starts on the timeline
    Frames fadeIn = 0, fadeOut = 0;
    juce::String name;          // the take's name, shown on the clip ("메인 마이크_01")

    Frames end() const noexcept { return position + length; }
};

struct Track
{
    // maxHeight: a region about as tall as a maximised 1080p window's lanes (gom 2026-12-10 "트랙 확대 더 크게 까지
    // 가능하게 해" - 트랙 크기 is the region's height, not the time zoom); older versions clamp it to their 368 on open
    static constexpr int defaultHeight = 92, minHeight = 56, maxHeight = 800;
    juce::Uuid channelId;       // the LiveMix mic channel it records (also the track's identity)
    juce::String name;          // the channel's name (kept when the channel is gone)
    bool stereo = false;        // the channel's width when last synced: what the next take records
    bool hasChannel = true;     // false: the channel is gone from the LiveMix session - plays and exports, cannot record
    // ● (gom 2026-12-10 "레코딩 버튼 디폴트는 빠지게"): off on a new track and on every session opened. The transport's,
    // not an edit: no undo step, no unsaved change (the file still carries it, as older versions require)
    bool recArm = false, solo = false, mute = false;
    std::vector<Clip> clips;    // sorted by position, never overlapping
    int height = defaultHeight;
};

struct Session
{
    static constexpr int version = 1;
    static constexpr const char* fileExtension = ".lmrec";
    static constexpr int maxTracks = 8;   // = MixSession::maxChannels

    double sampleRate = 48000.0;
    std::vector<Track> tracks;
    Frames playhead = 0;          // the edit cursor / insertion point, saved with the session
    bool rateEstablished = false; // the first take fixes the rate, even if all its clips are later deleted

    Track* findTrack (const juce::Uuid& channelId) noexcept;
    const Track* findTrack (const juce::Uuid& channelId) const noexcept;
    /** The clip and its track, or {nullptr, nullptr}. */
    std::pair<Track*, Clip*> findClip (const juce::Uuid& clipId) noexcept;
    std::pair<const Track*, const Clip*> findClip (const juce::Uuid& clipId) const noexcept;
    /** The end of the last clip on any track (0 when empty). */
    Frames length() const noexcept;
};

/** A time range on some tracks (the selector's drag), or an insertion point when start == end. */
struct Selection
{
    Frames start = 0, end = 0;
    std::vector<juce::Uuid> tracks;   // channel ids, top to bottom
    bool isRange() const noexcept { return end > start && ! tracks.empty(); }
};

/** What 잘라내기 / 복사 keeps: per selected track (top to bottom) the clip pieces inside the range, their positions
    relative to the range start. */
struct Clipboard
{
    Frames length = 0;
    std::vector<std::vector<Clip>> tracks;
    bool isEmpty() const noexcept { return tracks.empty() || length <= 0; }
};

/** Edits. Each returns true when the session changed. Nothing ever moves by itself (gom 2026-12-09: "뒤가
    당겨붙지 않고 dvw 처럼 빈칸이 남아있고 잡아서 움직이게 해줘 자동으로 붙이는 기능 넣지마"): a cut leaves a gap, a
    paste covers what it lands on, and only the grabber moves clips - DVW's slip mode, with no shuffle / slip switch. */
namespace Edit
{
    /** Ctrl+E: splits the clips under the insertion point, or at both ends of a range, on the selection's tracks. */
    bool split (Session&, const Selection&);
    /** Ctrl+X: copy, then clear the range (a gap stays; the later clips do not move). */
    bool cut (Session&, const Selection&, Clipboard& out);
    /** Ctrl+C. */
    Clipboard copy (const Session&, const Selection&);
    /** Delete / Backspace: clears the range (a gap stays), the clipboard untouched. */
    bool remove (Session&, const Selection&);
    /** Ctrl+V covers the range at at.start, one clipboard row per selected track in selection order.
        With a single destination track the remaining rows go to the tracks below it. */
    bool paste (Session&, const Clipboard&, const Selection& at);
    /** Grabber: moves a clip along its own track (free, no snapping); it covers whatever it lands on. */
    bool moveClip (Session&, const juce::Uuid& clip, Frames newPosition);
    /** Trimmer: moves a clip's start / end edge, never past its file and never over its neighbours. */
    bool trimStart (Session&, const juce::Uuid& clip, Frames newStart);
    bool trimEnd (Session&, const juce::Uuid& clip, Frames newEnd);
    /** Fade handles: clamped so fadeIn + fadeOut <= length. */
    bool setFades (Session&, const juce::Uuid& clip, Frames fadeIn, Frames fadeOut);
    /** A finished take on its track: it covers whatever it lands on (punch-in replaces, nothing shifts). */
    bool placeTake (Session&, const juce::Uuid& channelId, const Clip& take);
}

/** Undo / redo by whole-session snapshots (a session is small). */
class History
{
public:
    /** Before an edit that changes the session: remembers it and clears the redo list. */
    void push (const Session& before);
    bool undo (Session& current);
    bool redo (Session& current);
    bool canUndo() const noexcept { return ! undoStack.empty(); }
    bool canRedo() const noexcept { return ! redoStack.empty(); }
    void clear();

private:
    friend class StudioController;
    static constexpr size_t limit = 200;
    std::vector<Session> undoStack, redoStack;
};

/** The session file: JSON (UTF-8), version 1. A clip file inside the session file's folder is stored relative to it,
    any other one absolute. Atomic save (temporary file, then replace). */
namespace SessionFile
{
    juce::Result save (const Session&, const juce::File& file);
    /** Writes a dated snapshot beside the session's Audio Files and retains its newest 15 backups. */
    juce::Result backup (const Session&, const juce::File& sessionFile, juce::Time);
    /** For a backup, sessionFile receives the original file in the enclosing session folder. */
    juce::Result load (const juce::File& file, Session& out, juce::File* sessionFile = nullptr);
}

/** One LiveMix mic channel, as the window's tracks follow them. */
struct ChannelInfo
{
    juce::Uuid id;
    juce::String name;
    bool stereo = false;
};

/** Keeps the tracks in step with the LiveMix session's mic channels: their order, names and width. A new channel
    comes in as a new track, ● off; a track whose channel is gone stays (hasChannel = false) after the others.
    True when anything changed. */
bool syncTracks (Session&, const std::vector<ChannelInfo>& channels);

} // namespace gocue::livemix::studio
