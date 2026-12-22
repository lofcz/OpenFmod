#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Studio {
PropertySet::PropertySet(const Library& library, std::map<std::uint32_t, float> base, const std::map<std::uint32_t, Property>& properties, const AutomationBindings& bindings, const std::function<float()>& random) {
    for (const auto& [id, value] : base) {
        if (!std::isfinite(value)) throw FormatError("Nonfinite base property");
        entries.emplace(id, Entry{value, value, {}});
    }
    for (const auto& [id, property] : properties) {
        const auto found = entries.find(id);
        if (id != property.Id || found == entries.end()) throw FormatError("Missing base value for automated property");
        found->second.Instance.emplace(library, property, bindings, random);
    }
    automated = !properties.empty();
}
void PropertySet::Update(const AutomationInput& input, double milliseconds) {
    UpdateChanged(input, milliseconds);
}
bool PropertySet::UpdateChanged(const AutomationInput& input, double milliseconds) {
    bool changed = baseChanged;
    if (baseChanged) {
        for (auto& [id, entry] : entries) if (!entry.Instance) entry.Value = entry.Base;
        baseChanged = false;
    }
    if (!automated) return changed;
    for (auto& [id, entry] : entries) if (entry.Instance) {
        const auto result = entry.Instance->Evaluate(entry.Base, input, milliseconds);
        if (!std::isfinite(result)) throw FormatError("Nonfinite automated property");
        changed |= entry.Value != result || std::signbit(entry.Value) != std::signbit(result);
        entry.Value = result;
    }
    return changed;
}
float PropertySet::Get(std::uint32_t id) const {
    const auto found = entries.find(id);
    if (found == entries.end()) throw FormatError("Unknown playback property");
    return found->second.Value;
}
void PropertySet::SetBase(std::uint32_t id, float value) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite base property");
    const auto found = entries.find(id);
    if (found == entries.end()) throw FormatError("Unknown playback property");
    auto& entry = found->second;
    baseChanged = baseChanged || (!entry.Instance && entry.Base != value);
    entry.Base = value;
}
void PropertySet::Release(double milliseconds) {
    if (automated) for (auto& [id, entry] : entries) if (entry.Instance) entry.Instance->Release(milliseconds);
}
bool PropertySet::IsFinished(double milliseconds) const {
    return !automated || std::all_of(entries.begin(), entries.end(), [milliseconds](const auto& item) {
        const auto& instance = item.second.Instance;
        return !instance || instance->IsFinished(milliseconds);
    });
}
PropertyInstance& PropertySet::requireInstance(std::uint32_t property) {
    const auto found = entries.find(property);
    if (found == entries.end() || !found->second.Instance) throw FormatError("Unknown automated property audio input");
    return *found->second.Instance;
}
void PropertySet::ProcessAudio(std::uint32_t property, const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds) {
    requireInstance(property).ProcessAudio(modulator, samples, count, milliseconds);
}
void PropertySet::ProcessMeter(std::uint32_t property, const Bank::Guid& modulator, float peak, float energy, double milliseconds) {
    requireInstance(property).ProcessMeter(modulator, peak, energy, milliseconds);
}

}
