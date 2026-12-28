#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <limits>
#include <unordered_set>
namespace OpenFmod::Bank {
namespace {
Guid makeDeterministicGuid(std::string_view tag, std::uint32_t index, std::uint32_t seed) {
    const std::string key = std::string(tag) + ":" + std::to_string(index) + ":" + std::to_string(seed);
    const std::uint32_t h0 = Binary::Crc32(key);
    const std::uint32_t h1 = Binary::Crc32(key + "#1");
    const std::uint32_t h2 = Binary::Crc32(key + "#2");
    const std::uint32_t h3 = Binary::Crc32(key + "#3");
    const std::uint32_t words[4]{h0 ? h0 : 1u, h1, h2, h3};
    Guid id{};
    for (std::size_t w = 0; w < 4; ++w) {
        for (std::size_t b = 0; b < 4; ++b) {
            id[w * 4 + b] = static_cast<std::uint8_t>((words[w] >> (b * 8)) & 0xFFu);
        }
    }
    return id;
}

}

std::string WriteSimpleBank(const std::vector<SimpleEventSpec>& events, const SimpleBankOptions& options) {
    if (events.empty()) throw FormatError("WriteSimpleBank requires at least one event");
    if (events.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("WriteSimpleBank event count exceeds 32-bit limit");
    }
    if (!Studio::Format{options.Version}.IsWritable()) {
        throw FormatError("WriteSimpleBank requires FEV version in [134, 143]");
    }
    if (options.MasterBusId && *options.MasterBusId == Guid{}) {
        throw FormatError("MasterBusId cannot be all zeroes");
    }

    std::unordered_set<std::string> seenPaths;
    std::vector<Sound::SampleInput> allSamples;
    std::string seedMaterial;
    for (const auto& ev : events) {
        if (ev.Path.empty()) throw FormatError("Event path cannot be empty");
        if (!seenPaths.insert(ev.Path).second) throw FormatError("Duplicate event path: " + ev.Path);
        if (ev.Samples.empty()) throw FormatError("Event has no audio samples: " + ev.Path);
        if (ev.Samples.size() > 0x3FFFFFFFu) {
            throw FormatError("Event sample count exceeds playlist limit: " + ev.Path);
        }
        if (ev.Samples.size() > std::numeric_limits<std::uint32_t>::max() - allSamples.size()) {
            throw FormatError("WriteSimpleBank total sample count exceeds 32-bit limit");
        }
        seedMaterial.append(ev.Path);
        seedMaterial.push_back('|');
        for (const auto& s : ev.Samples) allSamples.push_back(s);
    }

    // Encode all samples into a single embedded FSB5 sub-bank (bankIndex = 0).
    std::string fsb5;
    switch (options.Codec) {
    case Sound::CodecId::Vorbis:
        fsb5 = Sound::WriteFsb5Vorbis(allSamples, options.VorbisQuality);
        break;
    case Sound::CodecId::Pcm16:
        fsb5 = Sound::WriteFsb5Pcm16(allSamples);
        break;
    case Sound::CodecId::PcmFloat:
        fsb5 = Sound::WriteFsb5Float(allSamples);
        break;
    default:
        throw FormatError("WriteSimpleBank supports Vorbis, Pcm16, or PcmFloat codecs");
    }

    const std::uint32_t seed = Binary::Crc32(seedMaterial) ^ Binary::Crc32(fsb5);
    Guid bankId = options.BankId;
    if (std::all_of(bankId.begin(), bankId.end(), [](std::uint8_t b) { return b == 0; })) {
        bankId = makeDeterministicGuid("bank", 0, seed);
    }

    const Guid projectMasterBus = options.MasterBusId
        ? *options.MasterBusId
        : makeDeterministicGuid("master_bus", 0, seed);

    // Start from the empty shape that FMOD expects and add the content as edits.
    std::vector<CatalogEntry> names;
    if (options.IncludeMasterBusPath) names.push_back(CatalogEntry{projectMasterBus, "bus:/"});
    Document bank(Detail::EmptyBank(options.Version, bankId, WriteCatalog(names), fsb5));
    bank.Insert(bank.GetProject().Require("LIST", "MBSS"), 0, Detail::BusNode(bank, "MBUS", projectMasterBus, {}, 3, true));

    DocumentEditor editor(std::move(bank));
    std::uint32_t sampleIndex = 0;
    for (const auto& ev : events) {
        EventSpec spec;
        spec.Path = ev.Path;
        spec.Output = projectMasterBus;
        spec.Looped = ev.Looped;
        spec.Settings.MaximumInstances = 32;
        spec.Instrument.emplace();
        spec.Instrument->Settings.VolumeDecibels = ev.VolumeDecibels;
        spec.Instrument->Settings.PitchSemitones = ev.PitchSemitones;
        for (std::size_t k = 0; k < ev.Samples.size(); ++k) spec.Instrument->Waves.push_back({editor.AddWave(0, sampleIndex++), 1.0f});
        editor.AddEvent(spec);
    }
    return editor.Save();
}
}
