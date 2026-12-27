#ifndef OPENFMOD_AUDIO_REVERB_REVERB_HPP
#define OPENFMOD_AUDIO_REVERB_REVERB_HPP
#include "OpenFmod/Audio/Delay/Line.hpp"
#include "OpenFmod/Audio/Filters/Biquad.hpp"
#include "OpenFmod/Audio/Processing/IAudioProcessor.hpp"
#include "OpenFmod/Audio/Reverb/Settings.hpp"
#include <array>
#include <tuple>
namespace OpenFmod::Audio {
class Reverb final : public IAudioProcessor {
public:
    Reverb(std::uint32_t rate, ReverbSettings settings = {});
    void Configure(ReverbSettings settings);
    void Reset();
    void Process(float* stereo, std::size_t frames) override;
    void Process(float* samples, std::size_t frames, std::size_t channels);
private:
    void configure();
    float filterInput(float input, float fraction);
    // Stereo while no setting slides, with the results of the general way.
    void processSteady(float* stereo, std::size_t frames);
    void processMuted(float* stereo, std::size_t frames);
    std::array<float, 8> reverberate(float input, float fraction, std::size_t channels);
    std::uint32_t rate;
    ReverbSettings settings;
    DelayLine predelay;
    DelayLine earlySpread;
    std::vector<DelayLine> diffusers;
    std::vector<DelayLine> feedback;
    struct Parameters {
        std::array<std::size_t, 9> inputDelays{};
        std::array<std::size_t, 7> earlyDelays{};
        std::array<std::size_t, 2> diffuserDelays{};
        std::array<std::size_t, 8> feedbackDelays{};
        std::array<std::size_t, 8> outputDelays{};
        std::array<float, 8> feedbackGains{};
        std::array<float, 8> damping{};
        float lowpass{};
        float diffusion{};
        float normalization{};
        float earlyGain{};
        float lateGain{};
        float dryGain{};
        BiquadCoefficients lowShelf{};
        bool lowShelfEnabled{};
        bool operator==(const Parameters& other) const {
            return std::tie(inputDelays, earlyDelays, diffuserDelays, feedbackDelays, outputDelays, feedbackGains, damping, lowpass, diffusion, normalization, earlyGain, lateGain, dryGain, lowShelf, lowShelfEnabled)
                == std::tie(other.inputDelays, other.earlyDelays, other.diffuserDelays, other.feedbackDelays, other.outputDelays, other.feedbackGains, other.damping, other.lowpass, other.diffusion, other.normalization, other.earlyGain, other.lateGain, other.dryGain, other.lowShelf, other.lowShelfEnabled);
        }
    } parameters, previous;
    // Something may still sound behind the predelay.
    bool ringing{};
    std::array<float, 8> filtered{};
    Biquad shelf;
    std::array<float, 2> lowpassState{};
};
}
#endif
