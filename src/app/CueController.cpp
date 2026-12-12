#include "app/CueController.h"
#include "app/ShortcutKeyInput.h"

#include <algorithm>

namespace gocue
{

namespace
{
    juce::String ko (const char* utf8) { return juce::String::fromUTF8 (utf8); }

    int standbyAfter (const CueList& cues, int first, int after)
    {
        if (after < cues.size())
            return after;   // including an explicit start-first-enter destination

        // At the end keep a visible row. Another GO on a playlist must reach its skip action.
        int last = cues.size() - 1;
        for (int parent = cues.parentIndexOf (last); parent >= 0; parent = cues.parentIndexOf (parent))
        {
            const auto& group = cues.get (parent).group;
            if (group.collapsed || (parent >= first && group.mode == GroupMode::playlist))
                last = parent;
        }
        return last;
    }
}

CueController::CueController (AudioEngine& e, ProjectDocument& d, Scheduler& s)
    : engine (e), document (d), scheduler (s), fadeRunner (e, d)
{
    clock = [this] { return scheduler.now(); };
    fadeRunner.clock = [this] { return clock(); };
    randomChoice = [] (int count) { return juce::Random::getSystemRandom().nextInt (juce::jmax (1, count)); };
}

bool CueController::isCueActive (const juce::Uuid& id) const
{
    if (engine.isPlaying (id) || fadeRunner.isRunning (id))
        return true;

    if (const auto w = waits.find (id); w != waits.end() && clock() < w->second.endsAt)
        return true;

    int index = -1;
    const auto* list = document.listContaining (id, &index);
    return list != nullptr && list->get (index).isGroup() && isGroupActive (*list, index);
}

CueController::GoResult CueController::triggerControl (const Cue& cue, int index, bool audition)
{
    const auto& ctl = cue.control;

    if (ctl.kind == ControlKind::wait)
    {
        // a wait that still runs follows the cue's second-trigger rule, as a playing audio cue does
        if (const auto w = waits.find (cue.id); w != waits.end() && clock() < w->second.endsAt)
        {
            switch (cue.secondTrigger)
            {
                case SecondTriggerAction::nothing:
                case SecondTriggerAction::devamp:   // nothing to finish early: the wait runs out on its own
                    status (ko ("이미 대기 중: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::panic:
                case SecondTriggerAction::stop:
                case SecondTriggerAction::hardStop:
                    cancelPendingFor (cue.id);   // its follow goes with it: nothing starts behind a cancelled wait
                    waits.erase (cue.id);
                    status (ko ("대기 취소: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::hardStopRestart:
                    cancelPreviousRun (cue.id);   // the previous run's follow must not fire for the new run (two follows = two starts)
                    break;                        // the wait starts over
            }
        }

        waits[cue.id] = { clock(), clock() + ctl.seconds, audition };
        status (ko ("대기 ") + juce::String (ctl.seconds, 2) + ko ("초: ") + cueLabel (index, cue));
        played.insert (cue.id);
        return GoResult::started;
    }

    if (ctl.kind == ControlKind::memo)
    {
        played.insert (cue.id);
        return GoResult::started;
    }

    int target = -1;
    CueList* targetList = ctl.targetId.isNull() ? nullptr : document.listContaining (ctl.targetId, &target);

    if (targetList == nullptr)
    {
        status (ko ("제어 큐에 대상이 없습니다: ") + cueLabel (index, cue), true);
        return GoResult::failed;
    }

    auto& cues = *targetList;   // the list the target lives in (not necessarily the active one)
    const Cue targetCue = cues.get (target);
    const auto targetLabel = cueLabel (target, targetCue);

    // Only playback actions on audition instances are local to an audition. Loading, moving
    // the playhead and editing the target all change the show itself.
    if (audition && ctl.kind != ControlKind::start)
    {
        if (ctl.kind != ControlKind::stop && ctl.kind != ControlKind::pause && ctl.kind != ControlKind::reset)
            return GoResult::ignored;

        if (hasLiveRun (targetCue))
            return GoResult::ignored;
    }

    switch (ctl.kind)
    {
        case ControlKind::start:
        {
            if (! targetCue.armed)
            {
                status (ko ("비활성 큐: 시작하지 않음: ") + targetLabel);
                break;
            }

            if (ctl.startTargetOnly)
            {
                // The recording already contains this cue's actual start and each continuation.
                startById (targetCue.id, audition, nullptr, true);
                status (ko ("시작: ") + targetLabel);
                break;
            }

            bool resumed = false;

            if (targetCue.isGroup())
            {
                // Match group pause, including nested children; a loaded cue
                // has not played yet and must not turn this start into a resume.
                for (int i : cues.descendantsOf (target))
                {
                    const auto id = cues.get (i).id;

                    if (engine.isPlaying (id) && engine.isPaused (id) && engine.isAuditioning (id) == audition)
                    {
                        engine.resume (id);
                        resumed = true;
                    }
                }
            }
            else if (engine.isPaused (targetCue.id) && engine.isAuditioning (targetCue.id) == audition)
            {
                engine.resume (targetCue.id);
                resumed = true;
            }

            if (resumed)
            {
                recordStart (cue.id);   // no new target start to record for a resume
                status (ko ("재개: ") + targetLabel);
            }
            else
            {
                fireSequence (cues, target, audition);   // like a GO on the target, without moving the playhead
                status (ko ("시작: ") + targetLabel);
            }
            break;
        }

        case ControlKind::stop:
            cancelPendingFor (targetCue.id);
            waits.erase (targetCue.id);

            if (targetCue.isGroup())
                stopGroup (targetCue.id, 0);
            else
            {
                fadeRunner.stop (targetCue.id);
                engine.stop (targetCue.id);
            }

            status (ko ("정지: ") + targetLabel);
            break;

        case ControlKind::pause:
            if (targetCue.isGroup())
            {
                for (int i : cues.descendantsOf (target))
                    if (engine.isPlaying (cues.get (i).id) && ! engine.isPaused (cues.get (i).id))
                        engine.pause (cues.get (i).id);
            }
            else if (engine.isPlaying (targetCue.id) && ! engine.isPaused (targetCue.id))
            {
                engine.pause (targetCue.id);
            }

            status (ko ("일시정지: ") + targetLabel);
            break;

        case ControlKind::load:
        {
            juce::String error;

            if (targetCue.makesSound() && ! engine.load (targetCue, targetCue.isMic() ? 0.0 : ctl.seconds, &error))
            {
                status (error, true);
                return GoResult::failed;
            }

            status (ko ("로드: ") + targetLabel);
            break;
        }

        case ControlKind::reset:
            cancelPendingFor (targetCue.id);
            waits.erase (targetCue.id);
            fadeRunner.stop (targetCue.id);

            if (targetCue.isGroup())
                stopGroup (targetCue.id, 0);
            else
                engine.stop (targetCue.id);

            played.erase (targetCue.id);
            status (ko ("리셋: ") + targetLabel);
            break;

        case ControlKind::gotoCue:
            // applied once the outermost GO / sequence has finished walking its list: switching lists in the
            // middle of a sequence would pull the rows out from under it
            pendingGoto.set = true;
            pendingGoto.container = document.containerOf (targetCue.id);
            pendingGoto.cueId = targetCue.id;
            status (ko ("이동: ") + targetLabel);
            break;

        case ControlKind::arm:
        case ControlKind::disarm:
        {
            const bool arm = ctl.kind == ControlKind::arm;
            cues.update (target, [arm] (Cue& c) { c.armed = arm; if (! arm) c.skipIfDisarmed = true; });   // older readers skip it too
            status ((arm ? ko ("활성화: ") : ko ("비활성화: ")) + targetLabel);
            break;
        }

        case ControlKind::target:
        {
            if (! targetCue.hasTarget())
            {
                status (ko ("대상 큐가 대상을 가질 수 없는 종류입니다: ") + targetLabel, true);
                return GoResult::failed;
            }

            const auto newTarget = ctl.secondTargetId;
            cues.update (target, [newTarget] (Cue& c) { c.setTargetId (newTarget); });
            status (ko ("대상 변경: ") + targetLabel);
            break;
        }

        case ControlKind::wait:
        case ControlKind::memo:
            break;
    }

    played.insert (cue.id);
    return GoResult::started;
}

bool CueController::isGroupActive (int index) const
{
    return isGroupActive (document.cues, index);
}

bool CueController::isGroupActive (const CueList& cues, int index) const
{
    if (! cues.isValidIndex (index))
        return false;

    const auto id = cues.get (index).id;

    if (playlists.count (id) != 0 || hasPendingFor (id))
        return true;

    for (int i : cues.descendantsOf (index))
    {
        const auto& c = cues.get (i);

        // a child's own follow (an observer) counts: the next child it leads to has not started yet, so the group is not over
        if (engine.isPlaying (c.id) || fadeRunner.isRunning (c.id) || hasPendingFor (c.id, true) || playlists.count (c.id) != 0)
            return true;

        if (const auto w = waits.find (c.id); w != waits.end() && clock() < w->second.endsAt)
            return true;   // a wait cue inside the group is still running
    }

    return false;
}

double CueController::remainingSecondsOf (const juce::Uuid& id) const
{
    for (const auto& p : engine.getPlayingCues())
        if (p.id == id && ! p.loaded)
            return p.remainingSeconds;

    return -1.0;
}

void CueController::stopGroup (const juce::Uuid& groupId, int fadeMs, bool previousRunOnly)
{
    if (previousRunOnly)
        cancelPreviousRun (groupId);
    else
        cancelPendingFor (groupId);
    playlists.erase (groupId);
    int index = -1;
    auto* list = document.listContaining (groupId, &index);

    if (list == nullptr)
        return;

    for (int i : list->descendantsOf (index))
    {
        const auto id = list->get (i).id;
        cancelPendingFor (id);
        playlists.erase (id);
        waits.erase (id);
        fadeRunner.stop (id);

        if (! engine.isPlaying (id))
            continue;

        if (fadeMs == 0)
            engine.stop (id);
        else if (fadeMs < 0)
            engine.fadeOutAndStop (id);
        else
            engine.fadeOutAndStop (id, fadeMs);
    }
}

int CueController::startGroup (int index, bool audition)
{
    return startGroup (document.cues, index, audition);
}

int CueController::startGroup (CueList& cues, int index, bool audition)
{
    audition = isAuditionRequested (audition);
    if (! cues.isValidIndex (index) || ! cues.get (index).isGroup())
        return juce::jmin (index + 1, cues.size());

    const Cue group = cues.get (index);
    const auto children = cues.childrenOf (index);
    const int end = cues.subtreeEnd (index);

    if (children.empty())
    {
        status (ko ("빈 그룹: ") + cueLabel (index, group));
        return end;
    }

    switch (group.group.mode)
    {
        case GroupMode::timeline:
        {
            // every child starts now (after its own pre-wait); the children's continue modes do not apply
            const double t = clock();

            for (int child : children)
            {
                const Cue c = cues.get (child);

                if (! c.armed)
                    continue;   // 비활성화

                scheduleStart (c.id, t + c.preWaitSeconds, audition, nullptr, { t });   // its pre-wait counts from the group's start
            }

            break;
        }

        case GroupMode::playlist:
        {
            PlaylistRun run;
            run.audition = audition;

            for (int child : children)
                run.order.push_back (cues.get (child).id);

            if (group.group.shuffle)
                for (int i = (int) run.order.size() - 1; i > 0; --i)
                    std::swap (run.order[(size_t) i], run.order[(size_t) randomChoice (i + 1)]);

            playlists[group.id] = std::move (run);
            playlistStep (group.id);
            break;
        }

        case GroupMode::startFirstEnter:
        {
            const int after = fireSequence (cues, children.front(), audition);
            return groupEnterDestination (cues, index, after);
        }

        case GroupMode::startFirst:
            fireSequence (cues, children.front(), audition);
            break;

        case GroupMode::random:
        {
            auto& used = randomUsed[group.id];
            std::vector<int> candidates;

            for (int child : children)
                if (used.count (cues.get (child).id) == 0 && cues.get (child).armed)
                    candidates.push_back (child);

            if (candidates.empty())
            {
                // everyone has had a turn: start a new round
                used.clear();

                for (int child : children)
                    if (cues.get (child).armed)
                        candidates.push_back (child);
            }

            if (candidates.empty())
            {
                status (ko ("그룹에 활성 큐가 없습니다: ") + cueLabel (index, group));
                break;
            }

            const int chosen = candidates[(size_t) juce::jlimit (0, (int) candidates.size() - 1, randomChoice ((int) candidates.size()))];
            const auto& child = cues.get (chosen);
            used.insert (child.id);
            const double from = clock();
            scheduleStart (child.id, from + child.preWaitSeconds, audition, nullptr, { from });
            break;
        }
    }

    return end;
}

void CueController::playlistStep (const juce::Uuid& groupId)
{
    auto it = playlists.find (groupId);

    if (it == playlists.end())
        return;

    const auto* group = document.findCueAnywhere (groupId);

    if (group == nullptr || ! group->isGroup())
    {
        playlists.erase (it);
        return;
    }

    auto& run = it->second;
    const bool loop = group->group.loop;
    const bool shuffle = group->group.shuffle;
    const bool crossfade = group->group.crossfade && group->group.crossfadeSeconds > 0.0;
    const double xf = group->group.crossfadeSeconds;

    // Search the tail of this round, then one complete new order (including any skipped slots).
    bool wrapped = false;
    for (;;)
    {
        if (run.position >= (int) run.order.size())
        {
            if (! loop || wrapped || run.order.empty())
                break;

            wrapped = true;
            run.position = 0;

            if (shuffle)
            {
                const auto lastPlayed = run.current;   // the child that really played last (a disarmed one at the end of the order never did)

                for (int i = (int) run.order.size() - 1; i > 0; --i)
                    std::swap (run.order[(size_t) i], run.order[(size_t) randomChoice (i + 1)]);

                // a 랜덤 반복 jukebox: the new round must not open with the song that just ended - among the children
                // that can play (a disarmed or deleted one at the front is skipped below, so the first playable counts)
                std::vector<size_t> playable;

                for (size_t k = 0; k < run.order.size(); ++k)
                    if (const auto* c = document.findCueAnywhere (run.order[k]); c != nullptr && c->armed)
                        playable.push_back (k);

                if (playable.size() > 1 && run.order[playable[0]] == lastPlayed)
                    std::swap (run.order[playable[0]], run.order[playable[(size_t) juce::jlimit (1, (int) playable.size() - 1, 1 + randomChoice ((int) playable.size() - 1))]]);
            }
        }

        const auto childId = run.order[(size_t) run.position];
        const auto* child = document.findCueAnywhere (childId);

        if (child == nullptr || ! child->armed)
        {
            ++run.position;   // deleted / disarmed: skip
            continue;
        }

        run.current = childId;
        const double from = clock();   // the child's pre-wait counts from now (getRunningWaits)
        const double startAt = from + child->preWaitSeconds;
        const bool audition = run.audition;

        int startId = 0;
        const bool started = scheduleStart (childId, startAt, audition, &startId, { from }) != GoResult::failed;

        // scheduleStart runs a zero-pre-wait child at once, and that child may be a control cue that stops (and so
        // erases) this very playlist. From here 'run' and 'it' may be dangling: re-find the entry before any more use.
        it = playlists.find (groupId);

        if (it == playlists.end())
            return;

        if (! started)
        {
            // could not start (file missing ...): on to the next, but a list where nothing starts must not spin forever
            if (++it->second.failures >= (int) it->second.order.size())
                break;

            ++it->second.position;
            continue;
        }

        it->second.failures = 0;

        // a zero-pre-wait child can re-enter this playlist (a control cue that starts / advances G): the re-entrant
        // call already installed the follow watch for whatever is playing now. If this run has moved off the child we
        // dispatched, do not install a second watch (it would start the next child while the current one plays).
        if (it->second.current != childId)
            return;

        // the list's own start of this child (a start of it put on by another run is not the list's) - recorded only now:
        // a re-entrant step above has already moved the list on and set its own
        it->second.currentStartId = startId;

        // the pre-wait of the child after this one: a crossfade must start that much earlier to land on time
        double nextPreWait = 0.0;

        {
            auto& r = it->second;
            const int nextPos = r.position + 1 < (int) r.order.size() ? r.position + 1 : (loop && ! r.order.empty() ? 0 : -1);

            if (nextPos >= 0)
                if (const auto* nextChild = document.findCueAnywhere (r.order[(size_t) nextPos]))
                    nextPreWait = juce::jmax (0.0, nextChild->preWaitSeconds);
        }

        // the next child follows when this one is over (or 'xf' seconds before its end for a crossfade); a group,
        // a wait or a fade counts as running as long as the controller says so, not only while the engine plays it
        track (scheduler.watch ([this, childId, startAt, crossfade, xf, nextPreWait]
                                {
                                    if (clock() < startAt)
                                        return false;

                                    if (! isCueActive (childId))
                                        return true;

                                    if (! crossfade || ! engine.isPlaying (childId))
                                        return false;

                                    const double remaining = remainingSecondsOf (childId);
                                    return remaining >= 0.0 && remaining <= xf + nextPreWait;
                                },
                                [this, groupId, childId, crossfade, xf, nextPreWait, audition]
                                {
                                    if (crossfade && engine.isPlaying (childId) && engine.isAuditioning (childId) == audition)
                                    {
                                        const int ms = (int) std::lround (xf * 1000.0);

                                        if (nextPreWait > 0.0)   // fade out when the next one actually starts
                                            track (scheduler.schedule (clock() + nextPreWait, [this, childId, ms, audition]
                                            {
                                                if (engine.isPlaying (childId) && engine.isAuditioning (childId) == audition)
                                                    engine.fadeOutAndStop (childId, ms);
                                            }), groupId, audition, PendingKind::step);
                                        else
                                            engine.fadeOutAndStop (childId, ms);
                                    }

                                    if (auto next = playlists.find (groupId); next != playlists.end())
                                    {
                                        ++next->second.position;
                                        playlistStep (groupId);
                                    }
                                }), groupId, audition, PendingKind::step);
        return;
    }

    playlists.erase (groupId);   // the end of the list (or nothing playable)
}

bool CueController::playlistSkip (const juce::Uuid& groupId, int delta)
{
    auto it = playlists.find (groupId);

    if (it == playlists.end())
        return false;

    const auto* group = document.findCueAnywhere (groupId);
    cancelPendingFor (groupId, Cancel::keepObservers);   // the playlist's watch on the current child - not the group's own follow, which outlives the skip
    const auto current = it->second.current;

    if (! current.isNull())
    {
        cancelPendingFor (current);   // still in its pre-wait: it must not come alive later next to the new entry

        if (engine.isPlaying (current))
        {
            if (group != nullptr && group->group.crossfade && group->group.crossfadeSeconds > 0.0)
                engine.fadeOutAndStop (current, (int) std::lround (group->group.crossfadeSeconds * 1000.0));
            else
                engine.fadeOutAndStop (current);
        }
        else
        {
            stopCue (current);   // a nested group / wait / fade
        }
    }

    it->second.position = juce::jmax (0, it->second.position + delta);
    playlistStep (groupId);
    return true;
}

void CueController::status (const juce::String& message, bool isError)
{
    if (onStatus)
        onStatus (message, isError);
}

juce::String CueController::cueLabel (int index, const Cue& cue)
{
    return "#" + juce::String (index + 1) + " " + cue.name;
}

juce::Uuid CueController::resolveTarget (bool ignoreFadingOut) const
{
    if (const auto* selected = document.cues.getSelected())
        for (const auto& p : engine.getPlayingCues())
            if (p.id == selected->id && ! p.loaded && ! (ignoreFadingOut && p.fadingOut))
                return p.id;

    return engine.getMostRecentlyStartedCue (ignoreFadingOut);
}

bool CueController::isGoLocked() const
{
    const double window = document.settings.doubleGoSeconds;
    return window > 0.0 && clock() - lastGoTime < window;
}

bool CueController::refusesDoubleFire (const juce::Uuid& cueId, const juce::String& label, double observedSeconds)
{
    // the GO window on a cue's hotkey / cart click (a setting): the same cue pressed again inside it is one press - another
    // cue is not held back (sound effects on neighbouring keys come fast on purpose)
    const auto& settings = document.settings;

    if (! settings.doubleGoHotkeys || settings.doubleGoSeconds <= 0.0)
        return false;

    const double now = observedSeconds >= 0.0 ? observedSeconds : clock();

    if (const auto it = lastFireTimes.find (cueId); it != lastFireTimes.end() && now - it->second < settings.doubleGoSeconds)
    {
        status (ko ("더블 GO 방지, 무시: ") + label);

        if (onGoRejected)
            onGoRejected();

        return true;
    }

    lastFireTimes[cueId] = now;
    return false;
}

std::map<juce::Uuid, double> CueController::ducksFor (const juce::Uuid& cueId) const
{
    std::map<juce::Uuid, double> contributions;

    for (const auto& [ducker, duck] : activeDucks)
    {
        // not by itself (a restart), not what it spares (its own children), and not by a duck cue that is over but whose
        // release has not run yet (its follower starts in the same tick)
        if (ducker == cueId || duck.spare.count (cueId) != 0 || ! isCueActive (ducker))
            continue;

        contributions[ducker] = duck.levelDb;
    }

    return contributions;
}

void CueController::releaseDuck (const juce::Uuid& id)
{
    const auto it = activeDucks.find (id);

    if (it == activeDucks.end())
        return;   // already released (a panic, a new project): nothing of it is on anyone

    const double ramp = it->second.seconds;
    scheduler.cancel (it->second.watchId);
    activeDucks.erase (it);

    for (auto& target : ducks)
        target.second.erase (id);

    refreshDucks (ramp);
}

void CueController::clearDucks()
{
    for (const auto& d : activeDucks)
        scheduler.cancel (d.second.watchId);

    activeDucks.clear();
    ducks.clear();
}

void CueController::track (int schedulerId, const juce::Uuid& owner, bool audition, PendingKind kind, int runId)
{
    // forget entries the scheduler has already run
    pending.erase (std::remove_if (pending.begin(), pending.end(), [this] (const Pending& p) { return ! scheduler.isPending (p.id); }), pending.end());
    pending.push_back ({ schedulerId, owner, kind, runId });
    pending.back().audition = audition;
}

int CueController::getNumPending() const
{
    int n = 0;

    for (const auto& p : pending)
        if (scheduler.isPending (p.id))
            ++n;

    return n;
}

bool CueController::hasPendingStarts() const noexcept
{
    if (! playlists.empty() || std::any_of (pending.begin(), pending.end(), [this] (const Pending& p) { return scheduler.isPending (p.id); }))
        return true;

    const auto now = clock();
    return std::any_of (waits.begin(), waits.end(), [now] (const auto& w) { return now < w.second.endsAt; });
}

std::vector<WaitProgress> CueController::getRunningWaits() const
{
    std::vector<WaitProgress> out;
    const double now = clock();

    for (const auto& p : pending)
    {
        // a start that is still to come (a fired or cancelled entry stays in 'pending' until track() sweeps it)
        if (p.kind != PendingKind::start || ! scheduler.isPending (p.id) || now >= p.at)
            continue;

        if (now < p.preWaitFrom)
        {
            // still inside the previous cue's post-wait: that cue's countdown, once that cue has started
            if (! p.postWaitOwner.isNull() && now >= p.postWaitFrom)
                out.push_back ({ p.postWaitOwner, WaitProgress::Kind::postWait, p.postWaitFrom, p.preWaitFrom, p.audition, p.owner, p.id });
        }
        else if (p.at > p.preWaitFrom)
        {
            out.push_back ({ p.owner, WaitProgress::Kind::preWait, p.preWaitFrom, p.at, p.audition, p.owner, p.id });
        }
    }

    for (const auto& w : waits)
        if (now < w.second.endsAt)
            out.push_back ({ w.first, WaitProgress::Kind::waitCue, w.second.startedAt, w.second.endsAt, w.second.audition, juce::Uuid::null(), 0 });

    return out;
}

bool CueController::hasPendingFor (const juce::Uuid& cueId, bool includeObservers) const
{
    for (const auto& p : pending)
        if (p.owner == cueId && (includeObservers || p.kind != PendingKind::observer) && scheduler.isPending (p.id))
            return true;

    return false;
}

void CueController::cancelPending()
{
    for (const auto& p : pending)
        scheduler.cancel (p.id);

    pending.clear();
}

void CueController::cancelPendingFor (const juce::Uuid& cueId, Cancel scope, int keepRunId)
{
    auto matches = [&] (const Pending& p)
    {
        if (p.owner != cueId || (keepRunId != 0 && p.runId == keepRunId))
            return false;

        switch (scope)
        {
            case Cancel::all:           return true;
            case Cancel::keepObservers: return p.kind != PendingKind::observer;
            case Cancel::startsOnly:    return p.kind == PendingKind::start;
        }

        return true;
    };

    // scheduled starts actually taken away (a fired one that lingers until the next sweep is not one): the follow the walk
    // put on for each and the auto-continue chain behind each go too
    std::vector<int> cancelledStarts;

    for (const auto& p : pending)
        if (matches (p))
        {
            if (p.kind == PendingKind::start && scheduler.isPending (p.id))
                cancelledStarts.push_back (p.id);

            scheduler.cancel (p.id);
        }

    pending.erase (std::remove_if (pending.begin(), pending.end(), matches), pending.end());

    for (const int startId : cancelledStarts)
    {
        cancelRunOf (cueId, startId);
        cancelChainBehind (cueId, startId);
    }

    if (scope == Cancel::all)
        cancelChainsOf (cueId, keepRunId != 0 ? keepRunId : -1);   // the whole cue goes: every chain behind any of its runs (a restart keeps the run starting now)
    // the duck this cue put on the others is not released here: its own watch lets go when the cue is really over
    // (after a stop fade too), over the cue's duck time - see applyDuck()
}

void CueController::cancelRunOf (const juce::Uuid& owner, int startId)
{
    if (startId == 0)
        return;

    auto ofRun = [&] (const Pending& p) { return p.owner == owner && p.runId == startId && p.kind != PendingKind::start; };

    for (const auto& p : pending)
        if (ofRun (p))
            scheduler.cancel (p.id);

    pending.erase (std::remove_if (pending.begin(), pending.end(), ofRun), pending.end());
}

void CueController::cancelChainBehind (const juce::Uuid& owner, int startId)
{
    std::vector<std::pair<juce::Uuid, int>> work { { owner, startId } };

    while (! work.empty())
    {
        const auto [o, s] = work.back();
        work.pop_back();
        std::vector<Pending> behind;

        // only starts still to come: a start that fired already (its entry lingers until the next sweep) is a run of
        // its own now - its follow stays, whatever happens to the cue it was put on behind
        for (const auto& p : pending)
            if (p.kind == PendingKind::start && p.postWaitOwner == o && p.afterStartId == s && scheduler.isPending (p.id))
                behind.push_back (p);

        for (const auto& p : behind)
        {
            scheduler.cancel (p.id);
            pending.erase (std::remove_if (pending.begin(), pending.end(), [&p] (const Pending& q) { return q.id == p.id; }), pending.end());
            cancelRunOf (p.owner, p.id);         // the follow put on for that start
            work.emplace_back (p.owner, p.id);   // and whatever hangs off it
        }
    }
}

void CueController::cancelChainsOf (const juce::Uuid& owner, int keepStartId)
{
    std::vector<Pending> behind;

    for (const auto& p : pending)
        if (p.kind == PendingKind::start && p.postWaitOwner == owner && p.afterStartId != keepStartId && scheduler.isPending (p.id))
            behind.push_back (p);

    for (const auto& p : behind)
    {
        scheduler.cancel (p.id);
        pending.erase (std::remove_if (pending.begin(), pending.end(), [&p] (const Pending& q) { return q.id == p.id; }), pending.end());
        cancelRunOf (p.owner, p.id);
        cancelChainBehind (p.owner, p.id);
    }
}

void CueController::cancelStart (int startId)
{
    if (startId <= 0)
        return;

    const auto it = std::find_if (pending.begin(), pending.end(), [startId] (const Pending& p) { return p.id == startId && p.kind == PendingKind::start; });

    if (it == pending.end() || ! scheduler.isPending (startId))
        return;   // fired or gone already

    const auto owner = it->owner;
    scheduler.cancel (startId);
    pending.erase (it);
    cancelRunOf (owner, startId);
    cancelChainBehind (owner, startId);
    int index = -1;

    if (const auto* list = document.listContaining (owner, &index))
        status (ko ("대기 취소: ") + cueLabel (index, list->get (index)));
}

void CueController::cancelScheduledStart (const juce::Uuid& cueId)
{
    if (! hasPendingFor (cueId))
        return;

    cancelPendingFor (cueId, Cancel::startsOnly);   // its scheduled starts and the chain behind them; a running instance stays
    int index = -1;

    if (const auto* list = document.listContaining (cueId, &index))
        status (ko ("대기 취소: ") + cueLabel (index, list->get (index)));
}

void CueController::cancelWait (const juce::Uuid& cueId, WaitProgress::Kind kind, int startId)
{
    if (kind == WaitProgress::Kind::postWait)
    {
        cancelStart (startId);   // that one start of the next cue: a run of it started on its own, or put on by another run, stays
        return;
    }

    if (kind == WaitProgress::Kind::preWait)
    {
        // the card names a start: one that fired (or went) since the screen was drawn is nothing to act on - least of all
        // by stopping the list that just started it
        const auto entry = std::find_if (pending.begin(), pending.end(),
                                         [&] (const Pending& p) { return p.id == startId && p.kind == PendingKind::start && p.owner == cueId; });

        if (startId <= 0 || entry == pending.end() || ! scheduler.isPending (startId))
            return;
    }

    // the current child of a running playlist: its own wait, or the very start the list put on for it (a start of the
    // same child put on by another run - a restart, a GO on it - is that start alone) - the list cannot go on without its child
    for (const auto& run : playlists)
        if (run.second.current == cueId && (kind == WaitProgress::Kind::waitCue || (startId != 0 && run.second.currentStartId == startId)))
        {
            const auto groupId = run.first;
            int index = -1;
            const auto* list = document.listContaining (groupId, &index);
            const auto label = list != nullptr ? cueLabel (index, list->get (index)) : juce::String();
            stopGroup (groupId, 0);   // erases the playlist entry: no further use of 'run'
            status (ko ("플레이리스트 정지: ") + label);
            return;
        }

    if (kind == WaitProgress::Kind::waitCue)
        stopCue (cueId);         // its wait and its follow
    else
        cancelStart (startId);   // that one scheduled start with its follow and chain
}

void CueController::cancelPreviousRun (const juce::Uuid& cueId)
{
    // a scheduled start of this cue is firing: the sequence walk that scheduled it put the new run's follow on for it (tagged
    // with the start's id) - that follow belongs to the run starting now; everything else of the cue goes (an earlier run's
    // follow, and the follow of a direct GO in between, which this start replaces - later is not the same as this run's)
    cancelPendingFor (cueId, Cancel::all, firingStartCue == cueId ? firingStartId : 0);
}

//==============================================================================
bool CueController::isAuditionRequested (bool requested) const noexcept
{
    return requested || document.settings.alwaysAudition;
}

AudioEngine::PlayOptions CueController::playOptions (bool audition) const
{
    AudioEngine::PlayOptions options;
    options.startSeconds = startOffsetForNextPlay;
    options.explicitStart = explicitStartForNextPlay;

    if (! isAuditionRequested (audition))
        return options;

    options.audition = true;

    switch (document.settings.audition)
    {
        case WorkspaceSettings::Audition::unchanged:      break;
        case WorkspaceSettings::Audition::none:           options.silent = true; break;
        case WorkspaceSettings::Audition::alternatePatch:
            options.patchOverride = document.settings.auditionPatchId;

            if (options.patchOverride.isNull() || document.findPatch (options.patchOverride) == nullptr)
                options.silent = true;   // the alternate patch was deleted: audition without output rather than for real
            break;
    }

    return options;
}

CueController::GoResult CueController::trigger (const Cue& cue, bool audition)
{
    return trigger (cue, audition, nullptr);
}

CueController::GoResult CueController::trigger (const Cue& cue, bool audition, int* sequenceAfter)
{
    // a cue that ends up starting itself (A -> start B -> start A, a group holding its own start cue) is refused
    if (std::find (dispatchStack.begin(), dispatchStack.end(), cue.id) != dispatchStack.end())
    {
        status (ko ("순환 참조라서 실행하지 않음: ") + cue.name, true);
        return GoResult::failed;
    }

    if (dispatchStack.size() >= 32)
    {
        status (ko ("실행 사슬이 너무 깊어서 멈춤: ") + cue.name, true);
        return GoResult::failed;
    }

    if (isPanicLatched())   // every start passes here: GO, hotkey, cart button, preview, wall clock, follow, control cue
    {
        status (ko ("전체 정지 진행 중: 시작하지 않음: ") + cue.name);
        return GoResult::failed;
    }

    if (! cue.armed)   // 비활성화: not from a cart button, a preview, a scheduled start or a control cue either
    {
        status (ko ("비활성 큐: 시작하지 않음: ") + cue.name);
        return GoResult::failed;
    }

    const DepthGuard depth (*this);
    const bool fadeInTarget = startNextAtLevelFor == cue.id;
    dispatchStack.push_back (cue.id);
    const auto result = triggerImpl (cue, audition, sequenceAfter);
    dispatchStack.pop_back();

    if (! firstTriggerSeen)
    {
        firstTriggerSeen = true;
        firstTriggerResult = result;
    }

    // A group or Start may dispatch immediately or much later. Record the actual targets in both cases.
    // A fade-in itself supplies its target's initial level and starts it on replay.
    if (result == GoResult::started && ! fadeInTarget && ! cue.isGroup()
        && ! (cue.isControl() && cue.control.kind == ControlKind::start))
        recordStart (cue.id);

    return result;
}

void CueController::applyPendingGoto()
{
    if (! pendingGoto.set)
        return;

    pendingGoto.set = false;

    if (pendingGoto.container >= 0 && pendingGoto.container != document.getActiveContainer())
        document.setActiveContainer (pendingGoto.container);   // a target in another list / cart brings that one to the front

    if (const int index = document.cues.indexOf (pendingGoto.cueId); index >= 0)
    {
        document.cues.setPlayheadIndex (index);
        gotoApplied = true;
    }
}

void CueController::recordStart (const juce::Uuid& id)
{
    if (! recording)
        return;

    recorded.push_back ({ id, juce::jmax (0.0, clock() - recordingStart) });
    if (recorded.size() == 1)
        document.markDirty();   // a pending timeline participates in normal Save / Discard / Cancel
}

void CueController::startRecording()
{
    recording = true;
    recordingStart = clock();
    recorded.clear();
    status (ko ("시퀀스 녹음 시작 — 지금부터 시작되는 큐와 시각을 기록합니다"));
}

std::vector<CueController::RecordedStart> CueController::stopRecording()
{
    recording = false;
    auto result = std::move (recorded);
    recorded.clear();
    status (ko ("시퀀스 녹음 정지: ") + juce::String (result.size()) + ko ("개 기록"));
    return result;
}

CueController::GoResult CueController::triggerImpl (const Cue& cue, bool audition, int* sequenceAfter)
{
    int index = -1;
    CueList* listPtr = document.listContaining (cue.id, &index);
    CueList& cues = listPtr != nullptr ? *listPtr : document.cues;   // the list the cue lives in (any list / cart)
    audition = isAuditionRequested (audition);

    if (audition && ! cue.isFade() && hasLiveRun (cue))
        return GoResult::ignored;

    if (cue.isControl())
        return triggerControl (cue, index, audition);

    if (cue.isGroup())
    {
        if (index < 0)
            return GoResult::failed;

        if (isGroupActive (cues, index))
        {
            if (const auto run = playlists.find (cue.id); cue.group.mode == GroupMode::playlist && run != playlists.end())
            {
                if (run->second.audition != audition)
                    return GoResult::ignored;

                playlistSkip (cue.id, 1);
                status (ko ("플레이리스트 다음: ") + cueLabel (index, cue));
                return GoResult::ignored;
            }

            switch (cue.secondTrigger)
            {
                case SecondTriggerAction::nothing:
                    status (ko ("이미 재생 중: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::panic:
                    stopGroup (cue.id, (int) std::lround (document.settings.panicSeconds * 1000.0));
                    status (ko ("페이드 정지: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::stop:
                    stopGroup (cue.id, -1);
                    status (ko ("페이드 정지: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::hardStop:
                    stopGroup (cue.id, 0);
                    status (ko ("정지: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::devamp:
                    for (int i : cues.descendantsOf (index))
                        if (engine.isPlaying (cues.get (i).id))
                            engine.finishCurrentPass (cues.get (i).id);

                    status (ko ("이번 반복까지만: ") + cueLabel (index, cue));
                    return GoResult::ignored;

                case SecondTriggerAction::hardStopRestart:
                    stopGroup (cue.id, 0, true);   // the follow of the run starting now (put on by the walk that scheduled it) stays
                    break;
            }
        }

        const int after = startGroup (cues, index, audition);
        if (sequenceAfter != nullptr && cue.group.mode == GroupMode::startFirstEnter)
            *sequenceAfter = after;
        played.insert (cue.id);
        return GoResult::started;
    }

    if (cue.isFade())
    {
        if (audition)
        {
            // a fade acts on the live instance of its target: an audition would alter (or stop) the real show
            status (ko ("페이드 큐는 미리듣기할 수 없습니다: ") + cueLabel (index, cue), true);
            return GoResult::failed;
        }

        if (const auto* fadeTarget = document.findCueAnywhere (cue.fade.targetId); fadeTarget != nullptr && engine.isAuditioning (fadeTarget->id))
        {
            status (ko ("대상이 미리듣기 중이라 페이드하지 않습니다: ") + cueLabel (index, cue), true);
            return GoResult::failed;
        }

        juce::String error;
        bool targetAutoStarted = false;

        // a volume cue never starts its target; one without a target falls through to the missing-target error below
        if (cue.fade.mode == FadeMode::volume && document.findCueAnywhere (cue.fade.targetId) != nullptr
            && (! engine.isPlaying (cue.fade.targetId) || engine.isStopping (cue.fade.targetId)))
        {
            status (ko ("볼륨 큐 대상이 재생 중이 아니라 건너뜀: ") + cueLabel (index, cue));
            return GoResult::failed;
        }

        if (cue.fade.mode == FadeMode::fadeIn)
        {
            const auto* target = document.findCueAnywhere (cue.fade.targetId);

            if (target != nullptr && ! target->makesSound())
            {
                status (ko ("페이드 인 대상은 소리 큐여야 합니다: ") + cueLabel (index, cue), true);
                return GoResult::failed;
            }

            if (target != nullptr)
            {
                const double floorDb = document.settings.minLevelDb;

                if (engine.isPaused (target->id))
                {
                    // paused: it comes back at the floor and the fade lifts it
                    engine.setLiveGainDb (target->id, floorDb);
                    engine.resume (target->id);
                }
                else if (! engine.isPlaying (target->id) || engine.isStopping (target->id))
                {
                    // not playing (or on its way out): a fresh instance starts at the floor; the request is keyed to this
                    // target so that nothing a control cue starts in between can take it
                    startNextAtLevelFor = target->id;
                    startNextLevelDb = floorDb;
                    const auto started = startById (target->id, false);
                    startNextAtLevelFor = juce::Uuid::null();

                    if (started != GoResult::started)
                    {
                        status (ko ("페이드 인 대상을 시작하지 못함: ") + cueLabel (index, cue), true);
                        return GoResult::failed;
                    }

                    targetAutoStarted = true;
                }
                // already running: the fade lifts it from where it is
            }
        }

        // a running fade fired again restarts from where its target is now
        if (! fadeRunner.start (cue, &error, targetAutoStarted))
        {
            status (error, true);
            return GoResult::failed;
        }

        played.insert (cue.id);   // the second colour applies to fades too
        return GoResult::started;
    }

    if (cue.isDevamp())
    {
        const auto targetId = cue.devamp.targetId;

        if (targetId.isNull() || document.findCueAnywhere (targetId) == nullptr)
        {
            status (ko ("디밴프 큐에 대상이 없습니다: ") + cueLabel (index, cue), true);
            return GoResult::failed;
        }

        if (! engine.isPlaying (targetId))
        {
            status (ko ("디밴프 대상이 재생 중이 아닙니다: ") + cueLabel (index, cue), true);
            return GoResult::failed;
        }

        if (audition && ! engine.isAuditioning (targetId))
            return GoResult::ignored;

        const auto instance = engine.getStartOrder (targetId);
        const double secondsToBoundary = engine.finishCurrentPass (targetId, cue.devamp.stopTarget);

        if (secondsToBoundary < 0.0)
        {
            status (ko ("디밴프 대상에 끝낼 반복이 없습니다: ") + cueLabel (index, cue), true);
            return GoResult::failed;
        }

        status (ko ("디밴프: ") + cueLabel (index, cue));

        if (cue.devamp.startNextCue)
        {
            // the cue after this one starts the moment the target reaches its loop point: watched on the target's own
            // timeline (a pause or rate change moves the moment; a stop or restart of the target cancels it)
            const auto nextId = cues.isValidIndex (index + 1) ? cues.get (index + 1).id : juce::Uuid::null();
            const juce::int64 boundary = engine.getVirtualPosition (targetId) < 0 ? -1
                                       : engine.getVirtualPosition (targetId)
                                         + (juce::int64) std::llround (secondsToBoundary * juce::jmax (AudioCueData::minRate, engine.getLiveRate (targetId)) * engine.getFileSampleRate (targetId));
            const double deadline = clock() + secondsToBoundary + 1.0;   // a stalled position (device stopped) must not wait forever

            if (! nextId.isNull() && boundary >= 0)
            {
                track (scheduler.watch ([this, targetId, instance, boundary, deadline]
                                        {
                                            if (engine.getStartOrder (targetId) != instance)
                                                return true;   // gone or restarted: the action checks and does nothing

                                            const auto pos = engine.getVirtualPosition (targetId);
                                            return pos >= boundary - engine.getBlockSize() || clock() >= deadline;
                                        },
                                        [this, targetId, instance, nextId, audition]
                                        {
                                            if (engine.getStartOrder (targetId) != instance)
                                                return;

                                            int nextIndex = -1;

                                            if (auto* nextList = document.listContaining (nextId, &nextIndex))
                                                fireSequence (*nextList, nextIndex, audition);
                                        }), cue.id, audition);
                if (sequenceAfter != nullptr)
                    *sequenceAfter = sequenceEnd (cues, index + 1);
            }
        }

        return GoResult::started;
    }

    // a normal GO on a cue that is auditioning restarts it with the real output (QLab); a fade-in's floor request
    // means a fresh instance whatever the second-trigger rule says
    if (engine.isPlaying (cue.id) && startNextAtLevelFor != cue.id && ! (engine.isAuditioning (cue.id) && ! audition))
    {
        switch (cue.secondTrigger)
        {
            case SecondTriggerAction::nothing:
                status (ko ("이미 재생 중: ") + cueLabel (index, cue));
                return GoResult::ignored;

            case SecondTriggerAction::panic:
                cancelPendingFor (cue.id);
                engine.fadeOutAndStop (cue.id, (int) std::lround (document.settings.panicSeconds * 1000.0));
                status (ko ("페이드 정지: ") + cueLabel (index, cue));
                return GoResult::ignored;

            case SecondTriggerAction::stop:
                cancelPendingFor (cue.id);
                engine.fadeOutAndStop (cue.id);
                status (ko ("페이드 정지: ") + cueLabel (index, cue));
                return GoResult::ignored;

            case SecondTriggerAction::hardStop:
                cancelPendingFor (cue.id);
                engine.stop (cue.id);
                status (ko ("정지: ") + cueLabel (index, cue));
                return GoResult::ignored;

            case SecondTriggerAction::devamp:
                if (cue.isMic() || engine.finishCurrentPass (cue.id) < 0.0)
                {
                    status (ko ("끝낼 반복이 없습니다: ") + cueLabel (index, cue), true);   // a mic cue, or no loop pass
                    return GoResult::ignored;
                }

                status (ko ("이번 반복까지만: ") + cueLabel (index, cue));
                return GoResult::ignored;

            case SecondTriggerAction::hardStopRestart:
                cancelPreviousRun (cue.id);   // the previous run's follow must not fire for the new run (this run's own stays)
                break;                        // play() restarts the running instance
        }
    }

    juce::String error;

    auto options = playOptions (audition);

    if (startNextAtLevelFor == cue.id)   // a fade-in cue starts this target at the fade floor
    {
        options.hasStartGain = true;
        options.startGainDb = startNextLevelDb;
        startNextAtLevelFor = juce::Uuid::null();
    }

    // under a running duck cue it starts at the ducked level (a restart keeps it). The very contributions it starts with
    // are what its restore takes off again: looked up once, not again after play() (a duck cue may end meanwhile)
    const auto contributions = ducksFor (cue.id);
    double duckTotal = 0.0;

    for (const auto& c : contributions)
        duckTotal += c.second;

    options.duckDb = juce::jlimit (Cue::minGainDb, Cue::maxGainDb, duckTotal);

    if (! engine.play (cue, options, &error))
    {
        status (error, true);
        return GoResult::failed;
    }

    if (contributions.empty())
        ducks.erase (cue.id);
    else
        ducks[cue.id] = contributions;

    played.insert (cue.id);
    return GoResult::started;
}

//==============================================================================
void CueController::applyFadeStopOthers (const Cue& cue, const std::set<juce::Uuid>& spare)
{
    if (! cue.fadeStopOthers.enabled)
        return;

    const int ms = (int) std::lround (cue.fadeStopOthers.seconds * 1000.0);
    const auto scope = cue.fadeStopOthers.scope;
    const auto ownTarget = cue.targetId();   // a fade / devamp / control cue must not fade its own target out
    const int ownContainer = document.containerOf (cue.id);

    // peers = same parent in the same list; list = the cue's own list / cart; all = every list
    auto inScope = [&] (const juce::Uuid& otherId)
    {
        if (scope == FadeStopScope::all)
            return true;

        if (document.containerOf (otherId) != ownContainer)
            return false;

        if (scope == FadeStopScope::list)
            return true;

        const auto* other = document.findCueAnywhere (otherId);
        return other == nullptr || other->parentId == cue.parentId;
    };

    // running fade cues are "others" too
    for (const auto& f : fadeRunner.getRunning())
        if (spare.count (f.fadeId) == 0 && inScope (f.fadeId))
        {
            fadeRunner.stop (f.fadeId);
            cancelChainsOf (f.fadeId);   // the auto-continue starts behind it go with it
        }

    for (const auto& p : engine.getPlayingCues())
    {
        if (spare.count (p.id) != 0 || p.id == ownTarget || p.loaded)
            continue;

        if (inScope (p.id))
        {
            engine.fadeOutAndStop (p.id, ms);
            cancelChainsOf (p.id);   // the auto-continue starts put on behind it go with it - a spared cue's start among them too
        }
    }

    // a run in scope must not carry on behind the fade: a playlist would start its next child, a follow its next cue,
    // a pre-wait its cue, a wait cue its continuation
    auto stopsToo = [&] (const juce::Uuid& id) { return spare.count (id) == 0 && id != ownTarget && inScope (id); };
    std::vector<juce::Uuid> owners;

    for (const auto& p : pending)
        if (stopsToo (p.owner))
            owners.push_back (p.owner);

    for (const auto& owner : owners)
        cancelPendingFor (owner);

    // a playlist or a wait cue ended here has no engine instance: the chain behind it is taken away by name, even when its
    // next cue is the spared one (that start was put on behind the run that ends now)
    for (auto it = playlists.begin(); it != playlists.end();)
    {
        if (stopsToo (it->first))
        {
            cancelChainsOf (it->first);
            it = playlists.erase (it);
        }
        else
            ++it;
    }

    for (auto it = waits.begin(); it != waits.end();)
    {
        if (stopsToo (it->first))
        {
            cancelChainsOf (it->first);
            it = waits.erase (it);
        }
        else
            ++it;
    }
}

void CueController::refreshDucks (double rampSeconds)
{
    for (auto it = ducks.begin(); it != ducks.end();)
    {
        if (! engine.isPlaying (it->first) || it->second.empty())
        {
            engine.setDuckDb (it->first, 0.0, rampSeconds);
            it = ducks.erase (it);
            continue;
        }

        // contributions add up (two -6 dB ducks = -12 dB), within the gain range
        double total = 0.0;

        for (const auto& c : it->second)
            total += c.second;

        engine.setDuckDb (it->first, juce::jlimit (Cue::minGainDb, Cue::maxGainDb, total), rampSeconds);
        ++it;
    }
}

void CueController::applyDuck (const Cue& cue, const std::set<juce::Uuid>& spare)
{
    if (! cue.duck.enabled)
    {
        releaseDuck (cue.id);   // restarted with its duck switched off meanwhile: what the earlier run put on the others comes off
        return;
    }

    const auto id = cue.id;
    auto& active = activeDucks[id];
    active.levelDb = cue.duck.levelDb;
    active.seconds = cue.duck.seconds;
    active.spare = spare;

    // what plays now is taken down over the duck time; what starts while this cue runs starts ducked (duckFor)
    for (const auto& p : engine.getPlayingCues())
    {
        if (spare.count (p.id) != 0 || p.loaded)
            continue;

        ducks[p.id][id] = cue.duck.levelDb;
    }

    refreshDucks (cue.duck.seconds);

    // this cue's contribution ends when the cue is really over - after its stop fade, not when its schedules are cancelled -
    // and the others come back over the duck time. Not tracked with the run: a stop must not release the duck early, and
    // a group's own watch must not count as the group still running. One watch per duck cue: an earlier run's watch is
    // cancelled outright rather than reused - in the tick that ends the earlier run and (through a follow) starts this one,
    // that watch is already out of the queue on its way to firing, and would come back for a second look
    if (active.watchId > 0)
        scheduler.cancel (active.watchId);

    active.watchId = scheduler.watch ([this, id] { return ! isCueActive (id); },
                                      [this, id] { releaseDuck (id); });
}

std::set<juce::Uuid> CueController::familyOf (const Cue& cue) const
{
    std::set<juce::Uuid> family { cue.id };
    int index = -1;

    if (cue.isGroup())
        if (const auto* list = document.listContaining (cue.id, &index))
            for (int i : list->descendantsOf (index))
                family.insert (list->get (i).id);

    return family;
}

bool CueController::hasLiveRun (const Cue& cue) const
{
    const auto family = familyOf (cue);
    for (const auto& id : family)
    {
        if ((engine.isPlaying (id) && ! engine.isAuditioning (id)) || fadeRunner.isRunning (id) || activeDucks.count (id) != 0)
            return true;
        if (const auto w = waits.find (id); w != waits.end() && ! w->second.audition && clock() < w->second.endsAt)
            return true;
        if (const auto run = playlists.find (id); run != playlists.end() && ! run->second.audition)
            return true;
    }

    for (const auto& p : pending)
        if (! p.audition && (family.count (p.owner) || family.count (p.postWaitOwner)) && scheduler.isPending (p.id))
            return true;

    return false;
}

CueController::GoResult CueController::startById (const juce::Uuid& id, bool audition, int* sequenceAfter, bool recordedStart)
{
    const auto* cue = document.findCueAnywhere (id);

    if (cue == nullptr)
        return GoResult::failed;   // deleted while it was waiting

    Cue copy = *cue;
    if (recordedStart && copy.isDevamp())
        copy.devamp.startNextCue = false;   // the boundary start has its own entry in the timeline
    const auto result = trigger (copy, audition, sequenceAfter);

    if (result != GoResult::started || isAuditionRequested (audition))
        return result;

    // a group's own fade-stop-others / duck must not hit the children it just started - nor may a control cue's hit
    // the group it just started (its children are what the operator hears of it)
    auto spare = familyOf (copy);

    if (copy.isControl() && copy.control.needsTarget())
        if (const auto* target = document.findCueAnywhere (copy.control.targetId))
            for (const auto& id2 : familyOf (*target))
                spare.insert (id2);

    applyFadeStopOthers (copy, spare);
    applyDuck (copy, spare);
    return result;
}

CueController::GoResult CueController::fire (const juce::Uuid& cueId, bool audition)
{
    if (const auto* cue = document.findCueAnywhere (cueId); cue != nullptr && refusesDoubleFire (cueId, cue->name))
        return GoResult::rejectedDoubleGo;

    return startById (cueId, audition);
}

void CueController::advanceDevampStandby (const juce::Uuid& devampId, const GoStandby& standby, int after)
{
    // Only a devamp that actually reserved its continuation can advance the row left ready by GO.
    if (after < 0 || standby.cueId.isNull() || document.settings.goKeepsStandby)
        return;

    if (auto* list = document.listById (standby.listId))
    {
        const int index = list->indexOf (devampId);
        if (index >= 0 && list->getPlayheadIndex() == index + 1 && list->getPlayhead()->id == standby.cueId)
            list->setPlayheadIndex (standbyAfter (*list, index, after));
    }
}

CueController::GoResult CueController::scheduleStart (const juce::Uuid& id, double atSeconds, bool audition, int* scheduledId,
                                                     StartTiming timing, int* sequenceAfter)
{
    if (scheduledId != nullptr)
        *scheduledId = 0;

    if (atSeconds <= clock())
        return startById (id, audition, sequenceAfter);

    // the start is told its own scheduler id: a restart it causes must spare what the walk puts on for this very run
    auto startId = std::make_shared<int> (0);
    *startId = scheduler.schedule (atSeconds, [this, id, audition, startId, standby = timing.devampStandby]
    {
        const juce::ScopedValueSetter<int> firing (firingStartId, *startId);
        const juce::ScopedValueSetter<juce::Uuid> firingCue (firingStartCue, id);
        int after = -1;
        startById (id, audition, &after);
        advanceDevampStandby (id, standby, after);
    });
    track (*startId, id, audition, PendingKind::start, *startId);

    // what the UI shows while the start waits: the cue's pre-wait from the moment it began, and before that the
    // post-wait of the auto-continue cue it follows (see getRunningWaits)
    auto& entry = pending.back();   // the one track() just added
    entry.at = atSeconds;
    entry.preWaitFrom = timing.preWaitFrom >= 0.0 ? juce::jmin (timing.preWaitFrom, atSeconds) : atSeconds;
    entry.postWaitOwner = timing.postWaitOwner;
    entry.postWaitFrom = timing.postWaitFrom;
    entry.afterStartId = timing.afterStartId;

    if (scheduledId != nullptr)
        *scheduledId = *startId;

    return GoResult::started;
}

int CueController::groupEnterDestination (const CueList& cues, int index, int childAfter) const
{
    const int end = cues.subtreeEnd (index);
    const auto children = cues.childrenOf (index);
    if (children.empty())
        return end;

    if (childAfter >= 0)
        return juce::jmin (childAfter, end);

    // Predict only this group's entry before its pre-wait; follow destinations use the original sequence walk.
    for (int child : children)
    {
        const auto& cue = cues.get (child);
        if (! cue.armed)
            continue;

        if (cue.continueMode == ContinueMode::autoFollow)
            return juce::jmin (sequenceEnd (cues, children.front()), end);

        if (cue.continueMode == ContinueMode::none)
            return cue.isGroup() && cue.group.mode == GroupMode::startFirstEnter
                       ? groupEnterDestination (cues, child) : cues.subtreeEnd (child);
    }

    return end;
}

int CueController::sequenceEnd (int index) const
{
    return sequenceEnd (document.cues, index);
}

int CueController::sequenceEnd (const CueList& cues, int index) const
{
    // a sequence runs along siblings: the chain stops at the end of the enclosing group
    if (! cues.isValidIndex (index))
        return juce::jmin (juce::jmax (index, 0), cues.size());

    const int parent = cues.parentIndexOf (index);
    const int bound = parent >= 0 ? cues.subtreeEnd (parent) : cues.size();
    int i = index;

    while (! cues.get (i).armed || cues.get (i).continueMode != ContinueMode::none)
    {
        const auto& cue = cues.get (i);
        if (cue.armed && cue.isDevamp() && cue.devamp.startNextCue)
            break;   // its own continue mode is ignored, and only a successful devamp can reserve the next row

        const int next = cues.subtreeEnd (i);

        if (next >= bound)
            break;

        i = next;
    }

    return juce::jmin (cues.subtreeEnd (i), cues.size());
}

int CueController::fireSequence (int index, bool audition)
{
    return fireSequence (document.cues, index, audition);
}

int CueController::fireSequence (CueList& cues, int index, bool audition)
{
    return fireSequence (cues, index, audition, {});
}

int CueController::fireSequence (CueList& cues, int index, bool audition, GoStandby standby)
{
    if (! cues.isValidIndex (index))
        return juce::jmin (juce::jmax (index, 0), cues.size());

    if (isPanicLatched())
    {
        status (ko ("전체 정지 진행 중: 시작하지 않음"));   // GO / hotkey / wall clock: nothing starts until the panic is over
        return index;
    }

    const DepthGuard depth (*this);   // a goto inside the sequence applies once this walk is over
    audition = isAuditionRequested (audition);

    // A follow may lead through further follows or waits. Keep the original GO's prediction throughout.
    const auto standbyFor = [&] (int row)
    {
        if (! standby.listId.isNull() && standby.cueId.isNull() && cues.isValidIndex (row))
            return GoStandby { standby.listId, cues.get (row).id };
        return standby;
    };

    // the sequence walks the siblings of 'index' (a group counts as one cue; its children are its own business)
    const int parent = cues.parentIndexOf (index);
    const int bound = parent >= 0 ? cues.subtreeEnd (parent) : cues.size();
    double t = clock();
    int i = index;
    auto postWaitOwner = juce::Uuid::null();   // the auto-continue cue whose post-wait the next start waits out (getRunningWaits) ...
    double postWaitFrom = -1.0;                // ... and when that cue started ...
    int postWaitStartId = 0;                   // ... and its scheduled start (0 = it started at once): the next start hangs off it (cancelChainBehind)

    while (i >= 0 && i < bound)
    {
        const Cue cue = cues.get (i);   // copy: starting a cue may not change the list, but be safe
        const int next = cues.subtreeEnd (i);

        if (! cue.armed)   // 비활성화: the playhead passes over it
        {
            i = next;
            continue;
        }

        const double startAt = t + cue.preWaitSeconds;

        // The cue this sequence starts with is fired again while its pre-wait still runs (or while it plays and has a
        // pre-wait): its second-trigger rule applies now, not after another pre-wait, and a pending start is never
        // doubled - a hotkey pressed twice is one start
        if (i == index && cue.preWaitSeconds > 0.0 && (hasPendingFor (cue.id) || isCueActive (cue.id)))
        {
            if (audition && hasLiveRun (cue))
                return next;

            const bool playing = engine.isPlaying (cue.id);
            const bool running = isCueActive (cue.id);   // playing, waiting (a wait cue), or a group with children on the go

            // a running playlist answers a second GO with its next child, as it does without a pre-wait
            if (running && cue.isGroup() && cue.group.mode == GroupMode::playlist && playlists.count (cue.id) != 0)
            {
                trigger (cue, audition);
                return next;
            }

            // a normal GO on a cue that is auditioning restarts it for real whatever its rule says (as go() / trigger() do)
            const bool auditionRestart = playing && engine.isAuditioning (cue.id) && ! audition;
            const auto rule = auditionRestart ? SecondTriggerAction::hardStopRestart : cue.secondTrigger;

            if (rule == SecondTriggerAction::nothing)
                return next;   // the run (or its pre-wait) goes on untouched

            if (rule == SecondTriggerAction::hardStopRestart)
            {
                // the pre-wait starts over, and so does the sequence: the starts the earlier walk scheduled for the
                // cues behind this one (auto-continue) go too, or they would come up twice. The same walk as below -
                // a disarmed cue is stepped over, the chain ends at the first cue that does not auto-continue - and a
                // later cue that is already playing keeps its run (its follow, its duck): only its start was doubled
                for (int k = index; k >= 0 && k < bound; k = cues.subtreeEnd (k))
                {
                    const auto& c = cues.get (k);

                    if (! c.armed)
                        continue;

                    if (! audition || ! hasLiveRun (c))
                        cancelPendingFor (c.id, k == index || ! isCueActive (c.id) ? Cancel::all : Cancel::startsOnly);

                    if (c.continueMode != ContinueMode::autoContinue || (c.isDevamp() && c.devamp.startNextCue))
                        break;   // where the start walk ends too
                }
            }
            else
            {
                if (running)
                    trigger (cue, audition);   // stop / fade / devamp the running instance now (a wait is cancelled; a devamp keeps its follow, as always)
                else
                    cancelPendingFor (cue.id);   // a start still in its pre-wait: dropped

                return next;   // the re-trigger is answered: nothing new starts behind it
            }
        }

        int runId = 0;   // the scheduled start's id: the follow put on below is that run's own (a restart from it keeps it)
        const bool enter = cue.isGroup() && cue.group.mode == GroupMode::startFirstEnter
                           && cue.continueMode == ContinueMode::none;
        const bool devampNext = cue.isDevamp() && cue.devamp.startNextCue;
        StartTiming timing { t, postWaitOwner, postWaitFrom, postWaitStartId };
        if (devampNext)
            timing.devampStandby = standbyFor (next);

        int after = -1;   // belongs to this start alone; a nested group/control cannot supply its destination
        const auto result = scheduleStart (cue.id, startAt, audition, &runId, timing, &after);

        if (result == GoResult::ignored)
            return next;   // the second-trigger rule acted on (or kept) the running instance: its own sequence stands, no new one is put behind it

        // a devamp that starts the next cue itself is its own continuation: its continue mode is ignored
        if (devampNext)
        {
            advanceDevampStandby (cue.id, standby, after);   // immediate start inside a follow, after GO has returned
            return after >= 0 ? after : next;
        }
        if (cue.continueMode == ContinueMode::none)
            return enter && (after >= 0 || runId != 0) ? groupEnterDestination (cues, i, after) : next;

        if (cue.continueMode == ContinueMode::autoContinue)
        {
            postWaitOwner = cue.id;   // the next start shows as this cue's post-wait until t
            postWaitFrom = startAt;
            postWaitStartId = runId;
            t = startAt + cue.postWaitSeconds;
            i = next;
            continue;
        }

        // auto-follow: the rest of the chain starts when this cue has finished (a disarmed cue is over at once).
        // The next cue is remembered by id: rows may be inserted / deleted / moved meanwhile. An observer of the run
        // (see track): a group's follow must not count as the group still running, or it would wait for itself.
        const auto nextId = next < bound ? cues.get (next).id : juce::Uuid::null();
        const auto id = cue.id;
        const bool armed = cue.armed;
        const int end = sequenceEnd (cues, index);

        if (! nextId.isNull())
            track (scheduler.watch ([this, id, startAt, armed] { return clock() >= startAt && (! armed || ! isCueActive (id)); },
                                    [this, nextId, audition, standby = standbyFor (end)]
                                    {
                                        int nextIndex = -1;

                                        if (auto* nextList = document.listContaining (nextId, &nextIndex))
                                            fireSequence (*nextList, nextIndex, audition, standby);
                                    }), id, audition, PendingKind::observer, runId);

        return end;
    }

    return juce::jmin (juce::jmax (i, 0), cues.size());
}

//==============================================================================
CueController::GoResult CueController::go (bool audition, double observedSeconds, bool pauseWhenPlaying)
{
    const auto& settings = document.settings;
    const double now = observedSeconds >= 0.0 ? observedSeconds : clock();

    if (settings.requireKeyUp && goKeyDown)
    {
        if (onGoRejected)
            onGoRejected();

        return GoResult::rejectedKeyUp;
    }

    if (isPanicLatched())
    {
        status (ko ("전체 정지 진행 중: 시작하지 않음"));   // neither a start nor a resume during the panic
        return GoResult::failed;
    }

    if (settings.doubleGoSeconds > 0.0 && now - lastGoTime < settings.doubleGoSeconds)
    {
        if (onGoRejected)
            onGoRejected();

        return GoResult::rejectedDoubleGo;
    }

    const auto acceptGo = [this, now]
    {
        goKeyDown = true;
        lastGoTime = now;
    };

    // Plain play/pause Space controls the existing players, including previews, on their own outputs.
    // A GO (including Alt+Space) may only resume players on the requested output.
    const bool togglePlayback = pauseWhenPlaying && ! audition;
    audition = isAuditionRequested (audition);
    const auto playing = engine.getPlayingCues();
    bool resumed = false;
    for (const auto& p : playing)
        if (! p.loaded && p.paused && (togglePlayback || p.audition == audition))
        {
            engine.resume (p.id);
            resumed = true;
        }

    if (resumed)
    {
        acceptGo();   // the resume above follows the output rule (E2-01): no resumeAll here
        status (ko ("재개"));
        return GoResult::resumed;
    }

    if (togglePlayback)
    {
        // 스페이스바 재생/일시정지: what plays is paused (a loaded cue is not playing yet); a resume is the branch above
        bool pausedAny = false;

        for (const auto& p : playing)
            if (! p.loaded && ! p.paused)
            {
                engine.pause (p.id);
                pausedAny = true;
            }

        if (pausedAny)
        {
            acceptGo();
            status (ko ("일시정지"));
            return GoResult::paused;
        }
    }

    const auto* cue = document.getStandbyCue();

    if (cue == nullptr)
        return GoResult::nothingSelected;

    acceptGo();
    const int index = document.cues.getPlayheadIndex();
    const Cue copy = *cue;

    // a running cue that is fired again follows its second-trigger rule instead of starting a sequence
    // (unless it is auditioning and this is a normal GO: then it restarts for real)
    if (engine.isPlaying (copy.id) && copy.secondTrigger != SecondTriggerAction::hardStopRestart
        && ! (engine.isAuditioning (copy.id) && ! audition))
    {
        const auto result = trigger (copy, audition);
        if (! settings.goKeepsStandby)
            document.cues.advancePlayhead();
        return result;
    }

    firstTriggerSeen = false;
    firstTriggerResult = GoResult::started;
    gotoApplied = false;
    GoStandby standby;
    if (! settings.goKeepsStandby)
        standby.listId = document.getContainerInfo (document.getActiveContainer()).id;
    const int after = fireSequence (document.cues, index, audition, standby);

    if (gotoApplied)
    {
        gotoApplied = false;   // a goto cue in the sequence put the playhead where it wanted (maybe in another list)
        status (ko ("GO: ") + cueLabel (index, copy));
        return GoResult::started;
    }
    const bool targeting = copy.isFade() || copy.isDevamp() || copy.isGroup() || copy.isControl();
    const bool firstFailed = copy.armed && copy.preWaitSeconds <= 0.0
                             && (targeting ? (firstTriggerSeen && firstTriggerResult == GoResult::failed) : ! engine.isPlaying (copy.id));
    const bool anyStarted = isCueActive (copy.id) || getNumPending() > 0 || (targeting && ! firstFailed);

    if (firstFailed)
    {
        // the first cue could not be started (missing file, fade / devamp target not playing ...): trigger() already
        // reported it, and that message must stay visible instead of a "GO:" line
        if (! settings.goKeepsStandby)
            document.cues.setPlayheadIndex (standbyAfter (document.cues, index, after));
        return GoResult::failed;
    }

    if (anyStarted || ! copy.armed)
        status ((audition ? ko ("오디션 GO: ") : ko ("GO: ")) + cueLabel (index, copy));

    if (! settings.goKeepsStandby)
        document.cues.setPlayheadIndex (standbyAfter (document.cues, index, after));
    return GoResult::started;
}

void CueController::goKeyReleased()
{
    goKeyDown = false;
}

void CueController::fireSequenceById (const juce::Uuid& id, bool audition)
{
    int index = -1;
    auto* list = document.listContaining (id, &index);

    if (list == nullptr)
        return;

    if (! list->get (index).armed)
    {
        // looked at once more right before the start: a trigger fired earlier in the same second may have disarmed it,
        // and a key aimed at a disarmed cue starts nothing (fireSequence would pass on to the next cue)
        status (ko ("비활성 큐, 트리거 무시: ") + cueLabel (index, list->get (index)));
        return;
    }

    fireSequence (*list, index, audition);
}

bool CueController::handleHotkey (const juce::KeyPress& key)
{
    const auto description = key.getTextDescription();

    if (description.isEmpty())
        return false;

    // the match is found first and fired after the walk: the start may switch lists (a goto in the sequence), which
    // would pull the list - and the cue reference - out from under the walk
    juce::Uuid matchId = juce::Uuid::null();

    document.forEachList ([&] (CueList& cues)   // hotkeys reach into every list and cart
    {
        if (! matchId.isNull())
            return;   // one key fires one cue (the loader clears duplicates; this guards a live edit race)

        for (int i = 0; i < cues.size(); ++i)
        {
            const auto& cue = cues.get (i);

            if (cue.hotkey.isNotEmpty() && ShortcutKeyInput::keysOverlap (juce::KeyPress::createFromDescription (cue.hotkey), key))
            {
                matchId = cue.id;
                return;
            }
        }
    });

    if (matchId.isNull())
        return false;

    InputInvocation input;
    input.id = matchId.toString();
    input.observedTimeMs = clock() * 1000.0;
    return triggerCueById (matchId, input);
}

bool CueController::triggerCueById (const juce::Uuid& matchId, const InputInvocation& input)
{
    int index = -1;
    const auto* list = document.listContaining (matchId, &index);
    if (list == nullptr) return false;
    if (! input.active) return true; // release changes input state, never stops a cue
    const auto& cue = list->get (index);
    const auto label = cueLabel (index, cue);
    const bool armed = cue.armed;

    if (! armed)
    {
        status (ko ("비활성 큐, 핫키 무시: ") + label);   // GO passes over a disarmed cue; a key aimed at it starts nothing (not the next cue either)
        return true;
    }

    if (refusesDoubleFire (matchId, label, input.observedTimeMs * 0.001))
        return true;   // the key is taken (nothing else may act on it), the cue is left alone

    status (ko ("핫키: ") + label);   // before the start: what goes wrong in it (a missing file, a panic) overwrites this
    fireSequenceById (matchId, false);   // hotkeys do not move the playhead
    return true;
}

bool CueController::handleHotkeyRepeat (const juce::KeyPress& key) const
{
    bool found = false;

    document.forEachList ([&] (CueList& cues)
    {
        for (const auto& cue : cues.getAll())
            if (cue.hotkey.isNotEmpty() && ShortcutKeyInput::keysOverlap (juce::KeyPress::createFromDescription (cue.hotkey), key))
                found = true;
    });

    return found;
}

void CueController::checkWallClock (juce::Time now)
{
    const juce::int64 second = now.toMilliseconds() / 1000;

    if (second == lastWallClockSecond)
        return;

    // every second since the last check is examined (a busy message thread - a long file open, a plugin scan - must
    // not skip 12:00:00); after a longer gap (sleep, a clock change) only the current second counts
    const juce::int64 catchUp = (juce::int64) wallClockCatchUpSeconds;
    juce::int64 from = lastWallClockSecond < 0 || second - lastWallClockSecond > catchUp || second < lastWallClockSecond ? second : lastWallClockSecond + 1;
    lastWallClockSecond = second;

    // the matches are collected first and fired after the walk: a start may switch lists (a goto), which would pull
    // the list out from under the walk
    struct Due { juce::Uuid id; juce::String label; bool armed; };
    std::vector<Due> due;

    for (juce::int64 s = from; s <= second; ++s)
    {
        const juce::Time t (s * 1000);
        const int hour = t.getHours(), minute = t.getMinutes(), sec = t.getSeconds();
        const int dayBit = 1 << t.getDayOfWeek();   // 0 = Sunday

        document.forEachList ([&] (CueList& cues)   // every list and cart
        {
            for (int i = 0; i < cues.size(); ++i)
            {
                const auto& cue = cues.get (i);
                const auto& wc = cue.wallClock;

                if (wc.enabled && wc.hour == hour && wc.minute == minute && wc.second == sec && (wc.daysMask & dayBit) != 0)
                {
                    // a clock set back brings a second round again: a cue fires once per second of its clock (a new project forgets)
                    if (const auto fired = wallClockFired.find (cue.id); fired != wallClockFired.end() && fired->second >= s)
                        continue;

                    wallClockFired[cue.id] = s;
                    due.push_back ({ cue.id, cueLabel (i, cue), cue.armed });
                }
            }
        });
    }

    for (const auto& d : due)
    {
        if (! d.armed)
        {
            status (ko ("비활성 큐, 시간 트리거 무시: ") + d.label);   // a disarmed cue starts nothing - not the next cue either
            continue;
        }

        status (ko ("시간 트리거: ") + d.label);
        fireSequenceById (d.id, false);
    }
}

bool CueController::loadSelected (double startSeconds)
{
    const auto* cue = document.cues.getSelected();

    if (cue == nullptr)
        return false;

    juce::String error;

    if (! engine.load (*cue, startSeconds, &error))
    {
        status (error, true);
        return false;
    }

    status (ko ("로드: ") + cueLabel (document.cues.getSelectedIndex(), *cue)
            + (startSeconds > 0.0 ? " @ " + juce::String (startSeconds, 2) + "s" : juce::String()));
    return true;
}

CueController::GoResult CueController::preview (bool audition)
{
    const auto* cue = document.cues.getSelected();

    if (cue == nullptr)
        return GoResult::nothingSelected;

    const int index = document.cues.getSelectedIndex();
    const Cue copy = *cue;
    const auto result = trigger (copy, audition);

    if (result == GoResult::started)
        status ((isAuditionRequested (audition) ? ko ("오디션 미리듣기: ") : ko ("미리듣기: ")) + cueLabel (index, copy));

    return result;
}

CueController::GoResult CueController::previewFrom (double regionSeconds)
{
    startOffsetForNextPlay = juce::jmax (0.0, regionSeconds);
    explicitStartForNextPlay = true;
    const auto result = preview (false);
    startOffsetForNextPlay = 0.0;
    explicitStartForNextPlay = false;
    return result;
}

bool CueController::togglePause()
{
    const auto id = resolveTarget (false);

    if (id.isNull())
        return false;

    const int index = document.cues.indexOf (id);
    const juce::String label = index >= 0 ? cueLabel (index, document.cues.get (index)) : juce::String();

    if (isPanicLatched())
    {
        status (ko ("전체 정지 진행 중: 재개하지 않음"));
        return false;
    }

    if (engine.isPaused (id))
    {
        engine.resume (id);
        status (ko ("재개: ") + label);
    }
    else
    {
        engine.pause (id);
        status (ko ("일시정지: ") + label);
    }

    return true;
}

bool CueController::resumeCue (const juce::Uuid& id)
{
    if (id.isNull())
        return false;

    if (isPanicLatched())
    {
        status (ko ("전체 정지 진행 중: 재개하지 않음"));
        return false;
    }

    if (! engine.isPaused (id))
        return false;

    engine.resume (id);
    return true;
}

void CueController::pauseCue (const juce::Uuid& id)
{
    if (! id.isNull())
        engine.pause (id);
}

bool CueController::fadeOutTarget()
{
    const auto id = resolveTarget (true);

    if (id.isNull())
        return false;

    // 페이드아웃 (F): over the project's fade-out time, or (0) the cue's own stop fade - and a cue without one fades over
    // the new-project default instead of stopping in the 5 ms de-click: a file from before 0.10.4 opens with 0 and a
    // stop fade is 0 until someone sets it, so F and the phone's 페이드아웃 cut such a cue at once (2026-10-30 report)
    const auto* cue = document.findCueAnywhere (id);
    const bool ownStopFade = document.settings.fadeOutSeconds <= 0.0 && cue != nullptr && cue->fadeOutMs > 0;
    const double seconds = ownStopFade ? 0.0
                         : document.settings.fadeOutSeconds > 0.0 ? document.settings.fadeOutSeconds
                         : WorkspaceSettings::defaultFadeOutSeconds;

    engine.fadeOutAndStop (id, ownStopFade ? cue->fadeOutMs : (int) std::lround (seconds * 1000.0));

    if (const int index = document.cues.indexOf (id); index >= 0)
        status (ko ("페이드아웃") + (seconds > 0.0 ? " (" + WorkspaceSettings::secondsText (seconds) + ko ("초)") : juce::String()) + ": " + cueLabel (index, document.cues.get (index)));

    return true;
}

void CueController::panicAll()
{
    const double now = clock();
    panicAll (now - lastPanicTime <= doubleEscSeconds);
    lastPanicTime = now;
}

void CueController::panicAll (bool hardStop)
{
    fadeRunner.stopAll();
    const double now = clock();
    cancelPending();
    clearDucks();   // everything goes out: nothing that starts after the panic is under a duck from before it
    playlists.clear();
    waits.clear();

    if (hardStop)
    {
        engine.stopAll();
        panicLatchUntil = now + 0.1;   // the 5 ms gate close, with margin: nothing starts on top of the stop
        status (ko ("전체 즉시 정지"));
    }
    else
    {
        const double seconds = document.settings.panicSeconds;
        engine.fadeOutAndStopAll ((int) std::lround (seconds * 1000.0));
        panicLatchUntil = now + seconds + 0.25;   // the fade, then the gate's 200 ms close: nothing starts until both are over
        status (ko ("전체 페이드 정지 (") + WorkspaceSettings::panicSecondsLabel (seconds) + ")");
    }

}

bool CueController::isPanicLatched() const
{
    return clock() < panicLatchUntil;
}

void CueController::hardStopAll()
{
    fadeRunner.stopAll();
    cancelPending();
    clearDucks();
    playlists.clear();
    waits.clear();
    engine.stopAll();
    panicLatchUntil = -1.0e9;   // a reset (new / open project), not a panic: the next start is welcome
    status (ko ("전체 즉시 정지"));
}

void CueController::stopCue (const juce::Uuid& cueId, bool fade)
{
    cancelPendingFor (cueId);   // its pre-wait / follow must not fire afterwards, nor the auto-continue starts behind its run
    waits.erase (cueId);
    playlists.erase (cueId);
    fadeRunner.stop (cueId);    // a fade cue

    for (const auto& f : fadeRunner.getRunning())   // fades aimed at this cue
        if (f.targetId == cueId)
            fadeRunner.stop (f.fadeId);

    const auto* cue = document.findCueAnywhere (cueId);

    if (cue != nullptr && cue->isGroup())
        stopGroup (cueId, fade ? -1 : 0);
    else if (fade && engine.isPlaying (cueId))
        engine.fadeOutAndStop (cueId);
    else
        engine.stop (cueId);
}

void CueController::resetSelected()
{
    if (const auto* cue = document.cues.getSelected())
    {
        stopCue (cue->id);
        played.erase (cue->id);
        status (ko ("리셋: ") + cueLabel (document.cues.getSelectedIndex(), *cue));
    }
}

void CueController::resetForNewProject()
{
    fadeRunner.resetSession();
    cancelPending();
    playlists.clear();
    randomUsed.clear();
    waits.clear();
    clearDucks();
    lastFireTimes.clear();
    wallClockFired.clear();
    played.clear();
    recorded.clear();
    recording = false;
    pendingGoto = {};
    gotoApplied = false;
    lastWallClockSecond = -1;   // the new project's clocks start from the current second: nothing from before it, nothing skipped
}

void CueController::resetAll()
{
    fadeRunner.stopAll();
    cancelPending();
    playlists.clear();
    randomUsed.clear();
    waits.clear();
    clearDucks();
    lastFireTimes.clear();
    played.clear();
    engine.stopAll();
    document.cues.setPlayheadIndex (document.cues.isEmpty() ? -1 : 0);
    status (ko ("전체 리셋"));
}

} // namespace gocue
