#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Levels.hpp"
namespace OpenFmod::Studio {
namespace {
std::shared_ptr<PropertySet> effectProperties(const Library& library, const Effect& model,
    const AutomationBindings& bindings, const std::function<float()>& random) {
    std::map<std::uint32_t, float> base;
    for (std::size_t index = 0; index < model.Parameters.size(); ++index) {
        if (const auto value = std::get_if<float>(&model.Parameters[index])) base.emplace(static_cast<std::uint32_t>(1000 + index), *value);
    }
    return std::make_shared<PropertySet>(library, std::move(base), model.Properties, bindings, random);
}
}
std::vector<std::shared_ptr<PropertySet>> BusGraph::BindEffects(std::uint64_t scope,
    std::shared_ptr<const AutomationBindings> bindings, const std::function<float()>& random) {
    // Scope-local effects use the owning event's controllers and clock. A
    // nested voice can keep the routing alive after the parent has stopped.
    auto& owner = scopes.at(scope);
    owner.Bindings = std::move(bindings);
    std::vector<std::shared_ptr<PropertySet>> result;
    for (auto it = nodes.lower_bound({scope, {}}); it != nodes.end() && it->first.first == scope; ++it) {
        auto& node = it->second;
        for (const auto& [id, model] : node.EffectModels) {
            if (model->Properties.empty()) continue;
            auto properties = effectProperties(library, *model, *owner.Bindings, random);
            node.EffectProperties[id] = properties;
            modulatedDirty = true;
            result.push_back(std::move(properties));
        }
    }
    return result;
}
void BusGraph::attach(Node& node, const std::vector<BusEffect>& effects, Audio::ProcessingStage stage, bool local) {
    for (const auto& item : effects) {
        if (library.Contains<Effect>(item.Id)) {
            const auto retained = library.Retain<Effect>(item.Id);
            node.EffectModels.emplace(item.Id, retained);
            const auto& model = *retained;
            const auto found = effectTemplates.find(item.Id);
            auto& cache = found == effectTemplates.end()
                ? effectTemplates.emplace(item.Id, EffectCache{retained, EffectProcessor(model, sampleRate)}).first->second
                : found->second;
            std::shared_ptr<EffectProcessor> processor;
            if (!cache.Count) processor = std::make_shared<EffectProcessor>(cache.Prototype);
            else {
                processor = std::move(cache.Idle[--cache.Count]);
                --idleEffectCount;
                *processor = cache.Prototype;
            }
            if (!local && !model.Properties.empty())
                node.EffectProperties.emplace(item.Id, effectProperties(library, model, effectBindings, {}));
            if (!node.Effects.emplace(item.Id, processor).second) throw FormatError("Duplicate bus effect");
            graph.AddTransform(node.AudioId, stage, std::move(processor));
        } else if (library.Contains<Send>(item.Id)) {
            const auto send = library.Retain<Send>(item.Id);
            auto branch = std::make_shared<Audio::Graph::Send>();
            if (!node.Sends.emplace(item.Id, SendRoute{send, branch, send->GainDecibels}).second)
                throw FormatError("Duplicate bus send");
            graph.AddSend(node.AudioId, stage, std::move(branch));
        } else {
            const auto retained = library.Retain<Sidechain>(item.Id);
            node.Sidechains.emplace(item.Id, retained);
            const auto& model = *retained;
            const auto gain = VolumeGain(model.GainDecibels);
            auto tap = std::make_shared<Audio::SignalTap>();
            tap->SetGain(gain);
            if (!node.Taps.emplace(item.Id, tap).second) throw FormatError("Duplicate sidechain tap");
            graph.AddTransform(node.AudioId, stage, std::move(tap));
        }
    }
}
void BusGraph::SetSendDelay(std::size_t frames) {
    const bool modeChanged = (frames == 0) != (graph.GetSendDelay() == 0);
    graph.SetSendDelay(frames);
    if (modeChanged) connectionsDirty = true;
}
void BusGraph::connect() {
    Refresh();
    if (!connectionsDirty) return;
    std::size_t previous;
    do {
        previous = nodes.size();
        for (const auto& [identity, node] : nodes) {
            for (const auto& [id, send] : node.Sends) {
                if (send.Branch->Destination) continue;
                if (library.Require<Bus>(send.Model->ReturnBus).Kind != BusKind::Return)
                    throw FormatError("Send destination is not a return bus");
                send.Branch->Destination = resolve(send.Model->ReturnBus, identity.first);
            }
            for (const auto& [id, effect] : node.EffectModels) for (const auto& [propertyId, property] : effect->Properties) {
                for (const auto& modulator : property.Modulators) for (const auto& bus : sourceBuses(modulator)) resolve(bus, identity.first);
                static_cast<void>(id);
                static_cast<void>(propertyId);
            }
            for (const auto& [id, processor] : node.Effects) {
                const auto sources = controls.find(id);
                if (sources == controls.end()) continue;
                for (const auto& control : sources->second) {
                    const auto found = providers.find(control);
                    if (found == providers.end()) throw FormatError("Sidechain has no source bus");
                    for (const auto& bus : found->second) resolve(bus, identity.first);
                }
                static_cast<void>(processor);
            }
        }
    } while (nodes.size() != previous);
    std::set<std::pair<std::uint64_t, std::uint64_t>> desired;
    // Delayed sends write to the destination's future arrival queue and have no
    // same-block execution ordering dependency.
    const bool immediateSends = graph.GetSendDelay() == 0;
    for (const auto& [identity, node] : nodes) {
        if (immediateSends) {
            for (const auto& [id, send] : node.Sends) {
                const auto& destination = nodes.at(key(send.Model->ReturnBus, identity.first));
                if (destination.ParentAudioId == node.AudioId) continue;
                desired.emplace(node.AudioId, send.Branch->Destination);
                static_cast<void>(id);
            }
        }
        for (const auto& [id, processor] : node.Effects) {
            const auto sources = controls.find(id);
            if (sources == controls.end()) continue;
            std::vector<std::shared_ptr<Audio::SignalTap>> taps;
            for (const auto& control : sources->second) {
                for (const auto& bus : providers.at(control)) {
                    const auto& source = nodes.at(key(bus, identity.first));
                    taps.push_back(source.Taps.at(control));
                    if (source.AudioId != node.AudioId) desired.emplace(source.AudioId, node.AudioId);
                }
            }
            processor->SetSidechains(std::move(taps));
        }
    }
    std::set<std::pair<std::uint64_t, std::uint64_t>> removed;
    for (const auto& edge : connections) {
        if (!desired.count(edge)) removed.insert(edge);
    }
    std::set<std::pair<std::uint64_t, std::uint64_t>> added;
    for (const auto& edge : desired) {
        if (!connections.count(edge)) added.insert(edge);
    }
    graph.RemoveDependencies(removed);
    for (const auto& edge : removed) connections.erase(edge);
    graph.AddDependencies(added);
    connections.merge(added);
    connectionsDirty = false;
}
}
