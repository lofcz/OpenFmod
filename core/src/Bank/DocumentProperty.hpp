#ifndef OPENFMOD_BANK_DOCUMENTPROPERTY_HPP
#define OPENFMOD_BANK_DOCUMENTPROPERTY_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include "OpenFmod/Studio/Modulation/Mapping.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank::Detail {
// How FMOD's own banks set up a property that curves, modulators and
// snapshots act on, and the mapping that all its uses share.
struct PropertySetup {
    std::uint16_t Resolution{};
    std::uint16_t ValueType{}; // 1: a volume in decibels.
    Guid Mapping{};
    std::vector<Studio::MappingPoint> Points;
};
constexpr std::uint32_t EffectProperties = 1000; // Those of effects count from here.
constexpr std::uint32_t IntensityProperty = 3; // Of a snapshot.
constexpr std::uint32_t CursorProperty = 2; // Of a parameter: its value as it moves.
// A panner that is no spatializer stands for a type of its own here: FMOD
// Studio keeps other mappings for it.
constexpr std::uint32_t StereoPanner = 0x1001b;
// Added to the type of a modulator that acts on a volume.
constexpr std::uint32_t VolumeModulator = 0x10000;
// Properties by the collection of their owner, for effects and modulators also
// by their type. Nothing for one that is not known.
std::optional<PropertySetup> FindSetup(std::string_view form, std::uint32_t type, std::uint32_t property);
std::optional<std::uint32_t> FindPropertyNumber(std::string_view form, std::uint32_t type, std::string_view name);
std::string PropertyName(std::string_view form, std::uint32_t type, std::uint32_t property); // Its number when it has no name.
// The one property of a parameter: its mapping spans the parameter's range.
PropertySetup CursorSetup(const Guid& parameter, float minimum, float maximum);
// A level in decibels, or an error outside of -80 to 10.
float CheckedLevel(float decibels);
std::string EncodeMapping(const std::vector<Studio::MappingPoint>& points);
}
#endif
