#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include <limits>
namespace OpenFmod::Bank {
namespace {
constexpr std::size_t kAlign = 32;

void writeU32Le(std::string& buffer, std::size_t pos, std::size_t value) {
    if (value > std::numeric_limits<std::uint32_t>::max()) throw FormatError("Patched bank exceeds 4 GiB RIFF limit");
    for (std::size_t i = 0; i < 4; ++i) buffer[pos + i] = static_cast<char>((value >> (i * 8)) & 0xFFu);
}

std::size_t beginChunk(std::string& out, std::string_view id) {
    out.append(id);
    out.append(4, '\0');
    return out.size();
}

// `source` is the chunk being rewritten: an odd one passes its own pad byte on.
void endChunk(std::string& out, std::size_t start, std::string_view bytes = {}, const Chunk* source = nullptr) {
    const std::size_t size = out.size() - start;
    writeU32Le(out, start - 4, size);
    if (size & 1u) out.push_back(source && (source->Size & 1u) ? bytes[source->Offset + source->Size] : '\0');
}

void appendAligned(std::string& out, std::string_view fsb) {
    out.append((kAlign - out.size() % kAlign) % kAlign, '\0');
    out.append(fsb);
}

std::string soundHeader(std::size_t count) {
    if (count > 0x3FFFFFFFu) throw FormatError("Too many embedded sound banks");
    const auto header = static_cast<std::uint32_t>(count << 1 | 1u);
    std::string result;
    const auto append = [&](std::uint32_t value) {
        result.push_back(static_cast<char>(value & 0xFFu));
        result.push_back(static_cast<char>(value >> 8 & 0xFFu));
    };
    append(header < 0x8000u ? header : (header & 0x7FFFu) | 0x8000u);
    if (header >= 0x8000u) append(header >> 15);
    append(8);
    result.append(count * 8, '\0');
    return result;
}

void renumberWaves(std::string& bytes, const Chunk& project, const SoundPatch& patch) {
    const auto& waves = project.Require("LIST", "WAVS");
    waves.ValidateCount(bytes);
    for (const auto& chunk : waves.Children) {
        if (chunk.Id == "LCNT") continue;
        if (chunk.Id != "WAV ") throw FormatError("Unexpected wave collection entry");
        Binary::Reader reader(chunk.Data(bytes));
        const auto id = ReadGuid(reader);
        static_cast<void>(reader.Unsigned(2));
        const auto bank = static_cast<std::size_t>(reader.Unsigned(4));
        const auto position = chunk.Offset + reader.Position();
        const auto sample = static_cast<std::size_t>(reader.Unsigned(4));
        const auto map = patch.Samples.find(bank);
        if (map == patch.Samples.end()) continue;
        if (sample >= map->second.size() || !map->second[sample]) {
            throw FormatError("Cannot remove sample " + std::to_string(sample) + " of sound bank "
                + std::to_string(bank) + ": wave " + FormatGuid(id) + " uses it");
        }
        writeU32Le(bytes, position, *map->second[sample]);
    }
    for (const auto& chunk : project.Children) {
        if (chunk.Id != "STBL") continue;
        auto table = ReadAudioTable(chunk.Data(bytes));
        const auto map = patch.Samples.find(table.SoundBank);
        if (table.Entries.empty() || map == patch.Samples.end()) continue;
        for (auto& entry : table.Entries) {
            if (entry.Sample >= map->second.size() || !map->second[entry.Sample]) {
                throw FormatError("Cannot remove sample " + std::to_string(entry.Sample) + " of sound bank "
                    + std::to_string(table.SoundBank) + ": the audio table uses it");
            }
            entry.Sample = *map->second[entry.Sample];
        }
        bytes.replace(chunk.Offset, chunk.Size, WriteAudioTable(table));
    }
}
}

std::string PatchSounds(std::string_view bankBytes, const SoundPatch& patch) {
    const auto container = ReadContainer(bankBytes);
    const auto& project = container.Require("LIST", "PROJ");
    const auto& header = project.Require("SNDH");
    const auto ranges = ReadSoundRanges(bankBytes, container);
    for (const auto& [index, fsb] : patch.Replaced) {
        if (index >= ranges.size()) throw FormatError("Sound bank index out of range: " + std::to_string(index));
        static_cast<void>(Sound::ReadBank(fsb));
    }
    std::string renumbered;
    if (!patch.Samples.empty()) {
        renumbered = bankBytes;
        renumberWaves(renumbered, project, patch);
        bankBytes = renumbered;
    }

    std::string output(bankBytes.substr(0, 12));
    std::size_t table = 0; // Where the new SNDH payload starts.
    std::vector<std::pair<std::size_t, std::size_t>> placed;
    placed.reserve(ranges.size() + patch.Added.size());
    const auto addBanks = [&] {
        for (const auto& fsb : patch.Added) {
            const auto start = beginChunk(output, "SND ");
            appendAligned(output, fsb);
            placed.emplace_back(output.size() - fsb.size(), fsb.size());
            endChunk(output, start);
        }
    };
    std::size_t lastSound = container.Children.size();
    for (std::size_t index = 0; index < container.Children.size(); ++index) {
        if (container.Children[index].Id == "SND ") lastSound = index;
    }

    std::size_t next = 0;
    for (std::size_t index = 0; index < container.Children.size(); ++index) {
        const auto& chunk = container.Children[index];
        const auto end = chunk.Offset + chunk.Size;
        if (&chunk == &project) {
            const auto start = beginChunk(output, chunk.Id);
            if (patch.Added.empty()) {
                table = start + (header.Offset - chunk.Offset);
                output.append(bankBytes.substr(chunk.Offset, chunk.Size));
            } else {
                output.append(bankBytes.substr(chunk.Offset, header.Offset - 8 - chunk.Offset));
                table = beginChunk(output, header.Id);
                output.append(soundHeader(ranges.size() + patch.Added.size()));
                endChunk(output, table, bankBytes, &header);
                const auto rest = header.Offset + header.Size + (header.Size & 1u);
                output.append(bankBytes.substr(rest, end - rest));
            }
            endChunk(output, start, bankBytes, &chunk);
        } else if (chunk.Id == "SND ") {
            const auto start = beginChunk(output, chunk.Id);
            auto position = chunk.Offset;
            for (; next < ranges.size() && ranges[next].Chunk == index; ++next) {
                const auto& range = ranges[next];
                const auto replaced = patch.Replaced.find(next);
                const bool isReplaced = replaced != patch.Replaced.end();
                const auto gap = bankBytes.substr(position, range.Offset - position);
                const std::string_view fsb = isReplaced ? std::string_view(replaced->second) : bankBytes.substr(range.Offset, range.Size);
                // The gap only aligns the sub-bank, so it is made anew for one that
                // moves. Anything else in it is kept.
                const bool stays = output.size() + gap.size() == range.Offset && (!isReplaced || range.Offset % kAlign == 0);
                if (stays || gap.find_first_not_of('\0') != std::string_view::npos) output.append(gap);
                if (stays) output.append(fsb);
                else appendAligned(output, fsb);
                placed.emplace_back(output.size() - fsb.size(), fsb.size());
                position = range.Offset + range.Size;
            }
            output.append(bankBytes.substr(position, end - position));
            endChunk(output, start, bankBytes, &chunk);
            if (index == lastSound) addBanks();
        } else {
            output.append(bankBytes.substr(chunk.Offset - 8, 8 + chunk.Size + (chunk.Size & 1u)));
        }
    }
    if (lastSound == container.Children.size()) addBanks();
    writeU32Le(output, 4, output.size() - 8);

    if (!placed.empty()) {
        const auto size = patch.Added.empty() ? header.Size : soundHeader(placed.size()).size();
        const std::string payload = output.substr(table, size);
        Binary::Reader reader(payload);
        std::size_t index = 0;
        for (const auto element : reader.Elements(8)) {
            const auto position = table + static_cast<std::size_t>(element.data() - payload.data());
            writeU32Le(output, position, placed[index].first);
            writeU32Le(output, position + 4, placed[index].second);
            ++index;
        }
    }
    static_cast<void>(ReadSources(output, ReadContainer(output)));
    return output;
}

std::string PatchBankSnd(std::string_view bankBytes, std::size_t bankIndex, std::string_view replacementFsb5) {
    SoundPatch patch;
    patch.Replaced.emplace(bankIndex, replacementFsb5);
    return PatchSounds(bankBytes, patch);
}
}
