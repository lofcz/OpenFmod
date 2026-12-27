#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
namespace {
void writeU32Le(std::string& buffer, std::size_t pos, std::uint32_t value) {
    buffer[pos + 0] = static_cast<char>(value & 0xFFu);
    buffer[pos + 1] = static_cast<char>((value >> 8) & 0xFFu);
    buffer[pos + 2] = static_cast<char>((value >> 16) & 0xFFu);
    buffer[pos + 3] = static_cast<char>((value >> 24) & 0xFFu);
}

void appendU32Le(std::string& buffer, std::uint32_t value) {
    buffer.push_back(static_cast<char>(value & 0xFFu));
    buffer.push_back(static_cast<char>((value >> 8) & 0xFFu));
    buffer.push_back(static_cast<char>((value >> 16) & 0xFFu));
    buffer.push_back(static_cast<char>((value >> 24) & 0xFFu));
}

struct SndRangeEntry {
    std::size_t ElemPos{};
    std::size_t Offset{};
    std::size_t Size{};
};
}

std::string PatchBankSnd(std::string_view bankBytes, std::size_t bankIndex, std::string_view replacementFsb5) {
    const auto replacementBank = Sound::ReadBank(replacementFsb5);
    const auto container = ReadContainer(bankBytes);
    const auto& project = container.Require("LIST", "PROJ");
    const auto& sndhChunk = project.Require("SNDH");
    const auto& sndChunk = container.Require("SND ");

    Binary::Reader ranges(sndhChunk.Data(bankBytes));
    std::vector<SndRangeEntry> entries;
    if (ranges.Remaining()) {
        std::size_t previousEnd = sndChunk.Offset;
        for (const auto element : ranges.Elements(8)) {
            Binary::Reader range(element);
            const auto offset = static_cast<std::size_t>(range.Unsigned(4));
            const auto size = static_cast<std::size_t>(range.Unsigned(4));
            if (offset < previousEnd || offset < sndChunk.Offset
                || offset - sndChunk.Offset > sndChunk.Size
                || size > sndChunk.Size - (offset - sndChunk.Offset)) {
                throw FormatError("Invalid embedded sound bank range");
            }
            if (offset > bankBytes.size() || size > bankBytes.size() - offset) {
                throw FormatError("Embedded sound bank outside source bytes");
            }
            const auto elemPos = static_cast<std::size_t>(element.data() - bankBytes.data());
            entries.push_back(SndRangeEntry{elemPos, offset, size});
            previousEnd = offset + size;
        }
    }
    ranges.Finish();

    if (bankIndex >= entries.size()) {
        throw FormatError("Sound bank index out of range: " + std::to_string(bankIndex));
    }

    // Verify all WAV entries referencing `bankIndex` remain within the replacement sample count.
    for (const auto& child : project.Children) {
        if (child.Id != "LIST" || child.Form != "WAVS") continue;
        child.ValidateCount(bankBytes);
        for (const auto& wavChunk : child.Children) {
            if (wavChunk.Id == "LCNT") continue;
            if (wavChunk.Id != "WAV ") throw FormatError("Unexpected wave collection entry");
            Binary::Reader reader(wavChunk.Data(bankBytes));
            static_cast<void>(ReadGuid(reader));
            const auto size = static_cast<std::size_t>(reader.Unsigned(2));
            Binary::Reader fields(reader.Read(size));
            reader.Finish();
            const auto wavBankIndex = static_cast<std::uint32_t>(fields.Unsigned(4));
            const auto wavSampleIndex = static_cast<std::uint32_t>(fields.Unsigned(4));
            static_cast<void>(fields.Unsigned(4));
            fields.Finish();
            if (wavBankIndex == bankIndex && wavSampleIndex >= replacementBank.Samples.size()) {
                throw FormatError("Replacement FSB5 has fewer samples than referenced by bank waves");
            }
        }
        break;
    }

    // Rebuild SND payload with 32-byte aligned FSB5 sub-banks relative to file offset 0.
    // Note: SND's start offset (`sndChunk.Offset`) does not move regardless of whether
    // `SND ` precedes or follows `LIST/PROJ`, so patching SNDH before splicing SND is exact.
    std::string newSndPayload;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> newRanges;
    newRanges.reserve(entries.size());

    constexpr std::size_t kAlign = 32;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::size_t currentFileOffset = sndChunk.Offset + newSndPayload.size();
        const std::size_t remainder = currentFileOffset % kAlign;
        if (remainder != 0) {
            newSndPayload.append(kAlign - remainder, '\0');
        }
        const std::size_t subOffset = sndChunk.Offset + newSndPayload.size();
        const std::string_view subBytes = (i == bankIndex)
            ? replacementFsb5
            : bankBytes.substr(entries[i].Offset, entries[i].Size);
        if (subOffset > std::numeric_limits<std::uint32_t>::max()
            || subBytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            throw FormatError("Patched sound bank exceeds 4 GiB RIFF limit");
        }
        newRanges.emplace_back(static_cast<std::uint32_t>(subOffset), static_cast<std::uint32_t>(subBytes.size()));
        newSndPayload.append(subBytes);
    }

    if (newSndPayload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Patched SND chunk exceeds 4 GiB RIFF limit");
    }

    std::string output(bankBytes);
    // 1. Update SNDH entries in-place before splicing SND.
    for (std::size_t i = 0; i < entries.size(); ++i) {
        writeU32Le(output, entries[i].ElemPos, newRanges[i].first);
        writeU32Le(output, entries[i].ElemPos + 4, newRanges[i].second);
    }

    // 2. Build replacement SND chunk with RIFF 2-byte alignment padding.
    std::string newSndChunk;
    newSndChunk.reserve(8 + newSndPayload.size() + 1);
    newSndChunk.append("SND ", 4);
    appendU32Le(newSndChunk, static_cast<std::uint32_t>(newSndPayload.size()));
    newSndChunk.append(newSndPayload);
    if (newSndPayload.size() & 1u) newSndChunk.push_back('\0');

    const std::size_t oldSndStart = sndChunk.Offset - 8;
    const std::size_t oldSndEnd = sndChunk.Offset + sndChunk.Size + (sndChunk.Size & 1u);
    if (oldSndEnd > output.size()) throw FormatError("Original SND chunk outside bank bytes");
    output.replace(oldSndStart, oldSndEnd - oldSndStart, newSndChunk);

    // 3. Update outer RIFF chunk size.
    if (output.size() < 8 || output.size() - 8 > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Patched bank exceeds 4 GiB RIFF limit");
    }
    writeU32Le(output, 4, static_cast<std::uint32_t>(output.size() - 8));

    // 4. Verify patched bank parses cleanly.
    const auto verified = ReadContainer(output);
    static_cast<void>(ReadSources(output, verified));
    return output;
}
}
