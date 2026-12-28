#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <utility>
#include <vector>
namespace OpenFmod::Studio {
namespace {
StealingMode busStealingMode(const Bus& bus) {
    if (bus.StealingMode < 0 || bus.StealingMode > static_cast<std::int32_t>(StealingMode::Furthest)) {
        throw FormatError("Invalid bus stealing mode");
    }
    return static_cast<StealingMode>(bus.StealingMode);
}
}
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

    std::vector<std::shared_ptr<EventInstance>> plannedVictims;
    const auto isPlanned = [&](const std::shared_ptr<EventInstance>& instance) {
        return std::find(plannedVictims.begin(), plannedVictims.end(), instance) != plannedVictims.end();
    };
    std::optional<float> preparedQuietestBase;
    const auto entryScore = [&](StealingMode mode, const Bank::Guid& stopBus) -> float {
        if (mode != StealingMode::Quietest) return state.StealPriority(mode);
        if (!preparedQuietestBase) preparedQuietestBase = state.EntryPriority(StealingMode::Quietest);
        if (stopBus == Bank::Guid{} || !state.Routing || *preparedQuietestBase == 0.f) return *preparedQuietestBase;
        return Buses.Audibility(state.Routing->Scope, false, stopBus);
    };
    const auto stealScore = [&](const EventInstance& instance, StealingMode mode, const Bank::Guid& stopBus) -> float {
        const float base = instance.state->StealPriority(mode);
        if (mode != StealingMode::Quietest || stopBus == Bank::Guid{} || base == 0.f || !instance.state->Routing) return base;
        return Buses.Audibility(instance.state->Routing->Scope, true, stopBus);
    };

    const auto validateLevel = [&](std::size_t limit, StealingMode mode, const Bank::Guid& stopBus, auto&& matches) -> bool {
        if (mode == StealingMode::Virtualize) return true;
        if (!limit) return false;
        std::size_t activeCount = 0;
        for (const auto& weakEntry : Events) {
            if (auto candidate = weakEntry.lock(); matches(candidate) && !isPlanned(candidate)) ++activeCount;
        }
        if (activeCount < limit) return true;
        if (mode == StealingMode::Reject) return false;
        const auto entryPriority = entryScore(mode, stopBus);
        while (activeCount >= limit) {
            // Evaluate only at capacity. Resolve equal scores (and the
            // Oldest mode) by launch order, without sorting live voices.
            std::shared_ptr<EventInstance> victim;
            float lowest{};
            for (const auto& weakEntry : Events) {
                if (auto candidate = weakEntry.lock(); matches(candidate) && !isPlanned(candidate)) {
                    const auto score = stealScore(*candidate, mode, stopBus);
                    if (!victim || score < lowest ||
                        (score == lowest && candidate->state->LaunchOrder < victim->state->LaunchOrder)) {
                        victim = std::move(candidate);
                        lowest = score;
                    }
                }
            }
            if (!victim) break;
            // Refuse an instance that would itself be the first to go. An
            // equal one still replaces the older.
            if (entryPriority < lowest) return false;
            plannedVictims.push_back(std::move(victim));
            --activeCount;
        }
        return true;
    };

    // Event-level limit first.
    if (!validateLevel(static_cast<std::size_t>(model.MaximumInstances), model.Stealing, {},
        [&](const std::shared_ptr<EventInstance>& instance) {
            // An instance that fades out holds no place any more.
            return instance && instance->IsPlaying() && instance->GetState() != PlaybackState::Stopping && instance->GetId() == model.Id;
        })) {
        return false;
    }

    // Limited ancestor Group Bus limits (innermost -> outermost), top-level events only.
    const bool topLevel = !state.Routing || !state.Routing->Parent;
    if (topLevel && model.InputBus != Bank::Guid{}) {
        const auto& chain = limitedGroupBuses(model.InputBus);
        for (const auto& busId : chain) {
            const auto& bus = Resources.Require<Bus>(busId);
            const auto mode = busStealingMode(bus);
            const auto limit = static_cast<std::size_t>(bus.MaximumInstances);
            if (!validateLevel(limit, mode, busId, [&](const std::shared_ptr<EventInstance>& instance) {
                if (!instance || !instance->IsPlaying() || instance->GetState() == PlaybackState::Stopping) return false;
                const auto& instState = *instance->state;
                if (instState.Routing && instState.Routing->Parent) return false;
                const auto& instInput = instState.Model->Definition.InputBus;
                if (instInput == Bank::Guid{}) return false;
                const auto& instChain = limitedGroupBuses(instInput);
                return std::find(instChain.begin(), instChain.end(), busId) != instChain.end();
            })) {
                return false;
            }
        }
    }

    if (launchSequence == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Event launch sequence overflow");
    for (auto& victim : plannedVictims) victim->Stop(false);
    state.LaunchOrder = ++launchSequence;
    lastStarts[model.Id] = tick;
    return true;
}
// Of an event or group bus that virtualizes, only the loudest instances are
// heard, the newest of equal ones. The others run on in silence. One that
// fades out keeps its place for as long as it is loud enough.
void RuntimeContext::Virtualize() {
    if (!crowded && crowdedLaunch == launchSequence && crowdedRevision == Resources.GetRevision()) return;
    crowded = false;
    crowdedLaunch = launchSequence;
    crowdedRevision = Resources.GetRevision();
    std::vector<std::shared_ptr<EventInstance>> playing;
    std::map<Bank::Guid, std::vector<std::shared_ptr<EventInstance>>> limitedEvents;
    std::map<Bank::Guid, std::vector<std::shared_ptr<EventInstance>>> limitedBuses;

    for (const auto& weakEntry : Events) {
        if (auto event = weakEntry.lock(); event && event->IsPlaying()) {
            const auto& state = *event->state;
            const auto& def = state.Model->Definition;
            if (def.Stealing == StealingMode::Virtualize) {
                limitedEvents[event->GetId()].push_back(event);
            }
            const bool topLevel = !state.Routing || !state.Routing->Parent;
            if (topLevel && def.InputBus != Bank::Guid{}) {
                for (const auto& busId : limitedGroupBuses(def.InputBus)) {
                    const auto& bus = Resources.Require<Bus>(busId);
                    if (busStealingMode(bus) == StealingMode::Virtualize) {
                        limitedBuses[busId].push_back(event);
                    }
                }
            }
            playing.push_back(std::move(event));
        }
    }

    std::set<const EventInstance*> virtualized;
    const auto markVirtual = [&](const std::vector<std::shared_ptr<EventInstance>>& instances,
                                 std::size_t places, const Bank::Guid& stopBus) {
        crowded = crowded || instances.size() > places;
        if (!places) {
            for (const auto& event : instances) virtualized.insert(event.get());
            return;
        }
        if (instances.size() <= places) return;
        std::vector<std::pair<float, std::uint64_t>> scores;
        scores.reserve(instances.size());
        for (const auto& event : instances) {
            const float base = event->state->StealPriority(StealingMode::Quietest);
            const float score = (stopBus != Bank::Guid{} && base != 0.f && event->state->Routing)
                ? Buses.Audibility(event->state->Routing->Scope, true, stopBus)
                : base;
            scores.emplace_back(score, event->state->LaunchOrder);
        }
        auto order = scores;
        std::sort(order.rbegin(), order.rend());
        const auto last = order[places - 1];
        for (std::size_t i = 0; i < instances.size(); ++i) {
            if (scores[i] < last) virtualized.insert(instances[i].get());
        }
    };

    for (const auto& entry : limitedEvents) {
        const auto places = static_cast<std::size_t>(entry.second.front()->state->Model->Definition.MaximumInstances);
        markVirtual(entry.second, places, {});
    }
    for (const auto& entry : limitedBuses) {
        const auto& bus = Resources.Require<Bus>(entry.first);
        const auto places = static_cast<std::size_t>(bus.MaximumInstances);
        markVirtual(entry.second, places, entry.first);
    }

    for (const auto& event : playing) {
        event->state->SetVirtual(virtualized.count(event.get()) != 0);
    }
}
}
