#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Studio {
PropertySet::PropertySet(const Library& library, std::map<std::uint32_t, float> base, const std::map<std::uint32_t, Property>& properties, const AutomationBindings& bindings, const std::function<float()>& random) {
    entries.reserve(base.size());
    automated.reserve(properties.size());
    for (const auto& [id, value] : base) {
        if (!std::isfinite(value)) throw FormatError("Nonfinite base property");
        entries.push_back({id, value, value, properties.size()});
    }
    for (const auto& [id, property] : properties) {
        const auto found = index(id);
        if (id != property.Id || found == entries.size()) throw FormatError("Missing base value for automated property");
        entries[found].Automation = automated.size();
        automated.push_back({found, PropertyInstance(library, property, bindings, random)});
    }
}
std::size_t PropertySet::index(std::uint32_t id) const {
    if (id < entries.size() && entries[id].Id == id) return id;
    const auto it = std::lower_bound(entries.begin(), entries.end(), id,
        [](const Entry& entry, std::uint32_t key) { return entry.Id < key; });
    return it != entries.end() && it->Id == id ? it - entries.begin() : entries.size();
}
void PropertySet::Update(const AutomationInput& input, double milliseconds) {
    UpdateChanged(input, milliseconds);
}
bool PropertySet::UpdateChanged(const AutomationInput& input, double milliseconds) {
    // Within a mix block the same inputs come many times. The time may differ
    // by the rounding of its subtraction.
    if (input.Revision && input.Blend.Mode == TransitionBlend::None && !baseChanged
        && evaluated.Revision == input.Revision && evaluated.Tick == input.Tick
        && std::abs(evaluated.Milliseconds - milliseconds) < 1e-9 * (1 + milliseconds)
        && evaluated.Tempo == input.Tempo && evaluated.Stopping == input.Stopping) return false;
    evaluated = {};
    bool changed = baseChanged;
    if (baseChanged) {
        for (auto& entry : entries) if (entry.Automation == automated.size()) entry.Value = entry.Base;
        baseChanged = false;
        modified = true;
    }
    for (auto& active : automated) {
        auto& entry = entries[active.EntryIndex];
        const auto result = active.Instance.Evaluate(entry.Base, input, milliseconds);
        if (!std::isfinite(result)) throw FormatError("Nonfinite automated property");
        const bool updated = entry.Value != result || std::signbit(entry.Value) != std::signbit(result);
        changed |= updated;
        modified |= updated;
        entry.Value = result;
    }
    if (input.Blend.Mode == TransitionBlend::None) evaluated = {input.Revision, input.Tick, milliseconds, input.Tempo, input.Stopping};
    return changed;
}
float PropertySet::Get(std::uint32_t id) const {
    const auto found = index(id);
    if (found == entries.size()) throw FormatError("Unknown playback property");
    return entries[found].Value;
}
void PropertySet::SetBase(std::uint32_t id, float value) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite base property");
    const auto found = index(id);
    if (found == entries.size()) throw FormatError("Unknown playback property");
    auto& entry = entries[found];
    if (entry.Base != value) evaluated = {};
    baseChanged = baseChanged || (entry.Automation == automated.size() && entry.Base != value);
    entry.Base = value;
}
void PropertySet::Release(double milliseconds) {
    evaluated = {};
    for (auto& active : automated) active.Instance.Release(milliseconds);
}
bool PropertySet::IsFinished(double milliseconds) const {
    return std::all_of(automated.begin(), automated.end(), [milliseconds](const auto& active) {
        return active.Instance.IsFinished(milliseconds);
    });
}
PropertyInstance& PropertySet::requireInstance(std::uint32_t property) {
    const auto found = index(property);
    if (found == entries.size() || entries[found].Automation == automated.size()) throw FormatError("Unknown automated property audio input");
    evaluated = {};
    return automated[entries[found].Automation].Instance;
}
void PropertySet::ProcessAudio(std::uint32_t property, const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds) {
    requireInstance(property).ProcessAudio(modulator, samples, count, milliseconds);
}
void PropertySet::ProcessMeter(std::uint32_t property, const Bank::Guid& modulator, float peak, float energy, double milliseconds) {
    requireInstance(property).ProcessMeter(modulator, peak, energy, milliseconds);
}

}
