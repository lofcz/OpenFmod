#include "OpenFmod/Studio/Instrument/Definition.hpp"
#include <cmath>
namespace OpenFmod::Studio {
InstrumentDefinition ReadInstrumentDefinition(std::string_view type, std::string_view bytes) {
    Binary::Reader reader(bytes);
    InstrumentDefinition result;
    result.Id = Bank::ReadGuid(reader);
    if (type == "WAIB") {
        // An unassigned wave still occupies its weighted playlist slot.
        // Finish that layer without looking up a sample or losing its siblings.
        const auto wave = Bank::ReadGuid(reader);
        if (wave == Bank::Guid{}) result.Source = SilenceInstrument{};
        else result.Source = WaveInstrument{wave};
    } else if (type == "MUIB") {
        result.Source = MultiInstrument{};
    } else if (type == "SPIB") {
        ScatterSettings scatter;
        scatter.MaxVoices = static_cast<std::uint32_t>(reader.Unsigned(4));
        scatter.Unknown = static_cast<std::uint32_t>(reader.Unsigned(4));
        scatter.MinimumIntervalSeconds = reader.Float();
        scatter.MaximumIntervalSeconds = reader.Float();
        scatter.Mode = static_cast<std::uint32_t>(reader.Unsigned(4));
        scatter.SpawnRate = reader.Float();
        scatter.MinimumDistance = reader.Float();
        scatter.MaximumDistance = reader.Float();
        if (!std::isfinite(scatter.MinimumIntervalSeconds) || !std::isfinite(scatter.MaximumIntervalSeconds) ||
            scatter.MinimumIntervalSeconds < 0 || scatter.MinimumIntervalSeconds > scatter.MaximumIntervalSeconds ||
            !scatter.MaxVoices || !std::isfinite(scatter.SpawnRate) || scatter.SpawnRate < 0 ||
            !std::isfinite(scatter.MinimumDistance) || !std::isfinite(scatter.MaximumDistance)) throw FormatError("Invalid scatter instrument settings");
        result.Source = MultiInstrument{scatter};
    } else if (type == "SLNB") {
        const auto duration = reader.Float();
        if (!std::isfinite(duration)) throw FormatError("Invalid silence duration");
        result.Source = SilenceInstrument{duration};
    } else if (type == "EVIB") {
        EventInstrument source;
        source.Event = Bank::ReadGuid(reader);
        source.SnapshotIntensity = reader.Float();
        if (!std::isfinite(source.SnapshotIntensity)) throw FormatError("Nonfinite nested snapshot intensity");
        for (const auto entryBytes : reader.Elements(24)) {
            Binary::Reader entry(entryBytes);
            ParameterOverride parameter;
            parameter.PropertyId = static_cast<std::uint32_t>(entry.Unsigned(4));
            parameter.Parameter = Bank::ReadGuid(entry);
            parameter.Value = entry.Float();
            if (!std::isfinite(parameter.Value)) throw FormatError("Nonfinite event instrument parameter");
            source.Parameters.push_back(parameter);
        }
        result.Source = std::move(source);
    } else if (type == "PRIB") {
        const auto length = reader.Compact();
        result.Source = ProgrammerInstrument{std::string(reader.Read(length))};
    } else if (type == "CMDB") {
        CommandInstrument source;
        source.Type = static_cast<std::uint32_t>(reader.Unsigned(4));
        source.Target = Bank::ReadGuid(reader);
        source.Value = reader.Float();
        if (!std::isfinite(source.Value)) throw FormatError("Nonfinite command instrument value");
        result.Source = source;
    } else {
        throw FormatError("Unsupported instrument definition: " + std::string(type));
    }
    reader.Finish();
    return result;
}
}
