#ifndef OPENFMOD_BANK_EFFECTS_HPP
#define OPENFMOD_BANK_EFFECTS_HPP
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank {
// FMOD's built-in effects as banks store them: the numbers of their types and
// the names, ranges and defaults of their parameters.
enum class ParameterKind : std::uint32_t { Float = 0, Integer = 1, Boolean = 2, Data = 3 };
struct EffectParameterInfo {
    std::string Name; // Empty: known by its place alone and not to be edited.
    ParameterKind Kind{};
    float Minimum{};
    float Maximum{};
    float Default{};
};
struct EffectInfo {
    std::string Name;
    std::uint32_t Type{};
    // Whether all parameters are known well enough to make one from nothing.
    bool CanCreate{};
    std::vector<EffectParameterInfo> Parameters;
};
struct EffectParameterValue {
    std::string Name; // Its number when it has no name.
    float Value{};
};
const std::vector<EffectInfo>& GetEffects();
// A spatializer and a panner are the same effect set up in different ways;
// this returns the spatializer for their common type.
const EffectInfo* FindEffect(std::uint32_t type);
const EffectInfo* FindEffect(std::string_view name);
// By name, or by a number written out.
std::optional<std::uint32_t> FindEffectParameter(const EffectInfo& effect, std::string_view name);
}
#endif
