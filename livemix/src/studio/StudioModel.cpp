#include "StudioModel.h"
#include "../Localisation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace gocue::livemix::studio
{
namespace
{
constexpr auto maxFrame = std::numeric_limits<Frames>::max();

template <typename Tracks>
auto trackAt (Tracks& tracks, const juce::Uuid& id)
{
    return std::find_if (tracks.begin(), tracks.end(), [&] (const auto& t) { return t.channelId == id; });
}

template <typename S>
auto locateClip (S& session, const juce::Uuid& id) -> decltype (session.findClip (id))
{
    for (auto& track : session.tracks)
        for (auto& clip : track.clips)
            if (clip.id == id)
                return { &track, &clip };
    return {};
}

Clip slice (const Clip& source, Frames first, Frames last)
{
    auto part = source;
    part.position = first;
    part.sourceStart += first - source.position;
    part.length = last - first;
    part.fadeIn = first == source.position ? std::min (source.fadeIn, part.length) : 0;
    part.fadeOut = last == source.end() ? std::min (source.fadeOut, part.length) : 0;
    return part;
}

bool eraseRange (Track& track, Frames first, Frames last)
{
    auto& clips = track.clips;
    auto it = std::lower_bound (clips.begin(), clips.end(), first,
                                [] (const Clip& c, Frames f) { return c.end() <= f; });
    if (first >= last || it == clips.end() || it->position >= last)
        return false;
    while (it != clips.end() && it->position < last)
    {
        const bool keepLeft = it->position < first;
        if (it->end() > last)
        {
            auto right = slice (*it, last, it->end());
            if (keepLeft)
            {
                *it = slice (*it, it->position, first);
                right.id = juce::Uuid();
                clips.insert (it + 1, std::move (right));
            }
            else
                *it = std::move (right);
            break;
        }
        if (keepLeft)
        {
            *it = slice (*it, it->position, first);
            ++it;
        }
        else
            it = clips.erase (it);
    }
    return true;
}

void insertSorted (Track& track, Clip clip)
{
    auto it = std::lower_bound (track.clips.begin(), track.clips.end(), clip.position,
                                [] (const Clip& c, Frames f) { return c.position < f; });
    track.clips.insert (it, std::move (clip));
}

bool splitAt (Track& track, Frames at)
{
    auto& clips = track.clips;
    for (auto it = clips.begin(); it != clips.end() && it->position < at; ++it)
        if (at < it->end())
        {
            auto right = slice (*it, at, it->end());
            right.id = juce::Uuid();
            *it = slice (*it, it->position, at);
            clips.insert (it + 1, std::move (right));
            return true;
        }
    return false;
}

void fitFades (Clip& c)
{
    c.fadeIn = std::clamp (c.fadeIn, Frames (0), c.length);
    c.fadeOut = std::clamp (c.fadeOut, Frames (0), c.length - c.fadeIn);
}
}

Track* Session::findTrack (const juce::Uuid& id) noexcept
{
    const auto it = trackAt (tracks, id);
    return it == tracks.end() ? nullptr : &*it;
}
const Track* Session::findTrack (const juce::Uuid& id) const noexcept
{
    const auto it = trackAt (tracks, id);
    return it == tracks.end() ? nullptr : &*it;
}
std::pair<Track*, Clip*> Session::findClip (const juce::Uuid& id) noexcept { return locateClip (*this, id); }
std::pair<const Track*, const Clip*> Session::findClip (const juce::Uuid& id) const noexcept { return locateClip (*this, id); }
Frames Session::length() const noexcept
{
    Frames end = 0;
    for (const auto& t : tracks)
        if (! t.clips.empty()) end = std::max (end, t.clips.back().end());
    return end;
}

namespace Edit
{
bool split (Session& s, const Selection& sel)
{
    bool changed = false;
    for (const auto& id : sel.tracks)
        if (auto* track = s.findTrack (id))
        {
            changed |= splitAt (*track, sel.start);
            if (sel.end > sel.start) changed |= splitAt (*track, sel.end);
        }
    return changed;
}

Clipboard copy (const Session& s, const Selection& sel)
{
    Clipboard result;
    if (! sel.isRange() || sel.start < 0) return result;
    result.length = sel.end - sel.start;
    for (const auto& id : sel.tracks)
    {
        auto& row = result.tracks.emplace_back();
        if (const auto* track = s.findTrack (id))
            for (const auto& clip : track->clips)
            {
                const auto first = std::max (sel.start, clip.position), last = std::min (sel.end, clip.end());
                if (last > first)
                {
                    auto part = slice (clip, first, last);
                    part.position -= sel.start;
                    row.push_back (std::move (part));
                }
            }
    }
    return result;
}
bool remove (Session& s, const Selection& sel)
{
    bool changed = false;
    if (sel.isRange())
        for (const auto& id : sel.tracks)
            if (auto* track = s.findTrack (id)) changed |= eraseRange (*track, sel.start, sel.end);
    return changed;
}
bool cut (Session& s, const Selection& sel, Clipboard& out)
{
    if (! sel.isRange()) return false;
    out = copy (s, sel);
    return remove (s, sel);
}
bool paste (Session& s, const Clipboard& board, const Selection& at)
{
    if (board.isEmpty() || at.tracks.empty() || at.start < 0 || board.length > maxFrame - at.start) return false;
    auto next = trackAt (s.tracks, at.tracks.front());
    bool changed = false;
    for (size_t i = 0; i < board.tracks.size(); ++i)
    {
        auto dest = next;
        if (at.tracks.size() > 1)
        {
            if (i >= at.tracks.size()) break;
            dest = trackAt (s.tracks, at.tracks[i]);
            if (dest == s.tracks.end()) continue;
        }
        else
        {
            if (next == s.tracks.end()) break;
            ++next;
        }
        changed |= eraseRange (*dest, at.start, at.start + board.length);
        for (auto clip : board.tracks[i])
        {
            clip.position += at.start;
            clip.id = juce::Uuid();
            insertSorted (*dest, std::move (clip));
            changed = true;
        }
    }
    return changed;
}
bool moveClip (Session& s, const juce::Uuid& id, Frames position)
{
    const auto [track, clip] = s.findClip (id);
    if (! clip) return false;
    position = std::clamp (position, Frames (0), maxFrame - clip->length);
    if (clip->position == position) return false;
    auto moved = *clip;
    track->clips.erase (track->clips.begin() + (clip - track->clips.data()));
    moved.position = position;
    eraseRange (*track, position, moved.end());
    insertSorted (*track, std::move (moved));
    return true;
}
bool trimStart (Session& s, const juce::Uuid& id, Frames start)
{
    const auto [track, c] = s.findClip (id);
    if (! c) return false;
    const auto index = c - track->clips.data();
    const auto limit = index == 0 ? Frames (0) : (c - 1)->end();
    start = std::clamp (start, std::max (limit, c->position - c->sourceStart), c->end());
    if (c->position == start) return false;
    c->sourceStart += start - c->position;
    c->length = c->end() - start;
    c->position = start;
    if (c->length == 0) track->clips.erase (track->clips.begin() + index);
    else
    {
        c->fadeOut = std::min (c->fadeOut, c->length);
        c->fadeIn = std::min (c->fadeIn, c->length - c->fadeOut);
    }
    return true;
}
bool trimEnd (Session& s, const juce::Uuid& id, Frames end)
{
    const auto [track, c] = s.findClip (id);
    if (! c) return false;
    const auto limit = c == &track->clips.back() ? maxFrame : (c + 1)->position;
    const auto length = std::clamp (std::clamp (end, c->position, limit) - c->position,
                                    Frames (0), c->fileLength - c->sourceStart);
    if (c->length == length) return false;
    c->length = length;
    if (length == 0) track->clips.erase (track->clips.begin() + (c - track->clips.data()));
    else fitFades (*c);
    return true;
}
bool setFades (Session& s, const juce::Uuid& id, Frames in, Frames out)
{
    auto* clip = s.findClip (id).second;
    if (! clip) return false;
    in = std::clamp (in, Frames (0), out == clip->fadeOut ? clip->length - out : clip->length);
    out = std::clamp (out, Frames (0), clip->length - in);
    if (in == clip->fadeIn && out == clip->fadeOut) return false;
    clip->fadeIn = in;
    clip->fadeOut = out;
    return true;
}
bool placeTake (Session& s, const juce::Uuid& id, const Clip& take)
{
    auto* track = s.findTrack (id);
    if (! track || take.position < 0 || take.sourceStart < 0 || take.sourceStart > take.fileLength
        || take.length <= 0 || take.length > take.fileLength - take.sourceStart || take.length > maxFrame - take.position)
        return false;
    auto clip = take;
    fitFades (clip);
    eraseRange (*track, clip.position, clip.end());
    insertSorted (*track, std::move (clip));
    s.rateEstablished = true;
    return true;
}
}

void History::push (const Session& before)
{
    if (undoStack.size() == limit) undoStack.erase (undoStack.begin());
    undoStack.push_back (before);
    redoStack.clear();
}
namespace
{
bool restore (std::vector<Session>& from, std::vector<Session>& to, Session& current)
{
    if (from.empty()) return false;
    for (auto& track : from.back().tracks)   // the height and the ● are not edits: they stay as they are
        if (const auto* now = current.findTrack (track.channelId))
        {
            track.height = now->height;
            track.recArm = now->recArm;
        }
    to.push_back (std::move (current));
    current = std::move (from.back());
    from.pop_back();
    return true;
}
}
bool History::undo (Session& current) { return restore (undoStack, redoStack, current); }
bool History::redo (Session& current) { return restore (redoStack, undoStack, current); }
void History::clear() { undoStack.clear(); redoStack.clear(); }

bool syncTracks (Session& s, const std::vector<ChannelInfo>& channels)
{
    const auto live = std::min (channels.size(), static_cast<size_t> (Session::maxTracks));
    const bool sameOrder = s.tracks.size() >= live && std::equal (channels.begin(), channels.begin() + live,
        s.tracks.begin(), [] (const ChannelInfo& c, const Track& t)
        {
            return t.hasChannel && t.channelId == c.id && t.name == c.name && t.stereo == c.stereo;
        });
    if (sameOrder && std::none_of (s.tracks.begin() + live, s.tracks.end(), [] (const Track& t) { return t.hasChannel; }))
        return false;
    std::vector<Track> next;
    next.reserve (s.tracks.size());
    for (const auto& ch : channels)
    {
        if (next.size() == Session::maxTracks) break;
        auto it = trackAt (s.tracks, ch.id);
        if (it == s.tracks.end())
            next.emplace_back().channelId = ch.id;
        else
        {
            next.push_back (std::move (*it));
            s.tracks.erase (it);
        }
        auto& track = next.back();
        track.name = ch.name;
        track.stereo = ch.stereo;
        track.hasChannel = true;
    }
    for (auto& orphan : s.tracks)
    {
        orphan.hasChannel = false;
        next.push_back (std::move (orphan));
    }
    s.tracks = std::move (next);
    return true;
}

namespace SessionFile
{
namespace
{
using juce::var;
var object() { return var (new juce::DynamicObject()); }
var encode (const Session& s, const juce::File& folder)
{
    auto root = object();
    root.getDynamicObject()->setProperty ("version", Session::version);
    root.getDynamicObject()->setProperty ("sampleRate", s.sampleRate);
    root.getDynamicObject()->setProperty ("rateEstablished", s.rateEstablished || s.length() > 0);
    root.getDynamicObject()->setProperty ("playhead", s.playhead);
    juce::Array<var> tracks;
    for (const auto& t : s.tracks)
    {
        auto row = object();
        auto& track = *row.getDynamicObject();
        track.setProperty ("channelId", t.channelId.toString());
        track.setProperty ("name", t.name);
        track.setProperty ("stereo", t.stereo);
        track.setProperty ("hasChannel", t.hasChannel);
        track.setProperty ("recArm", t.recArm);
        track.setProperty ("solo", t.solo);
        track.setProperty ("mute", t.mute);
        track.setProperty ("height", t.height);
        juce::Array<var> clips;
        for (const auto& c : t.clips)
        {
            auto item = object();
            auto& clip = *item.getDynamicObject();
            clip.setProperty ("id", c.id.toString());
            clip.setProperty ("name", c.name);
            clip.setProperty ("file", c.file.isAChildOf (folder)
                ? c.file.getRelativePathFrom (folder).replaceCharacter ('\\', '/') : c.file.getFullPathName());
            clip.setProperty ("fileChannels", c.fileChannels);
            clip.setProperty ("fileLength", c.fileLength);
            clip.setProperty ("sourceStart", c.sourceStart);
            clip.setProperty ("length", c.length);
            clip.setProperty ("position", c.position);
            clip.setProperty ("fadeIn", c.fadeIn);
            clip.setProperty ("fadeOut", c.fadeOut);
            clips.add (item);
        }
        track.setProperty ("clips", clips);
        tracks.add (row);
    }
    root.getDynamicObject()->setProperty ("tracks", tracks);
    return root;
}

bool integer (const var& value) { return value.isInt() || value.isInt64(); }
bool readId (const var& value, juce::Uuid& id, std::set<juce::Uuid>& ids)
{
    const auto str = value.toString();
    if (! value.isString() || str.length() != 32 || ! str.containsOnly ("0123456789abcdefABCDEF")) return false;
    id = juce::Uuid (str);
    return ! id.isNull() && ids.insert (id).second;
}
bool decode (const var& root, const juce::File& folder, Session& s)
{
    if (! root["tracks"].isArray() || ! integer (root["playhead"]) || ! (integer (root["sampleRate"]) || root["sampleRate"].isDouble()))
        return false;
    s.sampleRate = root["sampleRate"];
    s.playhead = root["playhead"];
    if (! std::isfinite (s.sampleRate) || s.sampleRate <= 0 || s.playhead < 0) return false;
    if (root.hasProperty ("rateEstablished") && ! root["rateEstablished"].isBool()) return false;
    s.rateEstablished = root["rateEstablished"];
    std::set<juce::Uuid> trackIds, clipIds;
    int live = 0;
    for (const auto& row : *root["tracks"].getArray())
    {
        auto& t = s.tracks.emplace_back();
        if (! readId (row["channelId"], t.channelId, trackIds) || ! row["name"].isString() || ! row["clips"].isArray())
            return false;
        for (const auto* key : { "stereo", "hasChannel", "recArm", "solo", "mute" })
            if (! row[key].isBool()) return false;
        t.name = row["name"].toString();
        t.stereo = row["stereo"]; t.hasChannel = row["hasChannel"];
        t.recArm = row["recArm"]; t.solo = row["solo"]; t.mute = row["mute"];
        if (row.hasProperty ("height"))
        {
            if (! integer (row["height"])) return false;
            t.height = static_cast<int> (std::clamp<Frames> (row["height"], Track::minHeight, Track::maxHeight));
        }
        if (t.hasChannel && ++live > Session::maxTracks) return false;
        Frames last = 0;
        for (const auto& item : *row["clips"].getArray())
        {
            auto& c = t.clips.emplace_back();
            if (! readId (item["id"], c.id, clipIds) || ! item["name"].isString() || ! item["file"].isString())
                return false;
            for (const auto* key : { "fileChannels", "fileLength", "position", "length", "sourceStart", "fadeIn", "fadeOut" })
                if (! integer (item[key])) return false;
            const auto path = item["file"].toString();
            if (path.isEmpty()) return false;
            c.file = folder.getChildFile (path);
            c.name = item["name"].toString();
            const Frames width = item["fileChannels"];
            c.fileChannels = static_cast<int> (width);
            c.fileLength = item["fileLength"]; c.position = item["position"]; c.length = item["length"];
            c.sourceStart = item["sourceStart"]; c.fadeIn = item["fadeIn"]; c.fadeOut = item["fadeOut"];
            if ((width != 1 && width != 2) || c.position < last || c.length <= 0 || c.length > maxFrame - c.position
                || c.sourceStart < 0 || c.sourceStart > c.fileLength || c.length > c.fileLength - c.sourceStart
                || c.fadeIn < 0 || c.fadeIn > c.length || c.fadeOut < 0 || c.fadeOut > c.length - c.fadeIn)
                return false;
            last = c.end();
            s.rateEstablished = true;
        }
    }
    return true;
}
const juce::String backupDirectory ("Session File Backups");
const juce::String stampFormat ("%Y-%m-%d_%H-%M-%S");

bool isBackupStamp (const juce::String& stamp)
{
    if (stamp.replaceCharacters ("123456789", "000000000") != "0000-00-00_00-00-00") return false;
    const int year = stamp.substring (0, 4).getIntValue(), month = stamp.substring (5, 7).getIntValue();
    const int day = stamp.substring (8, 10).getIntValue();
    const int days[] = { 31, (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 29 : 28,
                         31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return year > 0 && month >= 1 && month <= 12 && day >= 1 && day <= days[month - 1]
        && stamp.substring (11, 13).getIntValue() < 24 && stamp.substring (14, 16).getIntValue() < 60
        && stamp.substring (17).getIntValue() < 60;
}

juce::Result write (const var& root, const juce::File& file)
{
    if (file != juce::File() && file.getParentDirectory().createDirectory().wasOk())
    {
        juce::TemporaryFile temp (file);
        const auto json = juce::JSON::toString (root);
        auto out = temp.getFile().createOutputStream();
        if (out && out->write (json.toRawUTF8(), json.getNumBytesAsUTF8()))
        {
            out->flush();
            const bool complete = out->getStatus().wasOk();
            out.reset();
            if (complete && temp.overwriteTargetFileWithTemporary()) return juce::Result::ok();
        }
    }
    return juce::Result::fail (trf ("레코딩 세션을 저장할 수 없습니다. {0}", file.getFullPathName()));
}
}

juce::Result save (const Session& s, const juce::File& file)
{
    return write (encode (s, file.getParentDirectory()), file);
}

juce::Result backup (const Session& s, const juce::File& file, juce::Time now)
{
    const auto folder = file.getParentDirectory();
    const auto backups = folder.getChildFile (backupDirectory);
    const auto prefix = file.getFileNameWithoutExtension() + ".bak.";
    auto root = encode (s, folder);
    root.getDynamicObject()->setProperty ("originalSessionFile", file.getFileName());
    const auto result = write (root, backups.getChildFile (prefix + now.formatted (stampFormat) + Session::fileExtension));
    if (result.failed()) return result;

    std::vector<juce::File> matching;
    for (const auto& entry : backups.findChildFiles (juce::File::findFiles, false, "*.lmrec"))
    {
        const auto name = entry.getFileNameWithoutExtension();
        if (name.startsWithIgnoreCase (prefix) && isBackupStamp (name.substring (prefix.length())))
            matching.push_back (entry);
    }
    std::sort (matching.begin(), matching.end(), [] (const auto& a, const auto& b) {
        return a.getFileName().compareIgnoreCase (b.getFileName()) > 0;
    });
    for (size_t i = 15; i < matching.size(); ++i)
        if (! matching[i].deleteFile())
            return juce::Result::fail (matching[i].getFullPathName());
    return result;
}

juce::Result load (const juce::File& file, Session& out, juce::File* sessionFile)
{
    const auto root = juce::JSON::parse (file);
    if (integer (root["version"]) && static_cast<Frames> (root["version"]) != Session::version)
        return juce::Result::fail (tr ("지원하지 않는 레코딩 세션 버전입니다."));
    Session loaded;
    auto original = file;
    if (root.hasProperty ("originalSessionFile"))
    {
        const auto name = root["originalSessionFile"].toString();
        if (! file.getParentDirectory().getFileName().equalsIgnoreCase (backupDirectory)
            || ! name.endsWithIgnoreCase (Session::fileExtension) || name.containsAnyOf ("/\\:"))
            return juce::Result::fail (trf ("레코딩 세션을 읽을 수 없습니다. {0}", file.getFullPathName()));
        original = file.getParentDirectory().getParentDirectory().getChildFile (name);
    }
    if (! integer (root["version"]) || ! decode (root, original.getParentDirectory(), loaded))
        return juce::Result::fail (trf ("레코딩 세션을 읽을 수 없습니다. {0}", file.getFullPathName()));
    out = std::move (loaded);
    if (sessionFile) *sessionFile = original;
    return juce::Result::ok();
}
}
}
