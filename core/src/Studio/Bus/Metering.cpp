#include "OpenFmod/Studio/Bus/Graph.hpp"
#include <algorithm>
namespace OpenFmod::Studio {
std::vector<Bank::Guid> BusGraph::sourceBuses(const Bank::Guid& target) const {
    std::vector<Bank::Guid> result;
    const auto sources = controls.find(target);
    if (sources == controls.end()) return result;
    for (const auto& control : sources->second) {
        const auto found = providers.find(control);
        if (found == providers.end()) throw FormatError("Modulator sidechain has no source bus");
        result.insert(result.end(), found->second.begin(), found->second.end());
    }
    return result;
}
void BusGraph::updateEffects(std::size_t frames) {
    const auto milliseconds = static_cast<double>(frames) * 1000 / sampleRate;
    effectMilliseconds += milliseconds;
    // Keep metering and evaluating every block. Only a successful pass can
    // reuse global effects, and only while their library and inputs agree.
    const bool refresh = effectsDirty || registryRevision != library.GetRevision();
    effectsDirty = true;
    if (modulatedDirty) {
        modulated.clear();
        for (auto& entry : nodes) if (!entry.second.EffectProperties.empty()) modulated.push_back(&entry);
        modulatedDirty = false;
    }
    for (auto* entry : modulated) {
        const auto& identity = entry->first;
        auto& node = entry->second;
        // Scoped effects may have been updated externally by the owning event.
        bool changed = refresh;
        for (auto& [id, properties] : node.EffectProperties) {
            for (const auto& [propertyId, property] : node.EffectModels.at(id)->Properties) {
                for (const auto& modulator : property.Modulators) {
                    const auto& model = library.Require<PropertyModel<Modulation>>(modulator).Definition;
                    if (!std::holds_alternative<EnvelopeFollower>(model.Parameters)) continue;
                    Audio::SignalMeter meter;
                    const auto sources = controls.find(modulator);
                    if (sources != controls.end()) for (const auto& control : sources->second) {
                        const auto provider = providers.find(control);
                        if (provider == providers.end()) continue;
                        for (const auto& bus : provider->second) {
                            const auto source = nodes.find(key(bus, identity.first));
                            if (source == nodes.end()) continue;
                            const auto tap = source->second.Taps.find(control);
                            if (tap == source->second.Taps.end()) continue;
                            const auto value = tap->second->GetMeter();
                            meter.Peak = std::max(meter.Peak, value.Peak);
                            meter.Energy += value.Energy;
                        }
                    }
                    properties->ProcessMeter(propertyId, modulator, meter.Peak, meter.Energy, milliseconds);
                }
            }
            if (identity.first) changed |= properties->ConsumeChange();
            if (!identity.first && !node.failedControls.count(id)) {
                try {
                    changed |= properties->UpdateChanged({}, effectMilliseconds);
                } catch (const FormatError& error) {
                    if (!graph.RenderError) throw;
                    changed = true;
                    node.failedControls.insert(id);
                    graph.RenderError(error.what());
                }
            }
        }
        if (changed) applySnapshots(node);
    }
    if (refresh) for (auto& [identity, node] : nodes) {
        if (node.EffectProperties.empty()) applySnapshots(node);
        static_cast<void>(identity);
    }
    effectsDirty = false;
}
}
