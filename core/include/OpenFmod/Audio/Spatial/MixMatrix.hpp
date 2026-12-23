#ifndef OPENFMOD_AUDIO_SPATIAL_MIXMATRIX_HPP
#define OPENFMOD_AUDIO_SPATIAL_MIXMATRIX_HPP
#include "OpenFmod/Audio/Spatial/Speakers.hpp"
namespace OpenFmod::Audio {
SpeakerMode SpeakerLayout(std::size_t channels);
class MixMatrix {
public:
    MixMatrix(SpeakerMode input, SpeakerMode output);
    // How much of an input channel reaches an output channel.
    float Get(std::size_t input, std::size_t output) const;
    std::size_t GetInputChannels() const;
    std::size_t GetOutputChannels() const;
    void Add(const float* input, float* output, std::size_t frames, float gain = 1) const;
private:
    bool identity;
    std::size_t inputChannels;
    std::size_t outputChannels;
    std::vector<float> coefficients;
};
}
#endif
