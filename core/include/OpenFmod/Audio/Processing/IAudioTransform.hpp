#ifndef OPENFMOD_AUDIO_IAUDIOTRANSFORM_HPP
#define OPENFMOD_AUDIO_IAUDIOTRANSFORM_HPP
#include "OpenFmod/Audio/Spatial/Speakers.hpp"
namespace OpenFmod::Audio {
class IAudioTransform {
public:
    virtual ~IAudioTransform() = default;
    // Whether what comes out depends on what went in before. This and Settles
    // are asked once, when the transform joins a bus.
    virtual bool Remembers() const { return true; }
    // One that remembers only until its output has died away, as a filter does.
    virtual bool Settles() const { return !Remembers(); }
    // What it leaves of the level of a sound, for ranking voices.
    virtual float Audibility() const { return 1; }
    // Runs settings that are under way on through silence. Only one that does
    // not remember is asked to.
    virtual void Skip(std::size_t) {}
    virtual SpeakerMode GetOutputLayout(SpeakerMode input) const = 0;
    virtual void Process(const float* input, float* output, std::size_t frames, SpeakerMode inputLayout) = 0;
};
}
#endif
