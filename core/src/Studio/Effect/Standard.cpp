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
            filter.Configure(Audio::DesignPassFilter(rate, values[0], values[1], kind == HighPass), rampFrames);
            break;
        case SimpleLow:
            read(1);
            filter.Configure(Audio::DesignEqualizerFilter(rate, {Audio::FilterType::LowPass6, values[0]}), rampFrames);
            break;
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
            dry = 1 - wet;
            frequency = kind == Chorus ? values[1] : values[2];
            depth = std::clamp(kind == Chorus ? values[2] / 100.f : values[1], 0.f, 1.f);
            delay = rate * (kind == Chorus ? .018f : .002f);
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
    distance = std::max(distance, 1.f);
    const auto whole = static_cast<std::size_t>(distance);
    const auto fraction = distance - whole;
    const auto index = (position + line.size() - whole * stride) % line.size() + channel;
    const auto previous = (index + line.size() - stride) % line.size();
    return line[index] + fraction * (line[previous] - line[index]);
}

float StandardEffect::modulation(float p) const {
    const float duty = std::clamp(values[4] + .5f * values[3], .001f, .999f);
    const float linear = p < duty ? p / duty : (1 - p) / (1 - duty);
    const float sine = .5f - .5f * std::cos(.5f * tau * linear);
    const float wave = sine + (linear - sine) * values[2];
    return 1 - depth * (wave + (float(p < duty) - wave) * values[5]);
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
                    signal[c] = sample * modulation(cycle(float(phase) + values[6] + values[7] * c / channels));
                    break;
                case Echo: {
                    const float echo = delayed(delay, c);
                    line[position + c] = Audio::FlushSubnormal(sample + depth * echo);
                    signal[c] = dry * sample + wet * echo;
                    break;
                }
                case Flange: case Chorus: {
                    const float angle = tau * (float(phase) + .25f * (c % 2));
                    const float first = delayed(delay * (1 + depth * std::sin(angle)), c);
                    const float second = kind == Chorus ? delayed(delay * (1 + depth * std::cos(angle)), c) : first;
                    line[position + c] = sample;
                    signal[c] = dry * sample + wet * .5f * (first + second);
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
