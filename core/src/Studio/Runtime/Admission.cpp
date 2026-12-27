#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Studio {
// Smaller values are stolen first. Distance is independent of gain and
// remains meaningful outside the authored attenuation range.
float EventState::StealPriority(StealingMode mode) const {
    if (mode == StealingMode::Quietest) {
        if (pausedAt) return 0;
        return Routing ? Context->Buses.Audibility(Routing->Scope) : Gain;
    }
    if (mode == StealingMode::Furthest && Routing) {
        auto* source = Routing.get();
        while (source->Parent) source = source->Parent.get();
        return -source->ListenerDistance;
    }
    return 0;
}
// The new instance competes with the ones that play. Its level is that of its
// own faders, with the random volume it is about to use; its distance does not
// attenuate it yet. Keep the drawn mix, so that Start plays what was compared.
float EventState::EntryPriority(StealingMode mode) {
    if (mode != StealingMode::Quietest || !Routing) return StealPriority(mode);
    initializeMix();
    MixPrepared = true;
    Position = sampledPosition = 0;
    automationCursor = {};
    controllerOverrides.clear();
    ending = false;
    sampledBlock.reset();
    updateMix(Input(), 0);
    return Context->Buses.Audibility(Routing->Scope, false);
}
void EventState::applyVirtual() {
    if (!Routing) return;
    const bool silent = Virtual || parentVirtual;
    Context->Buses.SetMuted(Model->Definition.MasterBus, Virtual, Routing->Scope);
    Context->Buses.SetSilent(Routing->Scope, silent);
    for (const auto& entry : Context->Events) {
        if (auto instance = entry.lock()) {
            auto& child = instance->GetDetails();
            if (&child != this && child.Routing && child.Routing->Parent == Routing && child.parentVirtual != silent) {
                child.parentVirtual = silent;
                child.applyVirtual();
            }
        }
    }
}
void EventState::SetVirtual(bool value) {
    if (Virtual == value) return;
    Virtual = value;
    applyVirtual();
}
bool RuntimeContext::Admit(EventInstance& event) {
    auto& state = *event.state;
    if (!state.Available) throw FormatError("Event bank has been unloaded");
    const auto& model = state.Model->Definition;
    const auto cooldown = static_cast<double>(model.CooldownSeconds) * 48000;
    if (!std::isfinite(cooldown) || cooldown < 0 || cooldown >= static_cast<double>(std::numeric_limits<std::uint64_t>::max())) throw FormatError("Invalid event cooldown");
    const auto tick = Clock.GetTick();
    const auto previous = lastStarts.find(model.Id);
    if (previous != lastStarts.end() && tick - previous->second < static_cast<std::uint64_t>(cooldown)) return false;
    if (model.Stealing != StealingMode::Virtualize) {
        if (!model.MaximumInstances) return false;
        // An instance that fades out holds no place any more.
        const auto matches = [&](const auto& instance) {
            return instance && instance->IsPlaying() && instance->GetState() != PlaybackState::Stopping && instance->GetId() == model.Id;
        };
        std::size_t activeCount = 0;
        for (const auto& entry : Events) if (matches(entry.lock())) ++activeCount;
        if (activeCount >= model.MaximumInstances && model.Stealing == StealingMode::Reject) return false;
        const auto entry = activeCount >= model.MaximumInstances ? state.EntryPriority(model.Stealing) : 0.0f;
        while (activeCount >= model.MaximumInstances) {
            // Evaluate only at capacity. Resolve equal scores (and the
            // Oldest mode) by launch order, without sorting live voices.
            std::shared_ptr<EventInstance> victim;
            float lowest{};
            for (const auto& entry : Events) if (auto candidate = entry.lock(); matches(candidate)) {
                const auto score = candidate->state->StealPriority(model.Stealing);
                if (!victim || score < lowest ||
                    (score == lowest && candidate->state->LaunchOrder < victim->state->LaunchOrder)) {
                    victim = std::move(candidate);
                    lowest = score;
                }
            }
            if (!victim) break;
            // Refuse an instance that would itself be the first to go. An
            // equal one still replaces the older.
            if (entry < lowest) return false;
            victim->Stop(false);
            --activeCount;
        }
    }
    if (launchSequence == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Event launch sequence overflow");
    state.LaunchOrder = ++launchSequence;
    lastStarts[model.Id] = tick;
    return true;
}
// Of an event that virtualizes, only the loudest instances are heard, the
// newest of equal ones. The others run on in silence. One that fades out keeps
// its place for as long as it is loud enough.
void RuntimeContext::Virtualize() {
    std::map<Bank::Guid, std::vector<std::shared_ptr<EventInstance>>> limited;
    for (const auto& entry : Events) if (auto event = entry.lock(); event && event->IsPlaying()
        && event->state->Model->Definition.Stealing == StealingMode::Virtualize) limited[event->GetId()].push_back(std::move(event));
    for (auto& [id, instances] : limited) {
        const auto places = instances.front()->state->Model->Definition.MaximumInstances;
        if (!places) {
            for (const auto& event : instances) event->state->SetVirtual(true);
        } else if (instances.size() > places) {
            std::vector<std::pair<float, std::uint64_t>> order;
            for (const auto& event : instances) order.emplace_back(event->state->StealPriority(StealingMode::Quietest), event->state->LaunchOrder);
            std::sort(order.rbegin(), order.rend());
            const auto last = order[places - 1];
            for (const auto& event : instances)
                event->state->SetVirtual(std::pair{event->state->StealPriority(StealingMode::Quietest), event->state->LaunchOrder} < last);
        } else for (const auto& event : instances) event->state->SetVirtual(false);
        static_cast<void>(id);
    }
}
}
