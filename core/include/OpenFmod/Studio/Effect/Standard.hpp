#pragma once
#include "OpenFmod/Audio/Filters/Biquad.hpp"
#include "OpenFmod/Studio/Effect/Model.hpp"

namespace OpenFmod::Studio {
// State belongs to an instantiated signal chain, including the filter history,
// detector envelope and the delay ring. Prototype instances hold no samples.
class StandardEffect {
public:
    StandardEffect(const Effect& effect, std::uint32_t rate);
    void Configure(const std::vector<EffectParameter>& values, std::uint32_t rampFrames = 0);
    void Process(float* signal, std::size_t frames, std::size_t channels = 2);
    bool IsPassFilter() const { return kind == LowPass || kind == HighPass; }
    float FaderGain() const { return kind == Fader ? dry : 1; }
    bool IsFilter() const { return kind == LowPass || kind == HighPass || kind == SimpleLow || kind == SimpleHigh; }
private:
    enum Kind : std::uint32_t {
        LowPass = 3, HighPass = 5, Echo = 6, Fader = 7, Flange = 8, Distortion = 9,
        Limiter = 11, PitchShift = 13, Chorus = 14, SimpleLow = 20, Tremolo = 22, SimpleHigh = 26,
        LoudnessMeter = 30
    };
    float delayed(float distance, std::size_t channel) const;
    float modulation(float phase) const;
    Kind kind;
    std::uint32_t rate;
    std::array<float, 8> values{}, envelope{};
    Audio::Biquad filter, second;
    std::vector<float> line;
    std::size_t position{}, stride{};
    float delay{}, dry{}, wet{}, frequency{}, depth{}, sweep{}, release{}, ceiling{};
    double phase{};
};
}
