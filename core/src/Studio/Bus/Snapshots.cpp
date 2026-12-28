#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Levels.hpp"
#include <cmath>
namespace OpenFmod::Studio {
float BusGraph::snapshotProperty(const Bank::Guid& target, std::uint32_t id, float base, const std::map<std::uint32_t, Property>& properties, AutomationType type) const {
    const auto property = properties.find(id);
    const Mapping* mapping = nullptr;
    if (property != properties.end()) {
        type = static_cast<AutomationType>(property->second.ValueType);
        if (property->second.MappingId != Bank::Guid{}) mapping = &library.Require<Mapping>(property->second.MappingId);
    }
    return snapshots.Resolve(target, id, base, type, mapping);
}
void BusGraph::applySnapshots(Node& node) {
    // Applying one bus must not invalidate every other bus. On failure
    // leave the global retry flag set, including after a partial pass.
    const bool refresh = effectsDirty;
    effectsDirty = true;
    const auto levels = baseLevels(*node.Model, node.AnimatedLevels);
    node.BaseGain = VolumeGain(levels.VolumeDecibels);
    node.BasePitch = PitchRatio(levels.PitchSemitones);
    graph.SetGain(node.AudioId, node.Gain());
    graph.SetPitch(node.AudioId, node.BasePitch * node.UserPitch);
    for (const auto& entry : node.EffectModels) {
        const auto& id = entry.first;
        const auto& effect = entry.second;
        snapshots.ValidateTarget(id, [&](auto property) {
            return property >= 1000 && property - 1000 < effect->Parameters.size()
                && std::holds_alternative<float>(effect->Parameters[property - 1000]);
        });
        for (std::size_t i = 0; i < effect->Parameters.size(); ++i) {
            const auto base = std::get_if<float>(&effect->Parameters[i]);
            if (!base) continue;
            const auto property = static_cast<std::uint32_t>(1000 + i);
            const auto animated = node.EffectProperties.find(id);
            const auto value = snapshotProperty(id, property, animated == node.EffectProperties.end() ? *base : animated->second->Get(property), effect->Properties, AutomationType::Normal);
            auto& processor = *node.Effects.at(id);
            processor.SetParameter(i, value, processor.AutomationRamp());
        }
    }
    for (const auto& [id, send] : node.Sends) {
        snapshots.ValidateTarget(id, [](auto property) { return property == 0; });
        const auto value = snapshotProperty(id, 0, send.Level, send.Model->Properties, AutomationType::Volume);
        send.Branch->Gain = send.Model->Bypassed ? 0 : VolumeGain(value);
    }
    for (const auto& [id, sidechain] : node.Sidechains) {
        snapshots.ValidateTarget(id, [](auto property) { return property == 0; });
        const auto value = snapshotProperty(id, 0, sidechain->GainDecibels, sidechain->Properties, AutomationType::Volume);
        node.Taps.at(id)->SetGain(VolumeGain(value));
    }
    effectsDirty = refresh;
}
void BusGraph::SetSendLevel(const Bank::Guid& bus, const Bank::Guid& send, float decibels, std::uint64_t scope) {
    if (!std::isfinite(decibels)) throw FormatError("Invalid animated send level");
    auto& node = nodes.at(key(bus, scope));
    auto& branch = node.Sends.at(send);
    if (branch.Level == decibels) return;
    branch.Level = decibels;
    applySnapshots(node);
}
void BusGraph::SetLevels(const Bank::Guid& bus, float decibels, float semitones, std::uint64_t scope) {
    if (!std::isfinite(decibels) || !std::isfinite(semitones)) throw FormatError("Invalid animated bus levels");
    Resolve(bus, scope);
    auto& node = nodes.at(key(bus, scope));
    if (node.AnimatedLevels && node.AnimatedLevels->VolumeDecibels == decibels && node.AnimatedLevels->PitchSemitones == semitones) return;
    node.AnimatedLevels = node.Model->Levels;
    node.AnimatedLevels->VolumeDecibels = decibels;
    node.AnimatedLevels->PitchSemitones = semitones;
    applySnapshots(node);
}
void BusGraph::SetSnapshots(const std::vector<SnapshotLayer>& layers) {
    if (!snapshots.SetLayers(layers)) return;
    for (auto& [key, node] : nodes) {
        applySnapshots(node);
        static_cast<void>(key);
    }
}
}
