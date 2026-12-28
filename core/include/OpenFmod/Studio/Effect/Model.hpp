#ifndef OPENFMOD_STUDIO_EFFECT_MODEL_HPP
#define OPENFMOD_STUDIO_EFFECT_MODEL_HPP
#include "OpenFmod/Studio/Modulation/Property.hpp"
#include <variant>
namespace OpenFmod::Studio {
using EffectParameter = std::variant<float, std::int32_t, bool, std::string>;
struct Effect {
    Bank::Guid Id{};
    // Identifies an effect that is not one of FMOD's own. Nothing here can run
    // it, so it lets sound through unchanged.
    std::string Plugin;
    std::uint32_t Type{};
    bool LegacyBypass{};
    bool ParameterFlag{};
    std::vector<EffectParameter> Parameters;
    std::map<std::uint32_t, Property> Properties;
};
struct Send {
    Bank::Guid Id{};
    Bank::Guid ReturnBus{};
    float GainDecibels{};
    bool Bypassed{};
    std::map<std::uint32_t, Property> Properties;
};
// `levels`: as from FEV 146 on, see Format::HasEffectLevels.
Send ReadSend(std::string_view bytes, const Bank::Chunk& chunk, bool levels = false);
struct Sidechain {
    Bank::Guid Id{};
    bool LegacyFlag{};
    std::vector<Bank::Guid> Effects;
    std::vector<Bank::Guid> Followers;
    float GainDecibels{};
    std::map<std::uint32_t, Property> Properties;
};
Sidechain ReadSidechain(std::string_view bytes, const Bank::Chunk& chunk, bool levels = false);
Effect ReadEffect(std::string_view bytes, const Bank::Chunk& chunk, bool levels = false);
}
#endif
