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
        const auto matches = [&](const auto& instance) { return instance && instance->IsPlaying() && instance->GetId() == model.Id; };
        std::size_t activeCount = 0;
        for (const auto& entry : Events) if (matches(entry.lock())) ++activeCount;
        while (activeCount >= model.MaximumInstances) {
            if (model.Stealing == StealingMode::Reject) return false;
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
            victim->Stop(true);
            --activeCount;
        }
    }
    if (launchSequence == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Event launch sequence overflow");
    state.LaunchOrder = ++launchSequence;
    lastStarts[model.Id] = tick;
    return true;
}
}
