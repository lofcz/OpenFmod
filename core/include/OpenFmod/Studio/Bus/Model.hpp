#ifndef OPENFMOD_STUDIO_BUS_MODEL_HPP
#define OPENFMOD_STUDIO_BUS_MODEL_HPP
#include "OpenFmod/Studio/Bus/Routing.hpp"
#include "OpenFmod/Studio/Bus/Controls.hpp"
#include <limits>
namespace OpenFmod::Studio {
enum class BusKind { Input, Group, Master, Return };
struct BusEffect {
    Bank::Guid Id{};
    std::uint32_t ChannelLayout{};
};
struct Bus {
    Bank::Guid Id{};
    BusKind Kind{};
    Studio::Routing Routing;
    std::uint32_t Flags{};
    std::uint32_t ChannelLayout{};
    std::vector<BusEffect> PreEffects;
    std::vector<BusEffect> PostEffects;
    MixControls Levels;
    std::int32_t MaximumInstances{std::numeric_limits<std::int32_t>::max()};
    std::int32_t StealingMode{};
    std::int32_t ChannelIndex{};
    std::uint32_t ChannelOrder{};
    std::map<std::uint32_t, Property> Properties;
};
// `narrow`: one byte of flags and no port type, as up to FEV 139.
Bus ReadBus(std::string_view bytes, const Bank::Chunk& chunk, bool narrow = false);
}
#endif
