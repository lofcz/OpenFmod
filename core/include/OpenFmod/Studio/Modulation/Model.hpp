#ifndef OPENFMOD_STUDIO_MODULATION_MODEL_HPP
#define OPENFMOD_STUDIO_MODULATION_MODEL_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include <variant>
namespace OpenFmod::Studio {
struct Envelope {
    float Initial{};
    float Peak{};
    float Sustain{};
    float Final{};
    float AttackMilliseconds{};
    float HoldMilliseconds{};
    float DecayMilliseconds{};
    float ReleaseMilliseconds{};
    std::array<float, 3> Curvature{};
};
struct RandomModulation {
    float Amount{};
};
struct EnvelopeFollower {
    float Amount{};
    float MinimumDecibels{};
    float MaximumDecibels{};
    float AttackMilliseconds{};
    float ReleaseMilliseconds{};
    bool RootMeanSquare{};
};
struct Oscillator {
    std::uint32_t Waveform{}, Sync{};
    float Rate{}, Depth{}, Phase{}, Direction{};
    std::uint32_t Seed{};
};
// From FEV 143 on this holds the seek speeds of a parameter. Loading a project
// moves them back into the parameter.
struct SeekModulation {
    bool Asymmetric{};
    float AscendingSpeed{};
    float DescendingSpeed{};
};
struct Modulation {
    Bank::Guid Id{};
    Bank::Guid Owner{};
    std::uint32_t PropertyId{};
    std::uint32_t ValueMode{};
    std::variant<Envelope, RandomModulation, EnvelopeFollower, Oscillator, SeekModulation> Parameters;
};
// `clock`: the header names a clock source, as from FEV 144 on.
Modulation ReadModulation(std::string_view bytes, bool clock = false);
}
#endif
