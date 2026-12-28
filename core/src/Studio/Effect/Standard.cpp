#include "OpenFmod/Studio/Effect/Standard.hpp"
#include "OpenFmod/Studio/Levels.hpp"
#include "OpenFmod/Audio/Filters/EqualizerDesign.hpp"
#include "OpenFmod/Audio/Signal/Precision.hpp"
#include <algorithm>
#include <cmath>
#include <string>

namespace OpenFmod::Studio {
namespace {
constexpr float tau = 6.28318530718f;
float cycle(float position) { return position - std::floor(position); }
}

StandardEffect::StandardEffect(const Effect& effect, std::uint32_t rate)
    : kind(static_cast<Kind>(effect.Type)), rate(rate) {
    if (!rate) throw FormatError("Invalid effect sample rate");
    Configure(effect.Parameters);
}

void StandardEffect::Configure(const std::vector<EffectParameter>& parameters, std::uint32_t rampFrames) {
    const auto read = [&](std::size_t count) {
        if (parameters.size() != count) throw FormatError("Incorrect effect parameter count");
        for (std::size_t i = 0; i < count; ++i) {
            if (kind == Fader && i == 1) continue; // Overall gain metadata
            if (kind == Limiter && i == 3 && std::holds_alternative<bool>(parameters[i])) {
                values[i] = std::get<bool>(parameters[i]);
                continue;
            }
            const auto number = std::get_if<float>(&parameters[i]);
            if (!number || !std::isfinite(*number)) throw FormatError("Invalid effect parameter");
            values[i] = *number;
        }
    };
    switch (kind) {
        case LowPass: case HighPass:
            read(2);
            if (kind == HighPass) filter.Configure(Audio::DesignPassFilter(rate, values[0], values[1], true), rampFrames);
            else {
                // A fourth-order Butterworth filter whose stages share the resonance.
                filter.Configure(Audio::DesignPassFilter(rate, values[0], values[1] * .5411961f, false), rampFrames);
                second.Configure(Audio::DesignPassFilter(rate, values[0], values[1] * 1.306563f, false), rampFrames);
            }
            break;
        case SimpleLow:
        {
            read(1);
            // Two equal resistor-capacitor stages. Above rate / pi they open in a
            // straight line and let everything pass at 22 kHz.
            const auto cutoff = std::clamp(values[0], 10.f, 22000.f);
            const auto angle = tau * cutoff / rate;
            const auto corner = 2 * rate / tau;
            const auto pass = cutoff >= 22000.f ? 1.f : angle < 2 ? angle / (1 + angle)
                : 2 / 3.f + (cutoff - corner) / (22000.f - corner) / 3;
            filter.Configure({pass, 0, 0, pass - 1, 0}, rampFrames);
            second.Configure({pass, 0, 0, pass - 1, 0}, rampFrames);
            break;
        }
        case SimpleHigh: {
            read(1);
            // One resistor and one capacitor; measured with FMOD 2.1.5 at 200 Hz to 5 kHz.
            const auto keep = 1 / (1 + tau * std::max(values[0], 0.f) / rate);
            if (values[0] <= 0.f || keep >= 1.f) {
                filter.Configure({1, 0, 0, 0, 0}, rampFrames);
                break;
            }
            filter.Configure({keep, -keep, 0, -keep, 0}, rampFrames);
            break;
        }
        case Echo:
            read(4);
            delay = std::clamp(values[0], 1.f, 5000.f) * rate / 1000.f;
            depth = std::clamp(values[1] / 100.f, 0.f, 1.f);
            dry = VolumeGain(values[2]);
            wet = VolumeGain(values[3]);
            break;
        case Fader:
            read(2);
            dry = VolumeGain(values[0]);
            break;
        case Chorus: case Flange:
            read(3);
            wet = std::clamp(values[0] / 100.f, 0.f, 1.f);
            dry = kind == Chorus ? 1 / (1 + .5f * wet) : 1 - wet;
            frequency = kind == Chorus ? values[1] : values[2];
            depth = std::clamp(kind == Chorus ? values[2] / 100.f : values[1], 0.f, 1.f);
            // The line holds twice this: the longest sweep, 100 or 20 ms. A
            // sweep grows with the square of its depth.
            delay = rate * (kind == Chorus ? .05f : .01f);
            sweep = 2 * delay * depth * depth;
            break;
        case Distortion:
            read(1);
            depth = std::clamp(values[0], 0.f, .999f);
            depth = 2 * depth / (1 - depth);
            break;
        case Limiter:
            read(4);
            release = std::exp(-1000.f / (rate * std::max(1.f, values[0])));
            ceiling = VolumeGain(values[1]);
            dry = VolumeGain(values[2]);
            break;
        case PitchShift:
            read(4);
            delay = std::clamp(values[1], 128.f, 8192.f);
            frequency = (1 - std::clamp(values[0], .5f, 2.f)) * rate / delay;
            break;
        case Tremolo:
            read(8);
            frequency = values[0];
            depth = std::clamp(values[1], 0.f, 1.f);
            break;
        // Measures the signal for tools and passes it on unchanged.
        case LoudnessMeter: break;
        default: throw FormatError("Unsupported effect processor: " + std::to_string(kind));
    }
}

// Linear interpolation allows fractional delay offsets during modulation.
float StandardEffect::delayed(float distance, std::size_t channel) const {
    const auto whole = static_cast<std::size_t>(distance);
    const auto fraction = distance - whole;
    const auto index = (position + line.size() - whole * stride) % line.size() + channel;
    const auto previous = (index + line.size() - stride) % line.size();
    return line[index] + fraction * (line[previous] - line[index]);
}

// A triangle that starts at its lowest level. Skew moves its peak, duty widens
// it or its pause, square steepens its flanks and shape rounds it to a sine.
float StandardEffect::modulation(float p) const {
    const float peak = std::clamp(.5f + .5f * values[3], .001f, .999f);
    float level = p < peak ? p / peak : (1 - p) / (1 - peak);
    const float duty = std::clamp(values[4], .001f, .999f);
    level = duty < .5f ? std::max(0.f, 1 - (1 - level) / (2 * duty)) : std::min(1.f, level / (2 - 2 * duty));
    const float flank = 1 - std::clamp(values[5], 0.f, .999f);
    level = std::clamp((level - .5f) / flank + .5f, 0.f, 1.f);
    const float sine = .5f - .5f * std::cos(.5f * tau * level);
    return 1 - depth * (1 - level - (sine - level) * values[2]);
}

void StandardEffect::Process(float* signal, std::size_t frames, std::size_t channels) {
    if (!channels || channels > 8) throw FormatError("Invalid effect channel layout");
    if (kind == LoudnessMeter) return;
    if (delay > 0) {
        const auto size = (std::size_t(std::ceil(delay * 2)) + 4) * channels;
        if (stride != channels || line.size() < size) {
            line.assign(size, 0);
            stride = channels;
            position = 0;
        }
    }
    for (std::size_t frame = 0; frame < frames; ++frame, signal += channels) {
        if (kind == LowPass || kind == HighPass || kind == SimpleLow || kind == SimpleHigh) {
            filter.Process(signal, channels);
            if (kind == LowPass || kind == SimpleLow) second.Process(signal, channels);
            continue;
        }
        float peak = 0;
        if (kind == Limiter && values[3])
            for (std::size_t c = 0; c < channels; ++c) peak = std::max(peak, std::abs(signal[c] * dry));
        for (std::size_t c = 0; c < channels; ++c) {
            const auto sample = signal[c];
            switch (kind) {
                case Fader: signal[c] = sample * dry; break;
                case Distortion: signal[c] = (1 + depth) * sample / (1 + depth * std::abs(sample)); break;
                case Limiter: {
                    envelope[c] = std::max(values[3] ? peak : std::abs(sample * dry), envelope[c] * release);
                    signal[c] = sample * dry * (envelope[c] > ceiling ? ceiling / envelope[c] : 1);
                    break;
                }
                case Tremolo:
                    signal[c] = sample * modulation(cycle(float(phase) + values[6]
                        + (channels > 1 ? values[7] * (.25f - .5f * c / (channels - 1)) : 0)));
                    break;
                case Echo: {
                    const float echo = delayed(std::max(delay, 1.f), c);
                    line[position + c] = Audio::FlushSubnormal(sample + depth * echo);
                    signal[c] = dry * sample + wet * echo;
                    break;
                }
                case Flange: case Chorus: {
                    // The channels of a chorus take its three voices in turn. Each
                    // starts a quarter turn after the last and joins as the mix rises.
                    const auto voice = kind == Chorus ? c % 3 : 0;
                    const float swept = .5f - .5f * std::cos(tau * (float(phase) + .25f * voice));
                    line[position + c] = sample;
                    const float level = kind == Flange ? wet
                        : dry * std::clamp(voice ? 4 * wet - 1 - voice : 2 * wet, 0.f, 1.f);
                    signal[c] = dry * sample + level * delayed(sweep * swept, c);
                    break;
                }
                case PitchShift: {
                    // Crossfade two sliding read heads half a window apart.
                    const float p = float(phase), q = cycle(p + .5f);
                    const float weight = .5f - .5f * std::cos(tau * p);
                    line[position + c] = sample;
                    signal[c] = frequency == 0 ? sample :
                        weight * delayed(1 + p * delay, c) + (1 - weight) * delayed(1 + q * delay, c);
                    break;
                }
                default: break;
            }
        }
        if (delay > 0) position = (position + channels) % line.size();
        phase += double(frequency) / rate;
        phase -= std::floor(phase);
    }
}
}
