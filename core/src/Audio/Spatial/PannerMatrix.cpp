#include "OpenFmod/Audio/Spatial/MixMatrix.hpp"
#include "OpenFmod/Audio/Spatial/Panner.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Audio {
namespace {
void validate(const PannerSettings& settings) {
    const float values[]{settings.Balance, settings.Direction, settings.Extent, settings.Rotation,
        settings.LowFrequencyDecibels, settings.Separation, settings.Axis, settings.MinimumDistance,
        settings.MaximumDistance, settings.SoundSize, settings.MinimumExtent, settings.SpatialBlend, settings.HeightBlend};
    for (const auto value : values) if (!std::isfinite(value)) throw FormatError("Nonfinite panner parameter");
    if (settings.Mode < 0 || settings.Mode > 2 || settings.Balance < -100 || settings.Balance > 100
        || settings.Extent < 0 || settings.Extent > 360 || settings.Separation < 0 || settings.Separation > 360
        || settings.MinimumDistance < 0 || settings.MaximumDistance < 0 || settings.SoundSize < 0
        || settings.MinimumExtent < 0 || settings.MinimumExtent > 360 || settings.SpatialBlend < 0 || settings.SpatialBlend > 1
        || settings.HeightBlend < -1 || settings.HeightBlend > 1 || settings.Listeners.empty() || settings.Listeners.size() > 8) {
        throw FormatError("Invalid panner settings");
    }
    if (settings.EnabledSpeakers & ~4095u) throw FormatError("Invalid speaker mask");
    for (const auto& listener : settings.Listeners) {
        const float components[]{listener.Weight, listener.Direction, listener.Rotation, listener.Distance, listener.HorizontalDistance};
        for (const auto value : components) if (!std::isfinite(value)) throw FormatError("Nonfinite listener parameter");
        if (listener.Weight < 0 || listener.Distance < 0 || listener.HorizontalDistance < 0) throw FormatError("Invalid listener parameters");
    }
}
// A fully spatial single listener with no gain contributes neither a
// mono nor a stereo projection. Still validate the authored extent.
// Leave independent LFE upmix, speaker layout and matrix ramps intact.
bool silentProjection(const PannerSettings& settings, std::size_t channels) {
    if (settings.SpatialBlend != 1 || settings.Listeners.size() != 1
        || (channels >= 6 && settings.LowFrequencyUpmix)) return false;
    const auto& listener = settings.Listeners.front();
    if (std::abs(listener.Direction) > 180 || std::abs(listener.Rotation) > 180) return false;
    if (DistanceAttenuation(settings.Attenuation, listener.Distance, settings.MinimumDistance, settings.MaximumDistance) != 0) return false;
    AngularExtent(settings.ExtentControl, listener.HorizontalDistance, settings.MinimumDistance, settings.SoundSize, settings.MinimumExtent);
    return true;
}
bool enabled(const PannerSettings& settings, std::size_t channel) {
    // The mask uses physical channels. Compact layouts omit the centre
    // and/or LFE slots in their projection matrices.
    if (settings.Layout == SpeakerMode::Quad && channel >= 2) channel += 2;
    if (settings.Layout == SpeakerMode::Surround && channel >= 3) ++channel;
    return (settings.EnabledSpeakers & (1u << channel)) != 0;
}
void add(std::vector<float>& output, const std::vector<float>& input, float gain) {
    for (std::size_t index = 0; index < output.size(); ++index) output[index] += input[index] * gain;
}
}
std::array<float, 4> PannerMatrix(const PannerSettings& settings) {
    validate(settings);
    if (settings.Mode == 0) {
        const float left = enabled(settings, 0) ? 0.5f : 0;
        const float right = enabled(settings, 1) ? 0.5f : 0;
        return {left, right, left, right};
    }
    if (settings.Mode == 1) {
        const auto gain = StereoBalance(settings.Balance);
        return {enabled(settings, 0) ? gain[0] : 0, 0, 0, enabled(settings, 1) ? gain[1] : 0};
    }
    const Speakers speakers(settings.Layout);
    const auto channels = speakers.GetChannels();
    if (silentProjection(settings, channels)) return {};
    std::vector<float> matrix(channels * 2);
    if (settings.SpatialBlend < 1) {
        std::vector<float> flat;
        if (settings.Discrete) {
            flat = speakers.Project(settings.Axis - settings.Separation * 0.5f, 0);
            const auto right = speakers.Project(settings.Axis + settings.Separation * 0.5f, 0);
            flat.insert(flat.end(), right.begin(), right.end());
        } else flat = speakers.ProjectStereo(settings.Direction, settings.Extent, settings.Rotation);
        add(matrix, flat, 1 - settings.SpatialBlend);
    }
    if (settings.SpatialBlend > 0) {
        auto listeners = settings.Listeners;
        std::stable_sort(listeners.begin(), listeners.end(), [](const auto& first, const auto& second) { return first.Distance < second.Distance; });
        std::vector<float> spatial(channels * 2);
        float weight = 0;
        float attenuation = 0;
        for (const auto& listener : listeners) {
            const auto gain = DistanceAttenuation(settings.Attenuation, listener.Distance, settings.MinimumDistance, settings.MaximumDistance);
            const auto extent = AngularExtent(settings.ExtentControl, listener.HorizontalDistance, settings.MinimumDistance, settings.SoundSize, settings.MinimumExtent);
            const auto contribution = listeners.size() == 1 ? 1 : listener.Weight;
            const auto used = std::min(1 - weight, contribution);
            attenuation += gain * used;
            weight += used;
            add(spatial, speakers.ProjectStereo(listener.Direction, extent, listener.Rotation), contribution * gain);
        }
        if (listeners.size() > 1) {
            const float target = settings.Layout == SpeakerMode::Mono ? 0.70710677f : 1.0f;
            for (std::size_t input = 0; input < 2; ++input) {
                const auto begin = input * channels;
                float power = 0;
                for (std::size_t channel = 0; channel < channels; ++channel)
                    power += spatial[begin + channel] * spatial[begin + channel];
                const auto scale = power > 0 ? attenuation * target / std::sqrt(power) : 0;
                for (std::size_t channel = 0; channel < channels; ++channel)
                    spatial[begin + channel] *= scale;
            }
        }
        add(matrix, spatial, settings.SpatialBlend);
    }
    if (channels >= 6 && settings.LowFrequencyUpmix) {
        const auto low = settings.LowFrequencyDecibels <= -80 ? 0 : std::pow(10.0f, settings.LowFrequencyDecibels * 0.05f);
        matrix[3] = matrix[channels + 3] = low * 0.70710677f;
    }
    const MixMatrix downmix(settings.Layout, SpeakerMode::Stereo);
    std::array<float, 4> result{};
    for (std::size_t input = 0; input < 2; ++input) {
        for (std::size_t output = 0; output < 2; ++output) {
            for (std::size_t channel = 0; channel < channels; ++channel) {
                if (!enabled(settings, channel)) continue;
                result[input * 2 + output] += matrix[input * channels + channel] * downmix.Get(channel, output);
            }
        }
    }
    return result;
}
std::array<float, 2> MonoPannerMatrix(const PannerSettings& settings) {
    validate(settings);
    if (settings.Mode != 2) {
        const auto stereo = PannerMatrix(settings);
        return {(stereo[0] + stereo[2]) * 0.70710677f, (stereo[1] + stereo[3]) * 0.70710677f};
    }
    const Speakers speakers(settings.Layout);
    const auto channels = speakers.GetChannels();
    if (silentProjection(settings, channels)) return {};
    std::vector<float> matrix(channels);
    if (settings.SpatialBlend < 1) add(matrix, speakers.Project(settings.Direction, settings.Extent), 1 - settings.SpatialBlend);
    if (settings.SpatialBlend > 0) {
        auto listeners = settings.Listeners;
        std::stable_sort(listeners.begin(), listeners.end(), [](const auto& first, const auto& second) { return first.Distance < second.Distance; });
        std::vector<float> spatial(channels);
        float weight = 0, attenuation = 0;
        for (const auto& listener : listeners) {
            const auto gain = DistanceAttenuation(settings.Attenuation, listener.Distance, settings.MinimumDistance, settings.MaximumDistance);
            const auto extent = AngularExtent(settings.ExtentControl, listener.HorizontalDistance, settings.MinimumDistance, settings.SoundSize, settings.MinimumExtent);
            const auto contribution = listeners.size() == 1 ? 1 : listener.Weight;
            const auto used = std::min(1 - weight, contribution);
            attenuation += gain * used;
            weight += used;
            add(spatial, speakers.Project(listener.Direction, extent), contribution * gain);
        }
        float gain = settings.SpatialBlend;
        if (listeners.size() > 1) {
            float power = 0;
            for (const auto value : spatial) power += value * value;
            gain *= power > 0 ? attenuation / std::sqrt(power) : 0;
        }
        add(matrix, spatial, gain);
    }
    if (channels >= 6 && settings.LowFrequencyUpmix) matrix[3] = settings.LowFrequencyDecibels <= -80 ? 0 : std::pow(10.0f, settings.LowFrequencyDecibels * 0.05f);
    const MixMatrix downmix(settings.Layout, SpeakerMode::Stereo);
    std::array<float, 2> result{};
    for (std::size_t output = 0; output < 2; ++output) for (std::size_t channel = 0; channel < channels; ++channel) {
        if (enabled(settings, channel)) result[output] += matrix[channel] * downmix.Get(channel, output);
    }
    return result;
}

}
