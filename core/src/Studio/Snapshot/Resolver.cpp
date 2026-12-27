#include "OpenFmod/Studio/Snapshot/Resolver.hpp"
#include "OpenFmod/Studio/Levels.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Studio {
namespace {
// Interpolate without leaving [from, to]: both endpoints are exact and equal
// inputs give that value back. C++20's std::lerp does the same.
float interpolate(float from, float to, float weight) {
    if ((from <= 0 && to >= 0) || (from >= 0 && to <= 0)) return weight * to + (1 - weight) * from;
    if (weight == 1) return to;
    const auto value = from + weight * (to - from);
    return to > from ? std::min(value, to) : std::max(value, to);
}
}
SnapshotResolver::SnapshotResolver(AutomationType type, const Mapping* mapping) : type(type), mapping(mapping) {
    if (type != AutomationType::Normal && type != AutomationType::Volume) throw FormatError("Invalid snapshot property type");
}
float SnapshotResolver::toLinear(float value) const {
    if (!std::isfinite(value)) throw FormatError("Nonfinite snapshot value");
    if (type != AutomationType::Volume) return value;
    if (mapping) value = mapping->Transform(value);
    return VolumeGain(value);
}
float SnapshotResolver::fromLinear(float value) const {
    if (!std::isfinite(value)) throw FormatError("Snapshot result overflow");
    if (type != AutomationType::Volume) return value;
    value = value > 0 ? 20 * std::log10(value) : -80;
    return mapping ? mapping->Inverse(value) : value;
}
float SnapshotResolver::Resolve(float base, const std::vector<SnapshotContribution>& values) const {
    float result = toLinear(base);
    std::vector<const SnapshotContribution*> sorted;
    sorted.reserve(values.size());
    for (const auto& value : values) {
        if (!std::isfinite(value.Intensity) || value.Intensity < 0 || value.Intensity > 100
            || !std::isfinite(value.Value) || (value.Resolution != SnapshotResolution::Average
            && value.Resolution != SnapshotResolution::Replace)) throw FormatError("Invalid snapshot contribution");
        if (value.Intensity > 0) sorted.push_back(&value);
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) { return a->Priority < b->Priority; });
    std::size_t begin = 0;
    while (begin < sorted.size()) {
        auto end = begin + 1;
        while (end < sorted.size() && sorted[end]->Priority == sorted[begin]->Priority) ++end;
        const auto apply = [&](float value, float weight, bool additive) {
            result = interpolate(result, additive ? result * value : value, weight);
        };
        // Keep weighted endpoints exact during fades. Rounding the product
        // to float can push a constant 100% reverb density past its limit.
        double sum = 0;
        double total = 0;
        float maximum = 0;
        bool averageAdditive = false;
        const auto flush = [&] {
            if (total > 0) apply(static_cast<float>(sum / total), maximum, averageAdditive);
            sum = 0;
            total = 0;
            maximum = 0;
        };
        for (auto index = begin; index < end; ++index) {
            const auto& value = *sorted[index];
            const float weight = value.Intensity * 0.01f;
            const float target = toLinear(value.Value);
            const bool additive = value.Additive && type == AutomationType::Volume;
            if (value.Resolution == SnapshotResolution::Replace) {
                flush();
                apply(target, weight, additive);
            } else {
                if (total > 0 && additive != averageAdditive) flush();
                averageAdditive = additive;
                sum += static_cast<double>(target) * weight;
                total += weight;
                maximum = std::max(maximum, weight);
            }
        }
        flush();
        begin = end;
    }
    return fromLinear(result);
}
}
