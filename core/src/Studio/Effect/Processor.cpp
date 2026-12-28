#include "OpenFmod/Studio/Effect/Processor.hpp"
#include <type_traits>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
namespace OpenFmod::Studio {
namespace {
float computePannerGain(const Audio::PannerSettings& settings) {
    if (settings.Mode != 2) return 1.f;
    auto listeners = settings.Listeners;
    std::stable_sort(listeners.begin(), listeners.end(),
        [](const auto& first, const auto& second) { return first.Distance < second.Distance; });
    float weight = 0;
    float attenuation = 0;
    for (const auto& listener : listeners) {
        const auto gain = Audio::DistanceAttenuation(settings.Attenuation, listener.Distance,
            settings.MinimumDistance, settings.MaximumDistance);
        const auto contribution = listeners.size() == 1 ? 1.f : listener.Weight;
        const auto used = std::min(1.f - weight, contribution);
        attenuation += gain * used;
        weight += used;
    }
    return 1.f - settings.SpatialBlend * (1.f - attenuation);
}
}
EffectProcessor::Unit EffectProcessor::create(const Effect& effect, std::uint32_t sampleRate) {
    if (!effect.Plugin.empty()) return PassThrough{};
    switch (effect.Type) {
        case 18: return Audio::Compressor(sampleRate, CompressorConfiguration(effect.Parameters));
        case 19: return Audio::Reverb(sampleRate, ReverbConfiguration(effect.Parameters));
        case 27: return Audio::Panner(PannerConfiguration(effect.Parameters));
        case 28: return Audio::ThreeBandEq(sampleRate, ThreeBandConfiguration(effect.Parameters));
        case 36: {
            Audio::MultibandEq result(sampleRate);
            for (std::size_t band = 0; band < 5; ++band) result.Configure(band, EqualizerConfiguration(effect.Parameters, band));
            return result;
        }
        default: return StandardEffect(effect, sampleRate);
    }
}
EffectProcessor::EffectProcessor(const Effect& effect, std::uint32_t sampleRate)
    : parameters(effect.Parameters), unit(create(effect, sampleRate)), bypassed(effect.LegacyBypass) {
    if (!effect.Plugin.empty()) return;
    if (effect.Type == 18) sidechainEnabled = CompressorSidechainEnabled(parameters);
    else if (effect.Type == 27) pannerGain = computePannerGain(PannerConfiguration(parameters));
}
void EffectProcessor::SetPannerBlend(float value) {
    if (!std::holds_alternative<Audio::Panner>(unit)) throw FormatError("Effect is not a panner");
    setParameter(17, value, 0, false);
    pannerBlend = value;
}
void EffectProcessor::SetEventMaximumDistance(float distance) {
    if (!std::holds_alternative<Audio::Panner>(unit) || parameters.size() != 24) return;
    const auto* overrideRange = std::get_if<bool>(&parameters[23]);
    if (!overrideRange || *overrideRange) return;
    const auto* range = std::get_if<std::string>(&parameters[22]);
    if (range && range->size() == 8) {
        std::string updatedRange = *range;
        std::uint32_t bits{};
        std::memcpy(&bits, &distance, sizeof(bits));
        for (std::size_t index = 0; index < 4; ++index) {
            updatedRange[4 + index] = static_cast<char>((bits >> (index * 8)) & 0xffu);
        }
        setParameter(22, std::move(updatedRange), 0, false);
        parameters[13] = distance;
    } else {
        setParameter(13, distance, 0, false);
    }
    eventMaximumDistance = distance;
}
std::uint32_t EffectProcessor::AutomationRamp() const {
    if (!processed) return 0;
    if (std::holds_alternative<Audio::MultibandEq>(unit)) return 1024;
    const auto* standard = std::get_if<StandardEffect>(&unit);
    return standard && standard->IsPassFilter() ? 128 : 0;
}
void EffectProcessor::SetParameter(std::size_t index, EffectParameter value, std::uint32_t rampFrames) {
    setParameter(index, std::move(value), rampFrames, true);
}
void EffectProcessor::setParameter(std::size_t index, EffectParameter value, std::uint32_t rampFrames, bool applyOverrides) {
    if (index >= parameters.size()) throw FormatError("Unknown effect parameter");
    if (value.index() != parameters[index].index()) throw FormatError("Incorrect effect parameter type");
    // A channel can explicitly force a spatial event to 2D. Keep this
    // override when a snapshot or automation refreshes the authored blend.
    if (index == 17 && applyOverrides && pannerBlend) value = *pannerBlend;
    // Keep automated Event MaximumDistance when a snapshot or bus update
    // refreshes the panner's authored parameters while overrideRange is false.
    if (index == 13 && applyOverrides && eventMaximumDistance
        && std::holds_alternative<Audio::Panner>(unit) && parameters.size() == 24) {
        const auto* overrideRange = std::get_if<bool>(&parameters[23]);
        if (overrideRange && !*overrideRange) value = *eventMaximumDistance;
    }
    if (value == parameters[index]) return;
    const auto& updated = parameters;
    auto configure = [&](auto& processor) {
        using TProcessor = std::decay_t<decltype(processor)>;
        if constexpr (std::is_same_v<TProcessor, Audio::Compressor>) processor.Configure(CompressorConfiguration(updated));
        else if constexpr (std::is_same_v<TProcessor, Audio::Reverb>) processor.Configure(ReverbConfiguration(updated));
        else if constexpr (std::is_same_v<TProcessor, Audio::Panner>) {
            const auto settings = PannerConfiguration(updated);
            processor.Configure(settings, rampFrames);
            pannerGain = computePannerGain(settings);
        }
        else if constexpr (std::is_same_v<TProcessor, Audio::ThreeBandEq>) processor.Configure(ThreeBandConfiguration(updated));
        else if constexpr (std::is_same_v<TProcessor, StandardEffect>) processor.Configure(updated, rampFrames);
        else if constexpr (std::is_same_v<TProcessor, PassThrough>) return;
        else processor.Configure(index / 4, EqualizerConfiguration(updated, index / 4), rampFrames);
    };
    // Swap only the edited slot into this processor's private state.
    // Keep the previous value for rollback if configuration fails.
    parameters[index].swap(value);
    try {
        std::visit(configure, unit);
        if (std::holds_alternative<Audio::Compressor>(unit)) sidechainEnabled = CompressorSidechainEnabled(updated);
    } catch (...) {
        parameters[index].swap(value);
        throw;
    }
}
void EffectProcessor::SetSidechains(std::vector<std::shared_ptr<Audio::SignalTap>> sources) {
    if (!std::holds_alternative<Audio::Compressor>(unit)) throw FormatError("Effect does not accept a sidechain");
    for (auto current = sources.begin(); current != sources.end(); ++current) {
        if (!*current || std::find(sources.begin(), current, *current) != current) throw FormatError("Invalid sidechain source");
    }
    sidechains = std::move(sources);
}
float EffectProcessor::Audibility() const {
    const auto standard = std::get_if<StandardEffect>(&unit);
    return standard && !bypassed ? standard->FaderGain() : PannerGain();
}
bool EffectProcessor::Settles() const {
    if (const auto standard = std::get_if<StandardEffect>(&unit)) return standard->IsFilter();
    return !Remembers() || std::holds_alternative<Audio::ThreeBandEq>(unit) || std::holds_alternative<Audio::MultibandEq>(unit);
}
void EffectProcessor::SetBypassed(bool value) { bypassed = value; }
void EffectProcessor::Process(float* stereo, std::size_t frames) {
    if ((frames && !stereo) || frames > std::numeric_limits<std::size_t>::max() / 2) throw FormatError("Invalid effect output buffer");
    if (!frames || bypassed) return;
    processed = true;
    if (sidechainEnabled) {
        prepareSidechain(frames);
        ProcessWithSidechain(stereo, frames, mixedSidechain.data(), 2);
        return;
    }
    if (!bypassed) std::visit([&](auto& processor) { processor.Process(stereo, frames); }, unit);
}
void EffectProcessor::prepareSidechain(std::size_t frames) {
    if (sidechains.empty()) throw FormatError("Compressor requires a sidechain signal");
    mixedSidechain.assign(frames * 2, 0);
    for (const auto& source : sidechains) {
        const auto& signal = source->GetSamples(frames);
        for (std::size_t index = 0; index < signal.size(); ++index) mixedSidechain[index] += signal[index];
    }
}
void EffectProcessor::ProcessWithSidechain(float* stereo, std::size_t frames, const float* sidechain, std::size_t channels) {
    const auto processor = std::get_if<Audio::Compressor>(&unit);
    if (!sidechainEnabled) throw FormatError("Compressor sidechain is disabled");
    if (!processor) throw FormatError("Effect does not accept an external sidechain");
    if (frames && (!stereo || !sidechain)) throw FormatError("Missing sidechain audio buffer");
    if (!channels || channels > 32) throw FormatError("Invalid sidechain channel count");
    if (!bypassed) processor->ProcessWithSidechain(stereo, frames, sidechain, channels);
}
}
