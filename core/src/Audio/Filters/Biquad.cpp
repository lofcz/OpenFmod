#include "OpenFmod/Audio/Signal/Precision.hpp"
#include "OpenFmod/Audio/Signal/Simd.hpp"
#include "OpenFmod/Audio/Filters/Biquad.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Audio {
BiquadCoefficients DesignPassFilter(float sampleRate, float frequency, float quality, bool highPass) {
    if (!std::isfinite(sampleRate) || sampleRate <= 0 || !std::isfinite(frequency)
        || !std::isfinite(quality) || quality <= 0) throw FormatError("Invalid pass filter settings");
    frequency = std::min(std::clamp(frequency, 10.0f, 22000.0f), sampleRate * 0.49f);
    const float angle = frequency * 6.2831853071795864769f / sampleRate;
    return DesignPassFilterAtAngle(angle, quality, highPass);
}
BiquadCoefficients DesignPassFilterAtAngle(float angle, float quality, bool highPass) {
    if (!std::isfinite(angle) || angle <= 0 || angle >= 3.14159265358979323846f
        || !std::isfinite(quality) || quality <= 0) throw FormatError("Invalid normalized pass filter settings");
    const float cosine = std::cos(angle);
    const float alpha = std::sin(angle) * (0.5f / quality);
    const float scale = 1 / (1 + alpha);
    const float middle = highPass ? -(1 + cosine) * scale : (1 - cosine) * scale;
    const float edge = middle * (highPass ? -0.5f : 0.5f);
    return {edge, middle, edge, -2 * cosine * scale, (1 - alpha) * scale};
}
void Biquad::Configure(const BiquadCoefficients& values, std::uint32_t rampFrames) {
    for (float value : values) {
        if (!std::isfinite(value)) throw FormatError("Nonfinite filter coefficient");
    }
    target = values;
    remaining = rampFrames;
    if (!remaining) coefficients = target;
    else {
        for (std::size_t index = 0; index < step.size(); ++index) {
            step[index] = (target[index] - coefficients[index]) / remaining;
        }
    }
}
void Biquad::Reset() { memory = {}; }
std::array<float, 2> Biquad::Process(std::array<float, 2> input) {
    Process(input.data(), input.size());
    return input;
}
void Biquad::Process(float* input, std::size_t channels) {
    if (!input || !channels || channels > memory.size()) throw FormatError("Invalid filter channel buffer");
    if (remaining) {
        --remaining;
        if (!remaining) coefficients = target;
        else {
            for (std::size_t index = 0; index < step.size(); ++index) coefficients[index] += step[index];
        }
    }
    for (std::size_t channel = 0; channel < channels; ++channel) {
        auto& state = memory[channel];
        const float current = input[channel] - state[0] * coefficients[3] - state[1] * coefficients[4];
        input[channel] = current * coefficients[0] + state[0] * coefficients[1] + state[1] * coefficients[2];
        state[1] = state[0];
        state[0] = FlushSubnormal(current);
    }
}
#ifdef OPENFMOD_SSE2
namespace {
// Two stereo filters side by side in one register: {a left, a right, b left, b right}.
struct Lanes {
    __m128 b0, b1, b2, a1, a2, near, far;
    __m128 operator()(__m128 input) {
        const auto current = _mm_sub_ps(_mm_sub_ps(input, _mm_mul_ps(near, a1)), _mm_mul_ps(far, a2));
        const auto output = _mm_add_ps(_mm_add_ps(_mm_mul_ps(current, b0), _mm_mul_ps(near, b1)), _mm_mul_ps(far, b2));
        far = near;
        near = FlushSubnormal(current);
        return output;
    }
};
template <class TMemory>
Lanes gather(const BiquadCoefficients& a, const TMemory& x, const BiquadCoefficients& b, const TMemory& y) {
    const auto both = [&](std::size_t i) { return _mm_setr_ps(a[i], a[i], b[i], b[i]); };
    const auto state = [&](std::size_t i) { return _mm_setr_ps(x[0][i], x[1][i], y[0][i], y[1][i]); };
    return {both(0), both(1), both(2), both(3), both(4), state(0), state(1)};
}
template <class TMemory>
void scatter(const Lanes& lanes, TMemory& x, TMemory& y) {
    alignas(16) float near[4], far[4];
    _mm_store_ps(near, lanes.near);
    _mm_store_ps(far, lanes.far);
    for (std::size_t channel = 0; channel < 2; ++channel) {
        x[channel] = {near[channel], far[channel]};
        y[channel] = {near[channel + 2], far[channel + 2]};
    }
}
__m128 loadStereo(const float* from) { return _mm_loadl_pi(_mm_setzero_ps(), reinterpret_cast<const __m64*>(from)); }
}
#endif
void Biquad::ProcessStereo(float* stereo, std::size_t frames) {
    if (frames && !stereo) throw FormatError("Invalid filter channel buffer");
    std::size_t frame = 0;
    for (; frame < frames && remaining; ++frame) Process(stereo + 2 * frame, 2);
#ifdef OPENFMOD_SSE2
    if (frame == frames) return;
    auto lanes = gather(coefficients, memory, coefficients, memory);
    for (; frame < frames; ++frame) _mm_storel_pi(reinterpret_cast<__m64*>(stereo + 2 * frame), lanes(loadStereo(stereo + 2 * frame)));
    auto unused = memory;
    scatter(lanes, memory, unused);
#else
    for (; frame < frames; ++frame) Process(stereo + 2 * frame, 2);
#endif
}
void Biquad::ProcessPair(Biquad& first, Biquad& second, float* quads, std::size_t frames) {
    if (frames && !quads) throw FormatError("Invalid filter channel buffer");
    std::size_t frame = 0;
    const auto single = [&] {
        first.Process(quads + 4 * frame, 2);
        second.Process(quads + 4 * frame + 2, 2);
    };
    for (; frame < frames && (first.remaining || second.remaining); ++frame) single();
#ifdef OPENFMOD_SSE2
    if (frame == frames) return;
    auto lanes = gather(first.coefficients, first.memory, second.coefficients, second.memory);
    for (; frame < frames; ++frame) _mm_storeu_ps(quads + 4 * frame, lanes(_mm_loadu_ps(quads + 4 * frame)));
    scatter(lanes, first.memory, second.memory);
#else
    for (; frame < frames; ++frame) single();
#endif
}
void Biquad::ProcessChain(Biquad& first, Biquad& second, float* stereo, std::size_t frames) {
    if (frames && !stereo) throw FormatError("Invalid filter channel buffer");
#ifdef OPENFMOD_SSE2
    if (frames > 1 && !first.remaining && !second.remaining) {
        // The second filter runs one frame behind the first.
        first.Process(stereo, 2);
        auto lanes = gather(first.coefficients, first.memory, second.coefficients, second.memory);
        auto between = loadStereo(stereo);
        for (std::size_t frame = 1; frame < frames; ++frame) {
            const auto output = lanes(_mm_movelh_ps(loadStereo(stereo + 2 * frame), between));
            between = output;
            _mm_storeh_pi(reinterpret_cast<__m64*>(stereo + 2 * (frame - 1)), output);
        }
        scatter(lanes, first.memory, second.memory);
        _mm_storel_pi(reinterpret_cast<__m64*>(stereo + 2 * (frames - 1)), between);
        second.Process(stereo + 2 * (frames - 1), 2);
        return;
    }
#endif
    first.ProcessStereo(stereo, frames);
    second.ProcessStereo(stereo, frames);
}
}
