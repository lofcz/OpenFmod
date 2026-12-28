#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Studio {
void EventState::plan() {
    if (planParameters.empty()) return;
    constexpr std::uint64_t ahead = 21120;
    const auto clock = clockTick();
    const auto block = static_cast<std::uint64_t>(Context->MixBlock) * 48000 / Context->SampleRate;
    if (!plans.empty() && clock < planTick + block) return;
    Plan next{plans.empty() ? 0 : block ? planHorizon : clock, {}};
    for (const auto& parameter : planParameters) next.Values.push_back(Parameters.GetValue(parameter));
    if (plans.empty() || !block) planTick = clock;
    else planTick += ((clock - planTick) / block) * block;
    planHorizon = planTick + ahead;
    if (plans.empty() || plans.back().Values != next.Values) plans.push_back(std::move(next));
}
void EventState::advance(std::uint64_t tick, std::uint32_t ticks, std::uint64_t clock, bool released) {
    auto now = static_cast<double>(clock);
    const auto parameter = [this](const Bank::Guid& id) {
        const auto found = std::find(planParameters.begin(), planParameters.end(), id);
        return found == planParameters.end() ? Parameters.GetValue(id) : plans.front().Values[found - planParameters.begin()];
    };
    while (ticks) {
        while (plans.size() > 1 && static_cast<double>(plans[1].From) <= now) plans.pop_front();
        auto count = ticks;
        if (plans.size() > 1) count = static_cast<std::uint32_t>(std::clamp(std::ceil((static_cast<double>(plans[1].From) - now) * timelineRate), 1.0, static_cast<double>(ticks)));
        Transport->Advance(count, parameter, [this] { return Context->Random(); }, [this, &tick, released](const auto& span) {
            spans.push_back({tick, span});
            plannedTransitioning = span.Sequence != nullptr && span.SequencePosition + span.Duration < span.Sequence->Duration;
            if (!released) {
                Schedule->Process(span, scheduledActions);
                for (const auto& action : scheduledActions) actions.push_back({tick + action.Delay, action});
            }
            tick += span.Duration;
        });
        ticks -= count;
        now += count / timelineRate;
    }
}
void EventState::Prepare(std::uint32_t ticks) {
    if (pausedAt || State == PlaybackState::Stopped) return;
    needsPrepare = false;
    // The master mixer's pitch includes both the event and its bus ancestors.
    // Carry fractional ticks across render blocks and changes of speed.
    if (Routing) timelineRate = Context->Buses.GetMixer(Model->Definition.MasterBus, Routing->Scope).GetPitch();
    if (!Transport || !ticks) return;
    plan();
    auto clock = clockTick();
    // Do not advance the transport past a scheduled pause or delayed seek
    // within this render chunk, so no unconsumed spans or actions leak past it.
    for (const auto& change : holdChanges) {
        if (!change.Value) continue;
        const auto nowGlobal = Context->Clock.GetTick();
        if (change.Tick <= nowGlobal) return;
        const auto limit = change.Tick - nowGlobal;
        if (limit < ticks) ticks = static_cast<std::uint32_t>(limit);
        break;
    }
    if (jump) {
        if (jump->Tick <= clock) return;
        const auto limit = jump->Tick - clock;
        if (limit < ticks) ticks = static_cast<std::uint32_t>(limit);
    }
    if (held()) {
        const auto wait = heldUntil - clock;
        if (wait >= ticks) return;
        ticks -= static_cast<std::uint32_t>(wait);
        clock = heldUntil;
    }
    // Once the instruments are released the linear transport still drives
    // automation. Do not enter a new transition or schedule any more of them.
    const bool released = State == PlaybackState::Stopping && !fading && !cutTick;
    if (released && !Timeline->Transitions.empty()) return;
    const auto scaled = std::floor(elapsed + ticks * timelineRate) - std::floor(elapsed);
    if (scaled > std::numeric_limits<std::uint32_t>::max()) throw FormatError("Event timeline advance overflow");
    const auto begin = localTick();
    // collectMarkers does not advance markerTick on timelines without named
    // markers. Such events only need the current and future transport spans.
    const auto retainFrom = orderedMarkers.empty() ? begin : std::min(begin, markerTick);
    spans.erase(std::remove_if(spans.begin(), spans.end(),
        [retainFrom](const Span& span) { return span.Tick + span.Value.Duration <= retainFrom; }), spans.end());
    const auto target = begin + static_cast<std::uint64_t>(scaled);
    const auto startTick = std::max(begin, plannedUntil);
    if (target <= startTick) return;
    const auto advanceTicks = static_cast<std::uint32_t>(target - startTick);
    const auto already = startTick - begin;
    const auto advanceClock = clock + static_cast<std::uint64_t>(std::floor(static_cast<double>(already) / timelineRate));
    advance(startTick, advanceTicks, advanceClock, released);
    plannedPosition = Transport->GetPosition();
    plannedUntil = target;
}
bool EventState::TryRest(std::uint64_t until) {
    // What moves by itself, or moves others, keeps to the fine steps.
    if (!Routing || Snapshot || nested || nests || needsPrepare || pausedAt || cutTick || jump || !holdChanges.empty()
        || held() || (State != PlaybackState::Playing && State != PlaybackState::Sustaining)
        || Context->Buses.CountVoices(Routing->Scope).Audible) return false;
    const auto now = Context->Clock.GetTick();
    Prepare(static_cast<std::uint32_t>(until - now));
    if (const auto next = NextBoundary()) until = std::min(until, *next);
    if (const auto end = Context->Buses.FramesUntilNextEnd(Routing->Scope))
        until = std::min(until, now + *end * 48000 / Context->SampleRate);
    restUntil = until;
    return true;
}
void EventState::collectMarkers(std::uint64_t now) {
    if (orderedMarkers.empty() || now <= markerTick) return;
    const auto& markers = Timeline->Definition.Markers;
    for (const auto& span : spans) {
        const auto spanStart = span.Tick;
        const auto spanEnd = span.Tick + span.Value.Duration;
        if (spanEnd <= markerTick) continue;
        if (spanStart >= now) break;
        const auto segStart = std::max(spanStart, markerTick);
        const auto segEnd = std::min(spanEnd, now);
        if (segEnd <= segStart) continue;
        const auto offsetStart = segStart - spanStart;
        const auto offsetEnd = segEnd - spanStart;
        for (std::size_t i = 0; i < span.Value.Count; ++i) {
            const auto& cursor = span.Value.Cursors[i];
            if (!cursor.Advancing) continue;
            if (cursor.Role != TimelineRole::Main && cursor.Role != TimelineRole::Destination) continue;
            const auto posStart = static_cast<std::uint64_t>(cursor.Position) + offsetStart;
            const auto posEnd = static_cast<std::uint64_t>(cursor.Position) + offsetEnd;
            auto it = std::lower_bound(orderedMarkers.begin(), orderedMarkers.end(), posStart,
                [&](std::size_t idx, std::uint64_t value) { return markers[idx].Position < value; });
            for (; it != orderedMarkers.end() && static_cast<std::uint64_t>(markers[*it].Position) < posEnd; ++it) {
                if (reachedMarkers.size() >= maxQueuedMarkers) reachedMarkers.pop_front();
                reachedMarkers.push_back(*it);
            }
        }
    }
    markerTick = now;
}
std::vector<TimelineMarkerEvent> EventState::ConsumeMarkers() {
    std::vector<TimelineMarkerEvent> result;
    if (reachedMarkers.empty() || !Timeline) return result;
    result.reserve(reachedMarkers.size());
    const auto& markers = Timeline->Definition.Markers;
    while (!reachedMarkers.empty()) {
        const auto& marker = markers[reachedMarkers.front()];
        result.push_back({marker.Name, marker.Position});
        reachedMarkers.pop_front();
    }
    return result;
}
void EventState::Update() {
    const bool wasPaused = pausedAt.has_value();
    if (wasPaused) applyHolds();
    if (pausedAt || State == PlaybackState::Stopped) return;
    if (cutTick && *cutTick <= clockTick()) return Stop(true);
    if (wasPaused && Transport && needsPrepare) return;
    const auto clock = clockTick();
    const auto delta = clock - updated;
    const auto waited = std::min(delta, heldUntil > updated ? heldUntil - updated : 0);
    heldElapsed += waited * timelineRate;
    elapsed += (delta - waited) * timelineRate;
    updated = clock;
    const auto now = localTick();
    // Seek speeds and snapshots still use elapsed unpaused real time.
    Parameters.Advance(static_cast<double>(delta) / 48000);
    bool transitioning = false;
    if (now >= plannedUntil) {
        Position = plannedPosition;
        transitioning = plannedTransitioning;
    } else {
        for (const auto& span : spans) {
            if (span.Tick > now) break;
            const auto step = static_cast<std::uint32_t>(std::min<std::uint64_t>(now - span.Tick, span.Value.Duration));
            const TimelineCursor* cursor = nullptr;
            for (std::size_t index = 0; index < span.Value.Count; ++index) {
                const auto& candidate = span.Value.Cursors[index];
                if (candidate.Role == TimelineRole::Destination) { cursor = &candidate; break; }
                if (candidate.Role != TimelineRole::Transition && !cursor) cursor = &candidate;
            }
            if (cursor) Position = cursor->Position + (cursor->Advancing ? step : 0);
            if (now < span.Tick + span.Value.Duration) {
                transitioning = span.Value.Sequence != nullptr;
                break;
            }
        }
    }
    if (Timeline) Parameters.SetTempo(TempoAt(Timeline->Definition.Tempo, Position), Position);
    collectMarkers(now);
    const bool prepared = !needsPrepare;
    applyHolds();
    if (pausedAt || State == PlaybackState::Stopped) return;
    // A pause can end at the tick at which it begins. The transport was laid
    // down only that far, so whether the event goes on is not known yet.
    if (prepared && needsPrepare && Transport) return;
    if (jump && clock >= jump->Tick) return Seek(jump->Position);
    updateCursors(now);
    sampleBlock();
    const auto input = Input();
    const auto mixed = sampledMixMilliseconds;
    updateMix(input, mixed);
    if (held()) {
        if (Snapshot) Snapshot->Update(input, sampledSnapshotMilliseconds);
        if (State == PlaybackState::Stopping && !cutTick && mixFinished(mixed) && (!Snapshot || !Snapshot->IsPlaying())) Stop(true);
        return;
    }
    auto audioPlaying = Instruments->Update(input, now);
    while (!actions.empty() && actions.front().Tick <= now) {
        const auto action = actions.front().Value;
        actions.pop_front();
        if (action.Continues) Instruments->Continue(*action.Continues, action.Trigger);
        else if (action.Activate) Instruments->Activate(action.Trigger, action.Instrument, action.Offset, input, now);
        else Instruments->Deactivate(action.Trigger, now);
        audioPlaying = Instruments->Update(input, now);
    }
    if (Snapshot) Snapshot->Update(input, sampledSnapshotMilliseconds);
    if (State != PlaybackState::Stopping) State = Transport && Transport->IsSustaining() ? PlaybackState::Sustaining : PlaybackState::Playing;
    const bool audioFinished = !audioPlaying;
    const bool mayFinish = (Model->Definition.Flags & 2) == 0 || ending;
    if (State != PlaybackState::Stopping && mayFinish && audioFinished && !transitioning && Position >= duration && State != PlaybackState::Sustaining) Stop(false);
    if (fading && mixFinished(mixed) && (!Snapshot || !Snapshot->IsPlaying())) {
        Stop(true);
        return;
    }
    // A clip may still begin before the cut; nothing does after the end.
    if (State == PlaybackState::Stopping && (!cutTick || Position >= duration) && audioFinished && mixFinished(mixed) && (!Snapshot || !Snapshot->IsPlaying())) {
        State = PlaybackState::Stopped;
        Virtual = false;
        parentVirtual = false;
        applyVirtual();
    }
}
std::optional<std::uint64_t> EventState::NextBoundary() const {
    if (State == PlaybackState::Stopped) return {};
    std::optional<std::uint64_t> next;
    if (!holdChanges.empty() && !busFrozen) next = holdChanges.front().Tick;
    const auto until = [&](std::uint64_t tick) { next = std::min(next.value_or(tick), tick); };
    if (pausedAt) return next;
    if (cutTick) until(Context->Clock.GetTick() + *cutTick - clockTick());
    if (held()) {
        until(Context->Clock.GetTick() + heldUntil - clockTick());
        return next;
    }
    auto result = Instruments->NextStart();
    if (!actions.empty() && (!result || actions.front().Tick < *result)) result = actions.front().Tick;
    // Instrument and timeline action times are local to this event. The
    // scheduler compares boundaries from all events on the global clock.
    if (jump) until(Context->Clock.GetTick() + jump->Tick - clockTick());
    if (!result) return next;
    if (*result <= localTick()) return Context->Clock.GetTick();
    const auto wait = std::ceil((static_cast<double>(*result - started) - elapsed) / timelineRate);
    if (wait >= static_cast<double>(std::numeric_limits<std::uint64_t>::max() - Context->Clock.GetTick())) return next;
    until(Context->Clock.GetTick() + static_cast<std::uint64_t>(wait));
    return next;
}
void EventState::StartEvent(const Bank::Guid& event) {
    auto context = Context;
    Context->Commands.push_back([context, event] {
        try {
            auto instance = context->Create(event);
            instance->Start();
        } catch (const FormatError& error) {
            if (!context->EventError) throw;
            context->EventError(event, error.what());
        }
    });
}
void EventState::StopEvents(const Bank::Guid& event, bool immediate) {
    auto context = Context;
    Context->Commands.push_back([context, event, immediate] {
        for (const auto& entry : context->Events) if (auto instance = entry.lock(); instance && instance->GetId() == event) instance->Stop(immediate);
    });
}
float EventState::GetParameter(const Bank::Guid& parameter) const {
    return GetParameterModel(parameter).Flags & 1 ? Context->Globals.GetValue(parameter) : Parameters.GetValue(parameter);
}
const Parameter& EventState::GetParameterModel(const Bank::Guid& parameter) const { return Context->Resources.Require<Parameter>(parameter); }
void EventState::SetParameter(const Bank::Guid& parameter, float value) {
    if (GetParameterModel(parameter).Flags & 1) Context->Globals.SetValue(parameter, value);
    else Parameters.SetValue(parameter, value);
}
}
