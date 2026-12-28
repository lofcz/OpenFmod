#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
namespace OpenFmod::Studio {
EventRouting::EventRouting(BusGraph& graph, const Event& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile)
    : Graph(graph), Parent(std::move(parent)), Scope(graph.CreateScope(event, Parent ? Parent->Scope : 0, input, profile)) {}
EventRouting::~EventRouting() {
    try {
        Graph.RemoveScope(Scope);
    } catch (...) {
    }
}
EventState::EventState(std::shared_ptr<RuntimeContext> context, const Bank::Guid& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile)
    : Context(std::move(context)), Model(Context->Resources.Retain<PropertyModel<Event>>(event)),
      Parameters(Context->Resources, Model->Definition, Context->Globals, [this] { return Context->Random(); }), Bindings(Context->GetAutomationBindings(Model->Definition)),
      Playlists(Context->Resources, Context->Playlists) {
    BankId = Context->Resources.GetOwner<PropertyModel<Event>>(event)->Id;
    const auto& definition = Model->Definition;
    MaximumDistance = definition.MaximumDistance;
    nested = parent || input;
    if (definition.MasterBus != Bank::Guid{}) {
        using Clock = std::chrono::steady_clock;
        const auto started = profile ? Clock::now() : Clock::time_point{};
        Routing = std::make_shared<EventRouting>(Context->Buses, definition, std::move(parent), input, profile);
        if (profile) profile->RoutingMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started).count();
    }
    if (definition.Timeline != Bank::Guid{}) {
        Timeline = Context->Resources.Retain<TimelineResource>(definition.Timeline);
        duration = Context->GetTimelineDuration(definition.Timeline, *Timeline);
        const auto& markers = Timeline->Definition.Markers;
        for (std::size_t i = 0; i < markers.size(); ++i) {
            if (!markers[i].Name.empty()) orderedMarkers.push_back(i);
        }
        std::stable_sort(orderedMarkers.begin(), orderedMarkers.end(),
            [&](std::size_t a, std::size_t b) { return markers[a].Position < markers[b].Position; });
    }
    Oneshot = Context->IsOneshot(event);
    Factory = std::make_unique<InstrumentFactory>(Context->Resources, Context->Sources, *Bindings, Playlists,
        [this] { return Context->Random(); }, Context->SampleRate,
        [this](const auto& bus) -> Audio::Mixer& {
            if (!Routing) throw FormatError("Audio instrument belongs to an event without a master bus");
            return Context->Buses.GetMixer(bus, Routing->Scope);
        },
        [this](const auto& child, const auto& bus, const Instrument& instrument) {
            auto instance = Context->Create(child, Routing, bus);
            instance->GetDetails().Parameters.Inherit(Parameters, instrument);
            instance->GetDetails().blockOrigin = blockOrigin;
            nests = true;
            return instance;
        }, *this,
        [this](const auto& name) {
            if (Programmer) return Programmer(name);
            if (!Context->Programmer) throw FormatError("Programmer sound provider is missing");
            return Context->Programmer(name);
        });
}
AutomationInput EventState::Input() const {
    const auto now = localTick();
    const double lag = sampledBlock && now > sampledLocalTick ? static_cast<double>(now - sampledLocalTick) / 48 : 0.0;
    return {sampledPosition, [this](const auto& id) { return Parameters.GetValue(id); }, {},
        [this](const auto& id) { return controllerBlend(id, automationCursor); }, ending,
        Timeline ? TempoAt(Timeline->Definition.Tempo, Position) : 120.f, lag,
        automationCursor.Sequence || !controllerOverrides.empty() ? 0 : ParameterState::Revision()};
}
void EventState::Start(const SoundStart& position) {
    reachedMarkers.clear();
    // One that is paused waits its delay when it goes on, not before that too.
    if (holding) start(position, true, false, 0);
    else start(position, false, false);
}
void EventState::start(const SoundStart& position, bool startHolding, bool startBusFrozen, std::optional<std::uint64_t> delayOverride, bool continuing) {
    if (!Available) throw FormatError("Event bank has been unloaded");
    if (!std::isfinite(position.OffsetPercent) || position.OffsetPercent < 0 || position.OffsetPercent > 100 || position.Repeats < -1) throw FormatError("Invalid event start position");
    const bool releasing = continuing && State == PlaybackState::Stopping;
    mixOrigin = continuing ? mixMilliseconds() : 0;
    snapshotOrigin = continuing ? snapshotOrigin + static_cast<double>(clockTick() - started) / 48 : 0;
    auto snapshot = continuing ? std::move(Snapshot) : nullptr;
    Stop(true);
    holding = false;
    actions.clear();
    spans.clear();
    cursors.clear();
    automationCursor = {};
    controllerOverrides.clear();
    ending = false;
    fading = releasing;
    jump.reset();
    cutTick.reset();
    plans.clear();
    pausedTicks = 0;
    started = updated = clockTick();
    markerTick = started;
    timelineRate = 1;
    elapsed = heldElapsed = 0;
    heldUntil = started + delayOverride.value_or(nested ? 0 : Context->GetStartDelay(Model->Definition.Id));
    plannedUntil = started;
    plannedTransitioning = false;
    needsPrepare = true;
    const auto offset = static_cast<double>(position.OffsetTicks) + static_cast<double>(duration) * position.OffsetPercent / 100;
    if (offset > std::numeric_limits<std::uint32_t>::max()) throw FormatError("Event timeline offset overflow");
    Position = plannedPosition = sampledPosition = static_cast<std::uint32_t>(offset);
    if (!nested) blockOrigin = Context->Clock.GetTick();
    sampledBlock.reset();
    if (!continuing) sampledMixMilliseconds = sampledSnapshotMilliseconds = 0;
    sampledLocalTick = started;
    sampledCursors.clear();
    if (Timeline) {
        Transport = std::make_unique<TimelineTransport>(*Timeline);
        Transport->Seek(Position);
        Schedule = std::make_unique<TimelineSchedule>(*Timeline);
        planParameters.clear();
        for (const auto& transition : Timeline->Transitions) transition.Trigger.Collect(planParameters);
        for (const auto& sustain : Timeline->Definition.SustainPoints) sustain.Trigger.Collect(planParameters);
    }
    Instruments = std::make_unique<EventInstruments>(Context->Resources, *Bindings, *Factory, [this] { return Context->Random(); },
        [this](auto tick, auto mode, auto interval) {
            if (!mode) return tick;
            if (!Timeline) throw FormatError("Instrument quantization requires an event timeline");
            const auto now = localTick();
            if (tick < now) throw FormatError("Quantized event time is in the past");
            const auto target = static_cast<std::uint64_t>(Position) + tick - now;
            return tick + TempoGrid(Timeline->Definition.Tempo).Quantize(target, static_cast<QuantizationMode>(mode), interval) - target;
        }, [this](const auto& trigger, const auto& instrument) { return instrumentFrame(trigger, instrument); });
    if (continuing) Snapshot = std::move(snapshot);
    else if (Model->Definition.Snapshot != Bank::Guid{}) {
        Snapshot = std::make_unique<SnapshotInstance>(Context->Resources, Model->Definition.Snapshot, *Bindings, [this] { return Context->Random(); });
        Snapshot->SetIntensity(Intensity);
    }
    if (!continuing && !MixPrepared) initializeMix();
    MixPrepared = false;
    State = releasing ? PlaybackState::Stopping : PlaybackState::Playing;
    bool parentPaused = false;
    bool parentSilent = false;
    if (Routing && Routing->Parent) {
        for (const auto& entry : Context->Events) {
            if (auto instance = entry.lock(); instance && instance->GetDetails().Routing == Routing->Parent) {
                const auto& parent = instance->GetDetails();
                parentPaused = parent.pausedAt.has_value();
                parentSilent = parent.Virtual || parent.parentVirtual;
                break;
            }
        }
    }
    if (startHolding) {
        holding = heldFrozen = true;
        heldPosition = Position;
    }
    busFrozen = startBusFrozen;
    busFrozenAt = Context->Clock.GetTick();
    parentFrozen = parentPaused;
    freeze();
    Virtual = false;
    parentVirtual = parentSilent;
    applyVirtual();
    std::size_t index = 0;
    std::set<Bank::Guid> seen;
    for (const auto& instrument : Model->Definition.Instruments) {
        seen.insert(instrument);
        Instruments->Activate({0, index++, false}, instrument, 0, Input(), started);
    }
    if (Timeline) {
        for (const auto& item : Timeline->Definition.Triggered) seen.insert(item.Instrument);
        for (const auto& item : Timeline->Definition.TimeLocked) seen.insert(item.Instrument);
        for (const auto& transition : Timeline->Transitions) {
            if (!transition.Sequence) continue;
            for (const auto& item : transition.Sequence->Triggered) seen.insert(item.Instrument);
            for (const auto& item : transition.Sequence->TimeLocked) seen.insert(item.Instrument);
        }
    }
    for (const auto& layoutId : Model->Definition.ParameterLayouts) {
        for (const auto& instrument : Context->Resources.Require<ParameterLayout>(layoutId).Instruments) {
            if (seen.insert(instrument).second) Instruments->Activate({0, index++, false}, instrument, 0, Input(), started);
        }
    }
    Update();
}
void EventState::Seek(std::uint32_t ticks) {
    Wake();
    // An event that fades out goes on doing so from the new position. Without
    // such a fade its instruments have ended and there is nothing to move.
    if (State == PlaybackState::Stopping && !fading) return;
    SoundStart position;
    position.OffsetTicks = ticks;
    const auto delay = nested ? 0 : Context->GetStartDelay(Model->Definition.Id);
    if (holding) {
        // It moves at once and waits once more when it goes on.
        const bool frozen = busFrozen;
        start(position, true, frozen, delay, true);
        return;
    }
    const auto due = jump && jump->Tick <= clockTick();
    if (delay && !due && !held()) {
        jump = Jump{clockTick() + delay, ticks};
        return;
    }
    const bool frozen = busFrozen;
    const auto wait = held() ? heldUntil - clockTick() : 0;
    start(position, false, frozen, wait, true);
}
void EventState::SetPaused(bool value) {
    if (State == PlaybackState::Stopped || busFrozen == value) return;
    if (value) busFrozenAt = Context->Clock.GetTick();
    else for (auto& change : holdChanges) change.Tick += Context->Clock.GetTick() - busFrozenAt;
    busFrozen = value;
    if (!value) applyHolds();
    freeze();
}
void EventState::Hold(bool value) {
    Wake();
    if (holding == value) return;
    holding = value;
    if (State == PlaybackState::Stopped) return;
    heldPosition = Position;
    holdChanges.push_back({holdClock() + (nested ? 0 : Context->GetStartDelay(Model->Definition.Id)), value});
    applyHolds();
}
std::uint64_t EventState::holdClock() const { return busFrozen ? busFrozenAt : Context->Clock.GetTick(); }
void EventState::applyHolds() {
    if (busFrozen) return;
    while (!holdChanges.empty() && holdChanges.front().Tick <= Context->Clock.GetTick()) {
        heldFrozen = holdChanges.front().Value;
        holdChanges.pop_front();
        freeze();
    }
}
void EventState::freeze() {
    Wake();
    const bool value = busFrozen || heldFrozen || parentFrozen;
    if (pausedAt.has_value() == value) return;
    if (value) pausedAt = Context->Clock.GetTick();
    else {
        pausedTicks += Context->Clock.GetTick() - *pausedAt;
        pausedAt.reset();
        needsPrepare = true;
    }
    if (Routing) {
        Context->Buses.SetPaused(Routing->Scope, value);
        for (const auto& entry : Context->Events) {
            if (auto instance = entry.lock()) {
                auto& child = instance->GetDetails();
                if (&child != this && child.Routing && child.Routing->Parent == Routing) {
                    child.parentFrozen = value;
                    if (child.State != PlaybackState::Stopped) child.freeze();
                }
            }
        }
    }
}
void EventState::Stop(bool immediate) {
    if (State == PlaybackState::Stopped || (!immediate && State == PlaybackState::Stopping)) return;
    Wake();
    const auto resume = [this] {
        holdChanges.clear();
        heldFrozen = busFrozen = parentFrozen = false;
        freeze();
    };
    if (immediate) resume();
    const auto tick = clockTick();
    if (!immediate) for (auto& effect : EffectProperties) effect->Release(mixMilliseconds());
    if (!immediate && EventProperties) EventProperties->Release(mixMilliseconds());
    if (!immediate) Parameters.Release();
    if (!immediate) for (auto& entry : mix) entry.second->Release(mixMilliseconds());
    if (Snapshot) Snapshot->Stop(immediate, snapshotOrigin + static_cast<double>(tick - started) / 48);
    // While the event's own levels fade, its timeline and instruments go on,
    // new ones included. Without such a fade the event ends with the next mix
    // block, whatever the envelopes of its instruments; only its snapshot may
    // still fade.
    fading = !immediate && !mixFinished(mixMilliseconds());
    cutTick.reset();
    if (!fading) jump.reset();
    if (!immediate && !fading && (!Snapshot || !Snapshot->IsPlaying())) {
        const auto wait = nested || Context->MixBlock < 64 ? 0 : Context->MixBlock - 64;
        const auto ticks = static_cast<std::uint64_t>(wait) * 48000 / Context->SampleRate;
        if (ticks || (pausedAt && !nested)) {
            cutTick = tick + ticks;
            State = PlaybackState::Stopping;
            return;
        }
        // A nested event ends at once. A new instance may take its place after
        // its update of this moment, and no later one would come to end it.
        immediate = true;
    }
    if (!fading) {
        Instruments->Stop(immediate, localTick());
        actions.clear();
    }
    State = immediate ? PlaybackState::Stopped : PlaybackState::Stopping;
    if (immediate) {
        resume();
        Virtual = false;
        parentVirtual = false;
        applyVirtual();
        Instruments.reset();
        Snapshot.reset();
    }
}
void EventState::End(bool cutOff) {
    if (cutOff) Stop(false);
    else {
        ending = true;
        if (Transport) {
            Transport->SetStopping(true);
            if (Transport->IsSustaining()) Transport->KeyOff();
        }
    }
}
}
