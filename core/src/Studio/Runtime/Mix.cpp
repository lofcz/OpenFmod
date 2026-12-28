#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
namespace OpenFmod::Studio {
void EventState::initializeMix() {
    mix.clear();
    if (!Model->Properties.empty()) {
        std::map<std::uint32_t, float> base{{31, Model->Definition.MaximumDistance}};
        EventProperties = std::make_unique<PropertySet>(Context->Resources, std::move(base),
            Model->Properties, *Bindings, [this] { return Context->Random(); });
    }
    if (!Routing) return;
    EffectProperties = Context->Buses.BindEffects(Routing->Scope, Bindings, [this] { return Context->Random(); });
    auto buses = Model->Definition.Groups;
    buses.push_back(Model->Definition.MasterBus);
    for (const auto& id : buses) {
        const auto& bus = Context->Resources.Require<Bus>(id);
        for (const auto* chain : {&bus.PreEffects, &bus.PostEffects}) for (const auto& effect : *chain) {
            if (!Context->Resources.Contains<Send>(effect.Id)) continue;
            const auto& send = Context->Resources.Require<Send>(effect.Id);
            if (send.Properties.empty()) continue;
            std::map<std::uint32_t, float> base{{0, send.GainDecibels}};
            mix.emplace(std::make_pair(id, effect.Id), std::make_unique<PropertySet>(
                Context->Resources, std::move(base), send.Properties, *Bindings, [this] { return Context->Random(); }));
        }
        if (bus.Properties.empty()) continue;
        std::map<std::uint32_t, float> base{{0, bus.Levels.VolumeDecibels}, {1, bus.Levels.PitchSemitones}};
        mix.emplace(std::make_pair(id, Bank::Guid{}), std::make_unique<PropertySet>(Context->Resources, std::move(base), bus.Properties, *Bindings, [this] { return Context->Random(); }));
    }
}
std::uint64_t EventState::blockLag() const {
    const auto block = static_cast<std::uint64_t>(Context->MixBlock) * 48000 / Context->SampleRate;
    const auto now = Context->Clock.GetTick();
    return block && now > blockOrigin ? (now - blockOrigin) % block : 0;
}
void EventState::sampleBlock() {
    const auto lag = blockLag();
    const auto begin = Context->Clock.GetTick() - lag;
    if (sampledBlock != begin) {
        sampledBlock = begin;
        sampledPosition = Position;
        const auto nowMix = mixMilliseconds();
        const auto blockMix = std::max(0.0, nowMix - static_cast<double>(lag) * timelineRate / 48);
        sampledMixMilliseconds = std::max(sampledMixMilliseconds, blockMix);
        const auto elapsedTicks = clockTick() - started;
        const auto blockSnap = snapshotOrigin + static_cast<double>(elapsedTicks > lag ? elapsedTicks - lag : 0) / 48;
        sampledSnapshotMilliseconds = std::max(sampledSnapshotMilliseconds, blockSnap);
        sampledLocalTick = localTick();
        sampledCursors.clear();
    }
    // A pass that begins within the block stands where it was first seen.
    for (const auto& [generation, cursor] : cursors) sampledCursors.emplace(generation, cursor.Position);
}
void EventState::updateMix(const AutomationInput& input, double milliseconds) {
    if (EventProperties) {
        const bool changed = EventProperties->UpdateChanged(input, milliseconds);
        MaximumDistance = EventProperties->Get(31);
        if (Routing && (changed || milliseconds == 0.)) {
            for (const auto& panner : Context->Buses.GetPanners(Routing->Scope)) {
                panner->SetEventMaximumDistance(MaximumDistance);
            }
        }
    }
    for (auto& effect : EffectProperties) effect->Update(input, milliseconds);
    for (auto& [id, properties] : mix) {
        // Start always evaluates at zero, including retained instance
        // restarts. Keep evaluating envelopes and modulation at every
        // boundary, but only resubmit changes to this private scope.
        if (!properties->UpdateChanged(input, milliseconds) && milliseconds != 0.) continue;
        if (id.second == Bank::Guid{})
            Context->Buses.SetLevels(id.first, properties->Get(0), properties->Get(1), Routing->Scope);
        else Context->Buses.SetSendLevel(id.first, id.second, properties->Get(0), Routing->Scope);
    }
}
bool EventState::mixFinished(double milliseconds) const {
    if (EventProperties && !EventProperties->IsFinished(milliseconds)) return false;
    for (const auto& effect : EffectProperties) if (!effect->IsFinished(milliseconds)) return false;
    return std::all_of(mix.begin(), mix.end(), [milliseconds](const auto& entry) { return entry.second->IsFinished(milliseconds); });
}
}
