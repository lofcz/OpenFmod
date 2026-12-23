#ifndef OPENFMOD_STUDIO_PLAYBACK_CONTROLS_HPP
#define OPENFMOD_STUDIO_PLAYBACK_CONTROLS_HPP
#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include "OpenFmod/Studio/Playback/IPlayback.hpp"
namespace OpenFmod::Studio {
class InstrumentControls {
public:
    InstrumentControls(const Library& library, const Instrument& model, const AutomationBindings& bindings, const std::function<float()>& random);
    void Update(const AutomationInput& input, double milliseconds);
    float Get(std::uint32_t id) const;
    // Where to begin: an instrument may move its start by a share of the length,
    // which a random modulator usually spreads over the whole clip.
    SoundStart Begin(SoundStart start) const;
    float GetGain() const;
    float GetPitch(const AutomationInput& input) const;
    void Release(double milliseconds);
    bool IsFinished(double milliseconds) const;
    bool HasEnvelope() const;
private:
    static std::map<std::uint32_t, float> baseProperties(const Instrument& model);
    PropertySet properties;
    Bank::Guid autoPitchParameter;
    float parameterMinimum{};
    float autoPitchMaximum{};
    float autoPitchMinimum{};
    bool envelope{};
    mutable std::optional<std::pair<float, float>> gainConversion;
    mutable std::optional<std::pair<float, float>> pitchConversion;
};
}
#endif
