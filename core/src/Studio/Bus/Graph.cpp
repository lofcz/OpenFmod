#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Levels.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
namespace OpenFmod::Studio {
BusGraph::BusGraph(const Library& library, std::uint32_t sampleRate, Audio::Mixer::Access access)
    : library(library), sampleRate(sampleRate), graph(sampleRate, access), effectBindings(library, Event{}) {
    Refresh();
}
BusGraph::Key BusGraph::key(const Bank::Guid& bus, std::uint64_t scope) const {
    if (!scope) return {0, bus};
    const auto found = scopes.find(scope);
    if (found == scopes.end()) throw FormatError("Unknown bus scope");
    if (found->second.Local.count(bus)) return {scope, bus};
    return key(bus, found->second.Parent);
}
MixControls BusGraph::baseLevels(const Bus& bus, const std::optional<MixControls>& animated) const {
    const auto& initial = animated ? *animated : bus.Levels;
    MixControls levels{initial.VolumeDecibels, initial.PitchSemitones, {}};
    snapshots.ValidateTarget(bus.Id, [](auto property) { return property <= 1; });
    levels.VolumeDecibels = snapshotProperty(bus.Id, 0, levels.VolumeDecibels, bus.Properties, AutomationType::Volume);
    levels.PitchSemitones = snapshotProperty(bus.Id, 1, levels.PitchSemitones, bus.Properties, AutomationType::Normal);
    struct Visit { const Bank::Guid& Id; const Visit* Parent; };
    const auto apply = [&](const auto& self, const Bank::Guid& id, const Visit* parent) -> void {
        for (auto previous = parent; previous; previous = previous->Parent) {
            if (previous->Id == id) throw FormatError("Cyclic volume control routing");
        }
        const Visit visit{id, parent};
        const auto& control = library.Require<VolumeControl>(id);
        snapshots.ValidateTarget(id, [](auto property) { return property <= 1; });
        levels.VolumeDecibels += snapshotProperty(id, 0, control.Levels.VolumeDecibels, control.Properties, AutomationType::Volume);
        levels.PitchSemitones += snapshotProperty(id, 1, control.Levels.PitchSemitones, control.Properties, AutomationType::Normal);
        for (const auto& ancestor : control.Levels.VolumeControls) self(self, ancestor, &visit);
    };
    for (const auto& control : bus.Levels.VolumeControls) apply(apply, control, nullptr);
    return levels;
}
std::uint64_t BusGraph::resolve(const Bank::Guid& bus, std::uint64_t scope, EventCreationProfile* profile) {
    // A materialized local bus belongs to this scope until RemoveScope.
    // Inherited and shared buses still require the normal parent walk.
    if (scope) {
        const auto local = nodes.find({scope, bus});
        if (local != nodes.end()) return local->second.AudioId;
    }
    const auto identity = key(bus, scope);
    if (const auto found = nodes.find(identity); found != nodes.end()) return found->second.AudioId;
    if (!resolving.insert(identity).second) throw FormatError("Cyclic bus routing");
    try {
        const auto model = library.Retain<Bus>(bus);
        auto parent = model->Routing.Bus;
        auto parentScope = identity.first;
        if (identity.first && scopes.at(identity.first).Master == bus) {
            const auto& owner = scopes.at(identity.first);
            parent = owner.Input;
            parentScope = owner.Parent;
        }
        const auto parentId = parent == Bank::Guid{} ? 0 : resolve(parent, parentScope, profile);
        Node node;
        node.Model = model;
        node.ParentAudioId = parentId;
        using Clock = std::chrono::steady_clock;
        const auto now = [&] { return profile ? Clock::now() : Clock::time_point{}; };
        const auto started = now();
        node.AudioId = graph.AddBus(parentId, static_cast<Audio::SpeakerMode>(model->ChannelLayout));
        const auto audioId = node.AudioId;
        if (identity.first) graph.SetPriority(audioId, scopes.at(identity.first).Priority);
        const auto allocated = now();
        try {
            attach(node, model->PreEffects, Audio::ProcessingStage::BeforeFader, identity.first != 0);
            attach(node, model->PostEffects, Audio::ProcessingStage::AfterFader, identity.first != 0);
            const auto attached = now();
            applySnapshots(node);
            if (profile) {
                const auto micros = [](auto duration) { return std::chrono::duration_cast<std::chrono::microseconds>(duration).count(); };
                profile->AllocateBusesMicroseconds += micros(allocated - started);
                profile->AttachEffectsMicroseconds += micros(attached - allocated);
                profile->ApplyLevelsMicroseconds += micros(now() - attached);
            }
            const bool needsConnections = !node.Sends.empty() || !node.Sidechains.empty() || std::any_of(node.EffectModels.begin(), node.EffectModels.end(), [&](const auto& entry) {
                if (controls.count(entry.first)) return true;
                return std::any_of(entry.second->Properties.begin(), entry.second->Properties.end(), [&](const auto& property) {
                    return std::any_of(property.second.Modulators.begin(), property.second.Modulators.end(), [&](const auto& id) {
                        return controls.count(id) != 0;
                    });
                });
            });
            nodes.emplace(identity, std::move(node));
            modulatedDirty = true;
            connectionsDirty = connectionsDirty || needsConnections;
        } catch (...) {
            graph.RemoveBus(audioId);
            throw;
        }
        resolving.erase(identity);
        return audioId;
    } catch (...) {
        resolving.erase(identity);
        throw;
    }
}
std::uint64_t BusGraph::Resolve(const Bank::Guid& bus, std::uint64_t scope) {
    const auto result = resolve(bus, scope);
    connect();
    return result;
}
float BusGraph::Audibility(std::uint64_t scope, bool spatial, const Bank::Guid& stopBus) const {
    // The fader of the event includes automation and user gain, that of a
    // nested one also its instrument's. Nothing of a parent counts: neither
    // its volume and distance nor whether it is virtual itself.
    const auto& owner = scopes.at(scope);
    const auto& node = nodes.at({scope, owner.Master});
    float gain = node.BaseGain * node.UserGain;
    if (spatial) for (const auto& effect : node.Effects) gain *= effect.second->PannerGain();
    if (stopBus != Bank::Guid{}) {
        auto current = owner.Input;
        for (std::size_t depth = 0; current != Bank::Guid{} && current != stopBus && depth < nodes.size(); ++depth) {
            const auto found = nodes.find({0, current});
            if (found == nodes.end()) break;
            gain *= found->second.Gain();
            current = found->second.Model->Routing.Bus;
        }
    }
    return gain;
}
std::vector<std::shared_ptr<EffectProcessor>> BusGraph::GetPanners(std::uint64_t scope) const {
    const auto& node = nodes.at({scope, scopes.at(scope).Master});
    std::vector<std::shared_ptr<EffectProcessor>> result;
    for (auto chain : {&node.Model->PreEffects, &node.Model->PostEffects}) {
        for (const auto& effect : *chain) {
            const auto model = node.EffectModels.find(effect.Id);
            if (model != node.EffectModels.end() && model->second->Type == 27)
                result.push_back(node.Effects.at(effect.Id));
        }
    }
    return result;
}
Audio::Mixer& BusGraph::GetMixer(const Bank::Guid& bus, std::uint64_t scope) {
    const auto id = Resolve(bus, scope);
    if (scope && key(bus, scope).first == 0) scopes.at(scope).External.insert(id);
    return graph.GetMixer(id);
}
void BusGraph::SetVolume(const Bank::Guid& bus, float volume, std::uint64_t scope) {
    if (!std::isfinite(volume) || volume < 0) throw FormatError("Invalid bus volume");
    const auto id = Resolve(bus, scope);
    auto& node = nodes.at(key(bus, scope));
    node.UserGain = volume;
    graph.SetGain(id, node.Gain());
}
void BusGraph::SetMuted(const Bank::Guid& bus, bool muted, std::uint64_t scope) {
    const auto id = Resolve(bus, scope);
    auto& node = nodes.at(key(bus, scope));
    node.Muted = muted;
    graph.SetGain(id, node.Gain());
}
void BusGraph::Render(float* stereo, std::size_t frames) {
    if (connectionsDirty || registryRevision != library.GetRevision()) connect();
    if (frames) updateEffects(frames);
    graph.Render(stereo, frames);
}
void BusGraph::SetPitch(const Bank::Guid& bus, float pitch, std::uint64_t scope) {
    if (!std::isfinite(pitch) || pitch <= 0) throw FormatError("Invalid bus pitch");
    const auto id = Resolve(bus, scope);
    auto& node = nodes.at(key(bus, scope));
    graph.SetPitch(id, node.BasePitch * pitch);
    node.UserPitch = pitch;
}
std::optional<std::uint64_t> BusGraph::PruneAndGetNextEnd() { return graph.PruneAndGetNextEnd(); }
std::optional<std::uint64_t> BusGraph::FramesUntilNextEnd() const { return graph.FramesUntilNextEnd(); }
}
