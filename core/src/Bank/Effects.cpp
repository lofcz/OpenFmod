#include "OpenFmod/Bank/Effects.hpp"
#include <algorithm>
#include <limits>
namespace OpenFmod::Bank {
namespace {
EffectParameterInfo number(const char* name, float minimum, float maximum, float value) { return {name, ParameterKind::Float, minimum, maximum, value}; }
EffectParameterInfo whole(const char* name, float minimum, float maximum, float value) { return {name, ParameterKind::Integer, minimum, maximum, value}; }
EffectParameterInfo flag(const char* name, bool value) { return {name, ParameterKind::Boolean, 0, 1, value ? 1.0f : 0.0f}; }
EffectParameterInfo data() { return {{}, ParameterKind::Data, 0, 0, 0}; }
std::vector<EffectParameterInfo> panner(bool spatial) {
    constexpr float unbounded = 1e19f;
    return {whole("mode", 0, 2, spatial ? 2 : 1), number("stereo_position", -100, 100, 0), number("direction", -180, 180, 0),
        number("extent", 0, 360, 360), number("rotation", -180, 180, 0), number("lfe_level_db", -80, 20, 0),
        whole("stereo_mode", 0, 1, 1), number("stereo_separation", -180, 180, 60), number("stereo_axis", -180, 180, 0),
        whole("enabled_speakers", 0, 4095, 4095), data(), whole("rolloff", 0, 4, 0), number("min_distance", 0, unbounded, 1),
        number("max_distance", 0, unbounded, 20), whole("extent_mode", 0, 2, 0), number("sound_size", 0, unbounded, 0), number("min_extent", 0, 360, 0),
        number("pan_blend", 0, 1, spatial ? 1 : 0), whole("lfe_upmix", 0, 1, 0), data(), whole("speaker_mode", 0, 8, 3), number("height_blend", -1, 1, 0),
        data(), flag("override_range", !spatial)};
}
std::vector<EffectParameterInfo> equalizer() {
    constexpr float frequencies[]{40, 330, 1300, 4000, 11000};
    std::vector<EffectParameterInfo> result;
    for (std::size_t band = 0; band < 5; ++band) {
        const auto suffix = std::string("_") + static_cast<char>('a' + band);
        result.push_back(whole(("filter" + suffix).c_str(), 0, 12, 0));
        result.push_back(number(("frequency" + suffix).c_str(), 20, 22000, frequencies[band]));
        result.push_back(number(("quality" + suffix).c_str(), 0.1f, 10, 0.707f));
        result.push_back(number(("gain" + suffix + "_db").c_str(), -30, 30, 0));
    }
    return result;
}
std::vector<EffectParameterInfo> channelMix() {
    std::vector<EffectParameterInfo> result{whole("output_grouping", 0, 6, 0)};
    for (int channel = 0; channel < 32; ++channel) result.push_back(number(("gain_" + std::to_string(channel) + "_db").c_str(), -80, 10, 0));
    for (int channel = 0; channel < 32; ++channel) result.push_back(whole(("output_" + std::to_string(channel)).c_str(), 0, 31, static_cast<float>(channel)));
    return result;
}
std::vector<EffectParameterInfo> delays() {
    std::vector<EffectParameterInfo> result;
    for (int channel = 0; channel < 16; ++channel) result.push_back(number(("delay_" + std::to_string(channel) + "_ms").c_str(), 0, 10000, 0));
    result.push_back(number("max_delay_ms", 0, 10000, 10));
    return result;
}
}
const std::vector<EffectInfo>& GetEffects() {
    // Parameters stand in the order of FMOD's documented effect parameters.
    static const std::vector<EffectInfo> effects{
        {"lowpass", 3, true, {number("cutoff", 10, 22000, 5000), number("resonance", 1, 10, 1)}},
        {"it_lowpass", 4, false, {number("cutoff", 1, 22000, 5000), number("resonance", 0, 127, 1)}},
        {"highpass", 5, true, {number("cutoff", 10, 22000, 5000), number("resonance", 1, 10, 1)}},
        {"echo", 6, true, {number("delay_ms", 10, 5000, 500), number("feedback", 0, 100, 50), number("dry_db", -80, 10, 0), number("wet_db", -80, 10, 0)}},
        {"gain", 7, true, {number("gain_db", -80, 10, 0), data()}},
        {"flange", 8, true, {number("mix", 0, 100, 50), number("depth", 0.01f, 1, 1), number("rate", 0, 20, 0.1f)}},
        {"distortion", 9, true, {number("level", 0, 1, 0.5f)}},
        {"normalize", 10, false, {number("fade_ms", 0, 20000, 5000), number("threshold", 0, 1, 0.1f), number("max_gain", 1, 100000, 20)}},
        {"limiter", 11, true, {number("release_ms", 1, 1000, 10), number("ceiling_db", -12, 0, 0), number("maximizer_gain_db", 0, 12, 0), flag("linked", true)}},
        {"parametric_eq", 12, true, {number("center", 20, 22000, 8000), number("bandwidth", 0.2f, 5, 1), number("gain_db", -30, 30, 0)}},
        {"pitch_shifter", 13, true, {number("pitch", 0.5f, 2, 1), number("fft_size", 256, 4096, 1024), number("overlap", 1, 32, 4), number("max_channels", 0, 16, 0)}},
        {"chorus", 14, true, {number("mix", 0, 100, 50), number("rate", 0, 20, 0.8f), number("depth", 0, 100, 3)}},
        {"it_echo", 17, false, {number("mix", 0, 100, 50), number("feedback", 0, 100, 50), number("left_delay_ms", 1, 2000, 500), number("right_delay_ms", 1, 2000, 500), number("pan_delay", 0, 1, 0)}},
        {"compressor", 18, true, {number("threshold_db", -60, 0, 0), number("ratio", 1, 50, 2.5f), number("attack_ms", 0.1f, 500, 20), number("release_ms", 10, 5000, 100), number("makeup_gain_db", -30, 30, 0), data(), flag("linked", true)}},
        {"reverb", 19, true, {number("decay_ms", 100, 20000, 1500), number("early_delay_ms", 0, 300, 20), number("late_delay_ms", 0, 100, 40),
            number("hf_reference", 20, 20000, 5000), number("hf_decay", 10, 100, 50), number("diffusion", 0, 100, 50), number("density", 0, 100, 50),
            number("low_shelf_frequency", 20, 1000, 250), number("low_shelf_gain_db", -36, 12, 0), number("high_cut", 20, 20000, 20000), number("early_late_mix", 0, 100, 50),
            number("wet_db", -80, 10, -6), number("dry_db", -80, 10, 0)}},
        {"simple_lowpass", 20, true, {number("cutoff", 10, 22000, 5000)}},
        {"delay", 21, false, delays()},
        {"tremolo", 22, true, {number("frequency", 0.1f, 20, 5), number("depth", 0, 1, 1), number("shape", 0, 1, 0), number("skew", -1, 1, 0), number("duty", 0, 1, 0.5f), number("square", 0, 1, 0), number("phase", 0, 1, 0), number("spread", -1, 1, 0)}},
        {"simple_highpass", 26, true, {number("cutoff", 10, 22000, 1000)}},
        {"spatializer", 27, true, panner(true)},
        {"panner", 27, true, panner(false)},
        {"three_eq", 28, true, {number("low_db", -80, 10, 0), number("mid_db", -80, 10, 0), number("high_db", -80, 10, 0), number("low_crossover", 10, 22000, 400), number("high_crossover", 10, 22000, 4000), whole("slope", 0, 2, 1)}},
        {"loudness_meter", 30, false, {whole("", 0, 0, 0), data(), data()}},
        {"convolution_reverb", 32, false, {data(), number("wet_db", -80, 10, 0), number("dry_db", -80, 10, 0), flag("linked", true)}},
        {"channel_mix", 33, false, channelMix()},
        {"multiband_eq", 36, true, equalizer()},
    };
    return effects;
}
const EffectInfo* FindEffect(std::uint32_t type) {
    const auto& effects = GetEffects();
    const auto found = std::find_if(effects.begin(), effects.end(), [&](const auto& effect) { return effect.Type == type; });
    return found == effects.end() ? nullptr : &*found;
}
const EffectInfo* FindEffect(std::string_view name) {
    const auto& effects = GetEffects();
    const auto found = std::find_if(effects.begin(), effects.end(), [&](const auto& effect) { return effect.Name == name; });
    return found == effects.end() ? nullptr : &*found;
}
std::optional<std::uint32_t> FindEffectParameter(const EffectInfo& effect, std::string_view name) {
    if (name.empty()) return std::nullopt;
    for (std::size_t index = 0; index < effect.Parameters.size(); ++index) if (effect.Parameters[index].Name == name) return static_cast<std::uint32_t>(index);
    std::uint32_t result = 0;
    for (const char digit : name) {
        if (digit < '0' || digit > '9' || result > 1000) return std::nullopt;
        result = result * 10 + static_cast<std::uint32_t>(digit - '0');
    }
    return result;
}
}
