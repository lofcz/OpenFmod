#ifndef OPENFMOD_STUDIO_EFFECT_PROCESSOR_HPP
#define OPENFMOD_STUDIO_EFFECT_PROCESSOR_HPP
#include "OpenFmod/Studio/Effect/Configuration.hpp"
#include "OpenFmod/Studio/Effect/Standard.hpp"
#include "OpenFmod/Audio/Dynamics/SignalTap.hpp"
#include <memory>
#include <optional>
#include "OpenFmod/Audio/Spatial/MixMatrix.hpp"
#include "OpenFmod/Audio/Processing/IAudioTransform.hpp"
namespace OpenFmod::Studio {
class EffectProcessor final : public Audio::IAudioProcessor, public Audio::IAudioTransform {
public:
    EffectProcessor(const Effect& effect, std::uint32_t sampleRate);
    void SetParameter(std::size_t index, EffectParameter value, std::uint32_t rampFrames = 0);
    // How long an automated change takes: FMOD 2.1.7 moves the filters of these
    // effects over many frames once they run. Other settings apply at once.
    std::uint32_t AutomationRamp() const;
    void SetBypassed(bool value);
    void SetPannerBlend(float value);
    void SetEventMaximumDistance(float distance);
    float PannerGain() const { return bypassed ? 1.f : pannerGain; }
    void SetSidechains(std::vector<std::shared_ptr<Audio::SignalTap>> sources);
    void Process(float* stereo, std::size_t frames) override;
    bool Remembers() const override { return !std::holds_alternative<Audio::Panner>(unit); }
    bool Settles() const override;
    // As in FMOD only panners and faders count, not filters or dynamics.
    float Audibility() const override;
    void Skip(std::size_t frames) override { if (const auto panner = std::get_if<Audio::Panner>(&unit); panner && !bypassed) panner->Skip(frames); }
    Audio::SpeakerMode GetOutputLayout(Audio::SpeakerMode input) const override;
    void Process(const float* input, float* output, std::size_t frames, Audio::SpeakerMode inputLayout) override;
    void ProcessWithSidechain(float* stereo, std::size_t frames, const float* sidechain, std::size_t channels);
private:
    struct PassThrough {
        void Process(float*, std::size_t) {}
    };
    using Unit = std::variant<Audio::Compressor, Audio::Reverb, Audio::Panner, Audio::ThreeBandEq, Audio::MultibandEq, StandardEffect, PassThrough>;
    void setParameter(std::size_t index, EffectParameter value, std::uint32_t rampFrames, bool applyOverrides);
    void prepareSidechain(std::size_t frames);
    static Unit create(const Effect& effect, std::uint32_t sampleRate);
    std::vector<EffectParameter> parameters;
    Unit unit;
    std::optional<Audio::MixMatrix> downmix;
    Audio::SpeakerMode downmixLayout{Audio::SpeakerMode::Stereo};
    bool bypassed{};
    bool processed{};
    std::optional<float> pannerBlend;
    std::optional<float> eventMaximumDistance;
    float pannerGain{1};
    bool sidechainEnabled{};
    std::vector<std::shared_ptr<Audio::SignalTap>> sidechains;
    std::vector<float> mixedSidechain;
};
}
#endif
