#include "OpenFmod/Audio/Signal/Precision.hpp"
#include "OpenFmod/Audio/Signal/Simd.hpp"
#include "OpenFmod/Audio/Reverb/Reverb.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Audio {
namespace {
std::uint32_t requireRate(std::uint32_t rate) {
    if (rate < 8000 || rate > 384000) throw FormatError("Invalid reverb sample rate");
    return rate;
}
float blend(float from, float to, float fraction) { return from + (to - from) * fraction; }
float tap(const DelayLine& line, std::size_t from, std::size_t to, float fraction) {
    const auto value = line.Read(to - 1);
    return from == to ? value : blend(line.Read(from - 1), value, fraction);
}
}
Reverb::Reverb(std::uint32_t rate, ReverbSettings settings)
    : rate(requireRate(rate)), predelay(this->rate / 2 + 1), earlySpread(this->rate / 10 + 1) {
    settings.Validate();
    // The first block with sound brings the reverb in: its gains rise from zero,
    // its input filter starts open and its delays at those of the default settings.
    configure();
    previous = parameters;
    previous.earlyGain = previous.lateGain = 0;
    previous.lowpass = 1;
    this->settings = settings;
    configure();
    for (const auto delay : parameters.diffuserDelays) diffusers.emplace_back(delay);
    float maximum = 0.061f;
    for (std::size_t index = 0; index < 8; ++index) {
        feedback.emplace_back(static_cast<std::size_t>(maximum * rate + 1));
        maximum *= 1.3200001f;
    }
}
void Reverb::Configure(ReverbSettings value) {
    value.Validate();
    const bool wasShelfEnabled = settings.LowShelfDecibels != 0;
    const bool isShelfEnabled = value.LowShelfDecibels != 0;
    settings = value;
    configure();
    if (wasShelfEnabled != isShelfEnabled) shelf.Reset();
}
void Reverb::Reset() {
    predelay.Reset();
    earlySpread.Reset();
    for (auto& line : diffusers) line.Reset();
    for (auto& line : feedback) line.Reset();
    filtered.fill(0);
    ringing = false;
    lowpassState.fill(0);
    shelf.Reset();
    previous = parameters;
}
float Reverb::filterInput(float input, float fraction) {
    const auto lowpass = blend(previous.lowpass, parameters.lowpass, fraction);
    for (auto& state : lowpassState) {
        state = FlushSubnormal(input * lowpass + (1 - lowpass) * state);
        input = state;
    }
    if (parameters.lowShelfEnabled) input = shelf.Process({input, input})[0];
    return input;
}
std::array<float, 8> Reverb::reverberate(float input, float fraction, std::size_t channels) {
    const auto earlyGain = blend(previous.earlyGain, parameters.earlyGain, fraction);
    const auto lateGain = blend(previous.lateGain, parameters.lateGain, fraction);
    const auto normalization = blend(previous.normalization, parameters.normalization, fraction);
    const auto diffusion = blend(previous.diffusion, parameters.diffusion, fraction);
    predelay.Advance();
    predelay.Write(filterInput(input, fraction));
    auto early = tap(predelay, previous.inputDelays[0], parameters.inputDelays[0], fraction) * earlyGain;
    for (std::size_t index = 0; index < diffusers.size(); ++index) {
        auto& line = diffusers[index];
        line.Advance();
        const auto output = line.Read(parameters.diffuserDelays[index] - 1) - 0.63f * early;
        line.Write(early + 0.63f * output);
        early = output;
    }
    earlySpread.Advance();
    earlySpread.Write(early);
    std::array<float, 8> mixed{};
    for (std::size_t index = 0; index < feedback.size(); ++index) {
        auto& line = feedback[index];
        line.Advance();
        const auto returned = blend(line.Read(previous.feedbackDelays[index] - 1) * previous.feedbackGains[index],
            line.Read(parameters.feedbackDelays[index] - 1) * parameters.feedbackGains[index], fraction);
        const auto value = (returned + tap(predelay, previous.inputDelays[index + 1], parameters.inputDelays[index + 1], fraction) * lateGain) * normalization;
        const auto damping = blend(previous.damping[index], parameters.damping[index], fraction);
        filtered[index] = FlushSubnormal(value * damping + (1 - damping) * filtered[index]);
        mixed[index] = filtered[index];
    }
    for (std::size_t stride = 1; stride < mixed.size(); stride *= 2) {
        for (std::size_t block = 0; block < mixed.size(); block += stride * 2) {
            for (std::size_t index = block; index < block + stride; ++index) {
                const auto first = mixed[index];
                const auto second = mixed[index + stride];
                mixed[index] = first + diffusion * second;
                mixed[index + stride] = second - diffusion * first;
            }
        }
    }
    for (std::size_t index = 0; index < feedback.size(); ++index) feedback[index].Write(mixed[(index + 1) % 8]);
    std::array<float, 8> output{};
    for (std::size_t channel = 0; channel < channels; ++channel) {
        float earlyOutput = 0;
        float lateOutput = 0;
        for (std::size_t tapIndex = 0; tapIndex < 8 / channels; ++tapIndex) {
            const auto index = channel + tapIndex * channels;
            earlyOutput += index ? earlySpread.Read(parameters.earlyDelays[index - 1] - 1) : early;
            lateOutput += feedback[index].Read(parameters.outputDelays[index] - 1);
        }
        output[channel] = earlyOutput + lateOutput;
    }
    return output;
}
void Reverb::processMuted(float* stereo, std::size_t frames) {
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto left = stereo[frame * 2];
        const auto right = stereo[frame * 2 + 1];
        if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(0.0f + left + right)) {
            throw FormatError("Nonfinite reverb input");
        }
        if (!std::isfinite(left * parameters.dryGain + 0.0f) || !std::isfinite(right * parameters.dryGain + 0.0f)) {
            throw FormatError("Nonfinite reverb output");
        }
    }
    auto delay = predelay.Open();
    for (std::size_t frame = 0; frame < frames; ++frame, stereo += 2) {
        const auto input = 0.0f + stereo[0] + stereo[1];
        const auto filteredInput = FlushSubnormal(filterInput(input, 0));
        if (!std::isfinite(filteredInput)) throw FormatError("Nonfinite reverb output");
        delay.Advance();
        delay.Write(filteredInput);
        for (std::size_t channel = 0; channel < 2; ++channel) stereo[channel] = stereo[channel] * parameters.dryGain + 0.0f;
    }
}
#ifdef OPENFMOD_SSE2
void Reverb::processSteady(float* stereo, std::size_t frames) {
    const auto& p = parameters;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto left = stereo[frame * 2];
        const auto right = stereo[frame * 2 + 1];
        if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(0.0f + left + right)) {
            throw FormatError("Nonfinite reverb input");
        }
        if (!std::isfinite(left * p.dryGain) || !std::isfinite(right * p.dryGain)) {
            throw FormatError("Nonfinite reverb output");
        }
    }
    auto input = predelay.Open();
    auto spread = earlySpread.Open();
    DelayLine::Cells diffuse[2]{diffusers[0].Open(), diffusers[1].Open()};
    DelayLine::Cells lines[8]{feedback[0].Open(), feedback[1].Open(), feedback[2].Open(), feedback[3].Open(),
        feedback[4].Open(), feedback[5].Open(), feedback[6].Open(), feedback[7].Open()};
    const auto late = _mm_set1_ps(p.lateGain), normalization = _mm_set1_ps(p.normalization), diffusion = _mm_set1_ps(p.diffusion);
    const auto one = _mm_set1_ps(1);
    __m128 gains[2], damping[2], keep[2], state[2];
    for (std::size_t half = 0; half < 2; ++half) {
        gains[half] = _mm_loadu_ps(p.feedbackGains.data() + 4 * half);
        damping[half] = _mm_loadu_ps(p.damping.data() + 4 * half);
        keep[half] = _mm_sub_ps(one, damping[half]);
        state[half] = _mm_loadu_ps(filtered.data() + 4 * half);
    }
    bool finite = true;
    for (std::size_t frame = 0; frame < frames; ++frame, stereo += 2) {
        const auto sum = 0.0f + stereo[0] + stereo[1];
        const auto filteredInput = FlushSubnormal(filterInput(sum, 0));
        finite &= std::isfinite(filteredInput);
        input.Advance();
        input.Write(filteredInput);
        auto early = input.Read(p.inputDelays[0] - 1) * p.earlyGain;
        for (std::size_t index = 0; index < 2; ++index) {
            auto& line = diffuse[index];
            line.Advance();
            const auto output = line.Read(p.diffuserDelays[index] - 1) - 0.63f * early;
            line.Write(FlushSubnormal(early + 0.63f * output));
            early = output;
        }
        spread.Advance();
        spread.Write(FlushSubnormal(early));
        alignas(16) float returned[8], fresh[8], mixed[8];
        for (std::size_t index = 0; index < 8; ++index) {
            lines[index].Advance();
            returned[index] = lines[index].Read(p.feedbackDelays[index] - 1);
            fresh[index] = input.Read(p.inputDelays[index + 1] - 1);
        }
        for (std::size_t half = 0; half < 2; ++half) {
            const auto value = _mm_mul_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(returned + 4 * half), gains[half]),
                _mm_mul_ps(_mm_load_ps(fresh + 4 * half), late)), normalization);
            state[half] = FlushSubnormal(_mm_add_ps(_mm_mul_ps(value, damping[half]), _mm_mul_ps(keep[half], state[half])));
        }
        // Butterflies over neighbours, then pairs, then halves.
        const auto cross = [&](__m128& first, __m128& second) {
            const auto a = first, b = second;
            first = _mm_add_ps(a, _mm_mul_ps(diffusion, b));
            second = _mm_sub_ps(b, _mm_mul_ps(diffusion, a));
        };
        auto a = _mm_shuffle_ps(state[0], state[1], _MM_SHUFFLE(2, 0, 2, 0));
        auto b = _mm_shuffle_ps(state[0], state[1], _MM_SHUFFLE(3, 1, 3, 1));
        cross(a, b);
        auto c = _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0));
        auto d = _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
        cross(c, d);
        auto e = _mm_shuffle_ps(c, d, _MM_SHUFFLE(2, 0, 2, 0));
        auto f = _mm_shuffle_ps(c, d, _MM_SHUFFLE(3, 1, 3, 1));
        cross(e, f);
        _mm_store_ps(mixed, FlushSubnormal(e));
        _mm_store_ps(mixed + 4, FlushSubnormal(f));
        for (std::size_t index = 0; index < 8; ++index) lines[index].Write(mixed[(index + 1) % 8]);
        for (std::size_t channel = 0; channel < 2; ++channel) {
            float earlyOutput = 0;
            float lateOutput = 0;
            for (std::size_t index = channel; index < 8; index += 2) {
                earlyOutput += index ? spread.Read(p.earlyDelays[index - 1] - 1) : early;
                lateOutput += lines[index].Read(p.outputDelays[index] - 1);
            }
            stereo[channel] = stereo[channel] * p.dryGain + (earlyOutput + lateOutput);
            finite &= std::isfinite(stereo[channel]);
        }
    }
    if (!finite) throw FormatError("Nonfinite reverb output");
    for (std::size_t half = 0; half < 2; ++half) _mm_storeu_ps(filtered.data() + 4 * half, state[half]);
}
#endif
void Reverb::Process(float* stereo, std::size_t frames) { Process(stereo, frames, 2); }
void Reverb::Process(float* samples, std::size_t frames, std::size_t channels) {
    if (!channels || channels > 8 || (frames && !samples) || frames > std::numeric_limits<std::size_t>::max() / channels) {
        throw FormatError("Invalid reverb buffer");
    }
    // Until the first predelay write since construction or reset, all delay
    // taps and filters are zero. Never skip a tail once processing has begun.
    const auto silent = [](float x) { return x == 0 && !std::signbit(x); };
    if (frames && !predelay.HasWritten() && std::all_of(samples, samples + frames * channels, silent)) return;
    const bool willRing = ringing
        || (frames && (parameters.earlyGain != 0 || parameters.lateGain != 0 || previous.earlyGain != 0 || previous.lateGain != 0));
    if (channels == 2 && frames && previous == parameters) {
        if (!willRing) return processMuted(samples, frames);
#ifdef OPENFMOD_SSE2
        processSteady(samples, frames);
        ringing = willRing;
        return;
#endif
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        float input = 0;
        for (std::size_t channel = 0; channel < channels; ++channel) {
            const auto value = samples[frame * channels + channel];
            if (!std::isfinite(value)) throw FormatError("Nonfinite reverb input");
            input += value;
        }
        if (!std::isfinite(input)) throw FormatError("Nonfinite reverb input");
        for (std::size_t channel = 0; channel < channels; ++channel) {
            if (!std::isfinite(samples[frame * channels + channel] * parameters.dryGain)) {
                throw FormatError("Nonfinite reverb output");
            }
        }
    }
    ringing = willRing;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        float input = 0;
        for (std::size_t channel = 0; channel < channels; ++channel) input += samples[frame * channels + channel];
        const auto wet = reverberate(input, static_cast<float>(frame) / frames, channels);
        for (std::size_t channel = 0; channel < channels; ++channel) {
            auto& value = samples[frame * channels + channel];
            value = value * parameters.dryGain + wet[channel];
            if (!std::isfinite(value)) throw FormatError("Nonfinite reverb output");
        }
    }
    if (frames) previous = parameters;
}
}
