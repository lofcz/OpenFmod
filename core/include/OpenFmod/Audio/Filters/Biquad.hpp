#ifndef OPENFMOD_AUDIO_FILTERS_BIQUAD_HPP
#define OPENFMOD_AUDIO_FILTERS_BIQUAD_HPP
#include <array>
#include <cstddef>
#include <cstdint>
namespace OpenFmod::Audio {
using BiquadCoefficients = std::array<float, 5>;
BiquadCoefficients DesignPassFilter(float sampleRate, float frequency, float quality, bool highPass);
BiquadCoefficients DesignPassFilterAtAngle(float angle, float quality, bool highPass);
class Biquad {
public:
    void Configure(const BiquadCoefficients& coefficients, std::uint32_t rampFrames = 0);
    void Reset();
    void Process(float* input, std::size_t channels);
    std::array<float, 2> Process(std::array<float, 2> input);
    // Whole blocks. The results equal those of single frames bit for bit.
    // One filter after the other on interleaved stereo.
    static void ProcessChain(Biquad& first, Biquad& second, float* stereo, std::size_t frames);
    // Two filters beside each other: stereo of the first, then of the second.
    static void ProcessPair(Biquad& first, Biquad& second, float* quads, std::size_t frames);
    void ProcessStereo(float* stereo, std::size_t frames);
private:
    BiquadCoefficients coefficients{1, 0, 0, 0, 0};
    BiquadCoefficients target{1, 0, 0, 0, 0};
    BiquadCoefficients step{};
    std::array<std::array<float, 2>, 8> memory{};
    std::uint32_t remaining{};
};
}
#endif
