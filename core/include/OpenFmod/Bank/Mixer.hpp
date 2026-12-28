#ifndef OPENFMOD_BANK_MIXER_HPP
#define OPENFMOD_BANK_MIXER_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include "OpenFmod/Studio/Modulation/Model.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>
// What DocumentEditor takes to edit effects, buses, VCAs, snapshots and modulators.
namespace OpenFmod::Bank {
// A place in the signal chain of a bus.
struct EffectPlace {
    Guid Bus{};
    bool AfterFader = false;
    std::optional<std::size_t> Index; // On its side of the fader. Unset: last.
};
// The effects, sends and sidechains of a bus in the order of the signal.
struct EffectChain {
    std::vector<Guid> BeforeFader;
    std::vector<Guid> AfterFader;
};
struct EffectChanges {
    std::optional<bool> Bypassed;
    std::map<std::string, float> Parameters; // By name or number, see Effects.hpp.
};
struct SendChanges {
    std::optional<Guid> Return; // The return bus it feeds.
    std::optional<float> LevelDecibels;
};
struct SidechainChanges {
    std::optional<std::vector<Guid>> Compressors; // Those that listen to it.
    std::optional<float> LevelDecibels; // From FEV 136 on.
};
struct BusSpec {
    Guid Parent{}; // A bus of the mixer, or the master track or a track of an event.
    bool Return = false; // Fed by sends. In the mixer alone.
    std::string Name; // Within bus:/, for buses of the mixer.
    std::vector<Guid> Children; // Buses and events that play into it from now on.
    std::optional<Guid> Id;
};
struct VolumeControlChanges {
    std::optional<float> VolumeDecibels;
    std::optional<std::vector<Guid>> Buses;
};
struct SnapshotChanges {
    std::optional<bool> Blending; // Adds to the levels instead of overriding them.
    std::optional<float> IntensityPercent;
    std::optional<std::int32_t> Priority; // Higher ones are applied later, over the others.
};
struct SnapshotEntry {
    Guid Target{};
    std::uint32_t Property{};
    float Value{}; // As the property has it: decibels, hertz, percent.
};
// Levels and amounts of a volume are decibels, others percent of the range of
// the property's curve. A seek speed is that of a parameter, from FEV 143 on.
using ModulatorSettings = std::variant<Studio::Envelope, Studio::RandomModulation, Studio::EnvelopeFollower, Studio::Oscillator, Studio::SeekModulation>;
struct ModulatorSpec {
    Guid Target{};
    std::uint32_t Property{};
    ModulatorSettings Settings;
    std::vector<Guid> Sidechains; // Of a follower: what it listens to.
    std::optional<Guid> Id;
};
}
#endif
