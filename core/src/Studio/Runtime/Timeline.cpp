#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Studio {
void EventState::Prepare(std::uint32_t ticks) {
    if (pausedAt || !Transport || !ticks || State == PlaybackState::Stopped) return;
    if (held()) {
        const auto wait = heldUntil - clockTick();
        if (wait >= ticks) return;
        ticks -= static_cast<std::uint32_t>(wait);
    }
    // Once the instruments are released the linear transport still drives
    // automation. Do not enter a new transition or schedule any more of them.
    const bool released = State == PlaybackState::Stopping && !fading;
    if (released && !Timeline->Transitions.empty()) return;
    // The master mixer's pitch includes both the event and its bus ancestors.
    // Carry fractional ticks across render blocks and changes of speed.
    if (Routing) timelineRate = Context->Buses.GetMixer(Model->Definition.MasterBus, Routing->Scope).GetPitch();
    const auto scaled = std::floor(elapsed + ticks * timelineRate) - std::floor(elapsed);
    if (scaled > std::numeric_limits<std::uint32_t>::max()) throw FormatError("Event timeline advance overflow");
    ticks = static_cast<std::uint32_t>(scaled);
    if (!ticks) return;
    const auto begin = localTick();
    spans.clear();
    auto tick = begin;
    Transport->Advance(ticks, Input().Parameters, [this] { return Context->Random(); }, [this, &tick, released](const auto& span) {
        spans.push_back({tick, span});
        if (!released) {
            Schedule->Process(span, scheduledActions);
            for (const auto& action : scheduledActions) actions.push_back({tick + action.Delay, action});
        }
        tick += span.Duration;
    });
    plannedPosition = Transport->GetPosition();
    plannedUntil = begin + ticks;
}
void EventState::Update() {
    applyHolds();
    if (pausedAt || State == PlaybackState::Stopped) return;
    const auto clock = clockTick();
    const auto delta = clock - updated;
    const auto waited = std::min(delta, heldUntil > updated ? heldUntil - updated : 0);
    heldElapsed += waited * timelineRate;
    elapsed += (delta - waited) * timelineRate;
    updated = clock;
    const auto now = localTick();
    // Seek speeds and snapshots still use elapsed unpaused real time.
    Parameters.Advance(static_cast<double>(delta) / 48000);
    const auto milliseconds = static_cast<double>(clock - started) / 48;
    if (now >= plannedUntil) Position = plannedPosition;
    else for (const auto& span : spans) if (span.Tick <= now && now < span.Tick + span.Value.Duration) {
        const TimelineCursor* cursor = &span.Value.Cursors[0];
        for (std::size_t index = 0; index < span.Value.Count; ++index) {
            if (span.Value.Cursors[index].Role == TimelineRole::Destination) cursor = &span.Value.Cursors[index];
        }
        Position = cursor->Position + (cursor->Advancing ? static_cast<std::uint32_t>(now - span.Tick) : 0);
        break;
    }
    if (jump && clock >= jump->Tick) return Seek(jump->Position);
    updateCursors(now);
    const auto input = Input();
    updateMix(input, mixMilliseconds());
    if (held()) {
        if (Snapshot) Snapshot->Update(input, milliseconds);
        if (State == PlaybackState::Stopping && mixFinished(mixMilliseconds())) Stop(true);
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
    if (Snapshot) Snapshot->Update(input, milliseconds);
    if (State != PlaybackState::Stopping) State = Transport && Transport->IsSustaining() ? PlaybackState::Sustaining : PlaybackState::Playing;
    const bool audioFinished = !audioPlaying;
    const bool mayFinish = (Model->Definition.Flags & 2) == 0 || ending;
    if (State != PlaybackState::Stopping && mayFinish && audioFinished && Position >= duration && State != PlaybackState::Sustaining) Stop(false);
    if (fading && mixFinished(mixMilliseconds()) && (!Snapshot || !Snapshot->IsPlaying())) {
        Stop(true);
        return;
    }
    if (State == PlaybackState::Stopping && audioFinished && mixFinished(mixMilliseconds()) && (!Snapshot || !Snapshot->IsPlaying())) State = PlaybackState::Stopped;
}
std::optional<std::uint64_t> EventState::NextBoundary() const {
    if (State == PlaybackState::Stopped) return {};
    std::optional<std::uint64_t> next;
    if (!holdChanges.empty()) next = holdChanges.front().Tick;
    const auto until = [&](std::uint64_t tick) { next = std::min(next.value_or(tick), tick); };
    if (pausedAt) return next;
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
    Context->Commands.push_back([context, event] { auto instance = context->Create(event); instance->Start(); });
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
