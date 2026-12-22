#ifndef OPENFMOD_STUDIO_MODULATION_INSTANCE_HPP
#define OPENFMOD_STUDIO_MODULATION_INSTANCE_HPP
#include "OpenFmod/Studio/Modulation/Runtime/EnvelopeState.hpp"
#include "OpenFmod/Studio/Modulation/Runtime/FollowerState.hpp"
#include "OpenFmod/Studio/Modulation/Runtime/RandomState.hpp"
#include "OpenFmod/Studio/Automation/Resolver.hpp"
#include <map>
#include <memory>
#include <optional>
namespace OpenFmod::Studio {
class ModulationInstance {
public:
    ModulationInstance(Modulation model, std::shared_ptr<const Mapping> mapping, bool discrete, bool angular, float random);
    ModulationValue Evaluate(double milliseconds) const;
    // Settings which automation can replace: 11 is the phase in degrees, 12
    // the amount in percent, 13 the same in decibels for a volume and 27 the
    // rate in hertz.
    std::map<std::uint32_t, float> GetProperties() const;
    void SetProperty(std::uint32_t property, float value, double milliseconds);
    // A synchronized oscillator counts its rate in beats per cycle. It starts
    // where it would be had this tempo applied from the timeline's beginning;
    // later changes of tempo and jumps on the timeline do not move its phase.
    void SetTempo(float beatsPerMinute, std::uint32_t tick, double milliseconds);
    void ProcessAudio(const float* samples, std::size_t count, double milliseconds);
    void ProcessMeter(float peak, float energy, double milliseconds);
    void Release(double milliseconds);
    bool IsFinished(double milliseconds) const;
private:
    struct OscillatorState : Oscillator {
        // Cycles completed when the rate last changed, and that time.
        double Cycles{};
        double Since{};
        std::optional<float> Tempo{};
        double Hertz() const { return !Sync ? Rate : Rate > 0 ? Tempo.value_or(0.f) / 60. / Rate : 0.; }
        void Settle(double milliseconds) {
            Cycles += (milliseconds - Since) * Hertz() / 1000.;
            Since = milliseconds;
        }
    };
    using State = std::variant<EnvelopeState, RandomState, FollowerState, OscillatorState>;
    State create(bool discrete, bool angular, float random) const;
    Modulation model;
    std::shared_ptr<const Mapping> mapping;
    State state;
    bool released{};
};
}
#endif
