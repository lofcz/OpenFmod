#include "OpenFmod/Bank/Sources.hpp"
namespace OpenFmod::Bank {
const Sound::Sample& Sources::Require(const Guid& id) const {
    const auto found = Waves.find(id);
    if (found == Waves.end()) throw FormatError("Unknown wave identity");
    const auto& wave = found->second;
    return Banks.at(wave.BankIndex).Samples.at(wave.SampleIndex);
}
std::vector<SoundRange> ReadSoundRanges(std::string_view bytes, const Chunk& container) {
    std::vector<SoundRange> result;
    Binary::Reader ranges(container.Require("LIST", "PROJ").Require("SNDH").Data(bytes));
    if (!ranges.Remaining()) return result;
    std::size_t previousEnd = 0;
    for (const auto element : ranges.Elements(8)) {
        Binary::Reader range(element);
        const auto offset = static_cast<std::size_t>(range.Unsigned(4));
        const auto size = static_cast<std::size_t>(range.Unsigned(4));
        std::size_t chunk = 0;
        for (; chunk < container.Children.size(); ++chunk) {
            const auto& data = container.Children[chunk];
            if (data.Id == "SND " && offset >= data.Offset && offset - data.Offset <= data.Size
                && size <= data.Size - (offset - data.Offset)) break;
        }
        if (chunk == container.Children.size() || offset < previousEnd) {
            throw FormatError("Invalid embedded sound bank range");
        }
        result.push_back({offset, size, chunk});
        previousEnd = offset + size;
    }
    ranges.Finish();
    return result;
}
Sources ReadSources(std::string_view bytes, const Chunk& container) {
    Sources result;
    const auto& project = container.Require("LIST", "PROJ");
    for (const auto& range : ReadSoundRanges(bytes, container)) {
        result.Banks.push_back(Sound::ReadBank(bytes.substr(range.Offset, range.Size)));
    }
    const auto& collection = project.Require("LIST", "WAVS");
    collection.ValidateCount(bytes);
    for (const auto& chunk : collection.Children) {
        if (chunk.Id == "LCNT") continue;
        if (chunk.Id != "WAV ") throw FormatError("Unexpected wave collection entry");
        Binary::Reader reader(chunk.Data(bytes));
        const auto id = ReadGuid(reader);
        const auto size = static_cast<std::size_t>(reader.Unsigned(2));
        Binary::Reader fields(reader.Read(size));
        reader.Finish();
        Wave wave;
        wave.BankIndex = static_cast<std::uint32_t>(fields.Unsigned(4));
        wave.SampleIndex = static_cast<std::uint32_t>(fields.Unsigned(4));
        const auto mode = fields.Unsigned(4);
        fields.Finish();
        if (mode > 2) throw FormatError("Unsupported wave loading mode");
        wave.Mode = static_cast<LoadingMode>(mode);
        if (wave.BankIndex >= result.Banks.size() || wave.SampleIndex >= result.Banks[wave.BankIndex].Samples.size()) {
            throw FormatError("Wave references a missing sound bank or sample");
        }
        if (!result.Waves.emplace(id, wave).second) throw FormatError("Duplicate wave identity");
    }
    for (const auto& chunk : project.Children) if (chunk.Id == "STBL") result.Table = ReadAudioTable(chunk.Data(bytes));
    for (const auto& entry : result.Table.Entries) {
        if (result.Table.SoundBank >= result.Banks.size() || entry.Sample >= result.Banks[result.Table.SoundBank].Samples.size()) {
            throw FormatError("Audio table references a missing sound bank or sample");
        }
    }
    return result;
}
}
