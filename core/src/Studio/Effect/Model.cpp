#include "OpenFmod/Studio/Effect/Model.hpp"
#include <cmath>
namespace OpenFmod::Studio {
namespace {
EffectParameter readParameter(Binary::Reader& reader) {
    const auto type = reader.Unsigned(4);
    switch (type) {
        case 0: {
            const auto value = reader.Float();
            if (!std::isfinite(value)) throw FormatError("Nonfinite effect parameter");
            return value;
        }
        case 1: return static_cast<std::int32_t>(reader.Signed(4));
        case 2: return reader.Boolean();
        case 3: return std::string(reader.Read(reader.Compact()));
        default: throw FormatError("Unsupported effect parameter type");
    }
}
// Whether the effect is off: a flag in its header, or from FEV 146 on one in a
// chunk of its own along with levels.
bool readBypass(std::string_view bytes, const Bank::Chunk& chunk, Binary::Reader& header, bool levels) {
    if (!levels) return header.Boolean();
    Binary::Reader reader(chunk.Require("EFFB").Data(bytes));
    const auto flags = reader.Unsigned(4);
    const auto wetMix = reader.Float();
    const auto wetLevel = reader.Float();
    const auto dryLevel = reader.Float();
    const auto inputGain = reader.Float();
    reader.Finish();
    if (flags > 1 || wetMix != 100 || wetLevel != 0 || dryLevel != -80 || inputGain != 0) throw FormatError("Unsupported effect wet and dry levels");
    return flags != 0;
}
}
Effect ReadEffect(std::string_view bytes, const Bank::Chunk& chunk, bool levels) {
    const bool plugin = chunk.Form == "PEFF";
    if (chunk.Id != "LIST" || (chunk.Form != "BEFF" && !plugin) || chunk.Children.size() != (levels ? 4u : 3u)) {
        throw FormatError("Invalid effect container");
    }
    Effect result;
    Binary::Reader header(chunk.Require(plugin ? "PEFB" : "BEFB").Data(bytes));
    result.Id = Bank::ReadGuid(header);
    if (plugin) {
        result.Plugin = std::string(header.Read(header.Compact()));
        if (result.Plugin.empty()) throw FormatError("Plugin effect has no identifier");
        header.Read(header.Compact()); // Its name.
    } else {
        result.Type = static_cast<std::uint32_t>(header.Unsigned(4));
        if (result.Type >= 38) throw FormatError("Invalid built-in effect type");
    }
    result.LegacyBypass = readBypass(bytes, chunk, header, levels);
    header.Finish();
    Binary::Reader reader(chunk.Require("PMEF").Data(bytes));
    const auto count = reader.Unsigned(4);
    if (count > reader.Remaining() / 5) throw FormatError("Truncated effect parameters");
    result.Parameters.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t index = 0; index < count; ++index) result.Parameters.push_back(readParameter(reader));
    result.ParameterFlag = reader.Boolean();
    reader.Finish();
    result.Properties = ReadProperties(bytes, chunk.Require("LIST", "PRPS"));
    return result;
}
Send ReadSend(std::string_view bytes, const Bank::Chunk& chunk, bool levels) {
    if (chunk.Id != "LIST" || chunk.Form != "SEFF" || chunk.Children.size() != (levels ? 3u : 2u))
        throw FormatError("Invalid send effect container");
    Binary::Reader reader(chunk.Require("SEFB").Data(bytes));
    Send result;
    result.Id = Bank::ReadGuid(reader);
    result.ReturnBus = Bank::ReadGuid(reader);
    result.GainDecibels = reader.Float();
    result.Bypassed = readBypass(bytes, chunk, reader, levels);
    reader.Finish();
    if (!std::isfinite(result.GainDecibels)) throw FormatError("Nonfinite send gain");
    result.Properties = ReadProperties(bytes, chunk.Require("LIST", "PRPS"));
    return result;
}
Sidechain ReadSidechain(std::string_view bytes, const Bank::Chunk& chunk, bool levels) {
    if (chunk.Id != "LIST" || chunk.Form != "SCFF" || chunk.Children.size() != (levels ? 3u : 2u)) {
        throw FormatError("Invalid sidechain container");
    }
    Binary::Reader reader(chunk.Require("SCEF").Data(bytes));
    Sidechain result;
    result.Id = Bank::ReadGuid(reader);
    result.LegacyFlag = reader.Boolean();
    result.Effects = Bank::ReadGuids(reader);
    result.Followers = Bank::ReadGuids(reader);
    result.GainDecibels = reader.Float();
    reader.Finish();
    if (levels) {
        Binary::Reader none(std::string_view{});
        if (readBypass(bytes, chunk, none, true)) throw FormatError("Unsupported bypassed sidechain");
    }
    if (!std::isfinite(result.GainDecibels)) throw FormatError("Nonfinite sidechain gain");
    result.Properties = ReadProperties(bytes, chunk.Require("LIST", "PRPS"));
    return result;
}

}
