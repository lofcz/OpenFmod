#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>
namespace OpenFmod::Bank {
namespace {
void appendU(std::string& out, std::uint64_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) {
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xFFu));
    }
}

void appendF(std::string& out, float value) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite scalar in bank builder");
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    appendU(out, bits, 4);
}

void appendCompact(std::string& out, std::uint32_t value) {
    if (value < 0x8000u) {
        appendU(out, value, 2);
    } else {
        if (value > 0x7FFFFFFFu) throw FormatError("Compact integer overflow");
        appendU(out, (value & 0x7FFFu) | 0x8000u, 2);
        appendU(out, value >> 15, 2);
    }
}

void appendGuid(std::string& out, const Guid& id) {
    out.append(reinterpret_cast<const char*>(id.data()), id.size());
}

void appendGuids(std::string& out, const std::vector<Guid>& ids) {
    if (ids.empty()) {
        appendCompact(out, 0);
        return;
    }
    if (ids.size() > 0x3FFFFFFFu) throw FormatError("GUID list exceeds compact integer limit");
    appendCompact(out, (static_cast<std::uint32_t>(ids.size()) << 1) | 1u);
    appendU(out, 16, 2);
    for (const auto& id : ids) appendGuid(out, id);
}

std::string chunk(std::string_view id, std::string_view payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("RIFF chunk exceeds 4 GiB limit");
    }
    std::string out;
    out.reserve(8 + payload.size() + 1);
    out.append(id.data(), 4);
    appendU(out, payload.size(), 4);
    out.append(payload.data(), payload.size());
    if (payload.size() & 1u) out.push_back('\0');
    return out;
}

std::string emptyProps() {
    std::string lcnt;
    appendU(lcnt, 0, 4);
    return chunk("LIST", "PRPS" + chunk("LCNT", lcnt));
}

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

void appendRouting(std::string& out, const Guid& bus, std::uint32_t channelLayout = 0, std::uint32_t flags = 0) {
    appendU(out, 24, 2);
    appendGuid(out, bus);
    appendU(out, channelLayout, 4);
    appendU(out, flags, 4);
}

std::string buildMasterBus(const Guid& id, const Guid& parent = {}) {
    std::string header;
    appendGuid(header, id);
    appendRouting(header, parent, 0, 0);

    std::string values;
    appendU(values, 0, 4);           // flags (FEV >= 139: 4 bytes)
    appendU(values, 3, 4);           // channelLayout = Stereo
    appendCompact(values, 0);        // PreEffects = []
    appendCompact(values, 0);        // PostEffects = []
    // MixControls: 2B size (8), volume dB (0), pitch semitones (0), VCAs = []
    appendU(values, 8, 2);
    appendF(values, 0.0f);
    appendF(values, 0.0f);
    appendCompact(values, 0);
    appendU(values, 0x7FFFFFFFu, 4); // MaximumInstances
    appendU(values, 0, 4);           // StealingMode
    appendCompact(values, 0);        // PreEffects layouts = []
    appendCompact(values, 0);        // PostEffects layouts = []
    appendU(values, 0xFFFFFFFFu, 4); // ChannelIndex = -1
    appendU(values, 0, 4);           // ChannelOrder = 0

    return chunk("LIST", "MBUS" + chunk("MBSB", header) + chunk("BUS ", values) + emptyProps());
}

std::string buildInstSettings(const Guid& owner, const Guid& targetBus, std::int32_t loopCount,
                              float volumeDb, float pitchSemi) {
    std::string s;
    appendGuid(s, owner);
    appendF(s, volumeDb);  // prop 0: volume dB
    appendF(s, pitchSemi); // prop 1: pitch semitones
    appendU(s, static_cast<std::uint32_t>(loopCount), 4);
    appendU(s, 0, 4);      // flags
    appendF(s, 0.0f);      // prop 7
    appendF(s, 100.0f);    // prop 8: playback probability (0..100%)
    appendF(s, 0.0f);      // MinDelayMs
    appendF(s, 0.0f);      // MaxDelayMs
    appendU(s, 0, 4);      // QuantMode
    appendU(s, 0, 4);      // QuantInterval
    appendGuid(s, Guid{}); // AutoPitchParameter
    appendF(s, 0.0f);      // AutoPitchMax
    appendF(s, 0.0f);      // prop 9
    appendU(s, 32, 4);     // MaximumInstances
    appendRouting(s, targetBus, 0, 0);
    appendU(s, 0, 4);      // StealingMode
    appendU(s, 0, 4);      // SourceOffsetTicks
    appendF(s, 0.0f);      // prop 11 (start offset %)
    appendF(s, 0.0f);      // AutoPitchMin
    appendU(s, 0, 4);      // ConditionSize = 0
    return chunk("INST", s);
}

std::string buildWaveInstrument(const Guid& id, const Guid& waveId, const Guid& owner,
                                const Guid& targetBus, std::int32_t loopCount,
                                float volumeDb, float pitchSemi) {
    std::string waib;
    appendGuid(waib, id);
    appendGuid(waib, waveId);
    return chunk("LIST", "WAIT" + chunk("WAIB", waib)
        + buildInstSettings(owner, targetBus, loopCount, volumeDb, pitchSemi)
        + emptyProps());
}

std::string buildMultiInstrument(const Guid& id, const std::vector<Guid>& children, const Guid& owner,
                                 const Guid& targetBus, std::int32_t loopCount,
                                 float volumeDb, float pitchSemi) {
    if (children.size() > 0x3FFFFFFFu) {
        throw FormatError("Multi-instrument playlist exceeds compact integer limit");
    }
    std::string muib;
    appendGuid(muib, id);

    std::string plst;
    appendU(plst, 2, 4); // PlayMode = 2 (shuffle / weighted random)
    appendU(plst, 1, 4); // SelectionMode = 1 (reselect per trigger)
    appendCompact(plst, (static_cast<std::uint32_t>(children.size()) << 1) | 1u);
    appendU(plst, 20, 2);
    for (const auto& child : children) {
        appendGuid(plst, child);
        appendF(plst, 1.0f);
    }

    return chunk("LIST", "MUIT" + chunk("MUIB", muib)
        + buildInstSettings(owner, targetBus, loopCount, volumeDb, pitchSemi)
        + emptyProps()
        + chunk("PLST", plst));
}

std::string buildEventChunk(const Guid& id, const Guid& inputBus, const Guid& masterBus,
                            const std::vector<Guid>& instruments) {
    std::string body;
    appendGuid(body, id);
    appendGuid(body, Guid{}); // Snapshot
    appendGuid(body, Guid{}); // Timeline
    appendGuid(body, inputBus);
    appendGuid(body, masterBus);
    appendU(body, 32, 4);     // MaximumInstances
    appendU(body, 128, 4);    // Priority
    appendU(body, 0, 1);      // LegacyRejectNew = false
    appendU(body, 0, 4);      // SchedulingMode = 0
    appendCompact(body, 0);   // ParameterLayouts = []
    appendCompact(body, 0);   // NumericProperties = []
    appendCompact(body, 0);   // StringProperties = []
    appendF(body, 0.0f);      // DopplerPercent
    appendU(body, 0, 4);      // Stealing = Reject
    appendF(body, 0.0f);      // CooldownSeconds
    appendU(body, 1, 4);      // Flags = 1 (public event!)
    appendCompact(body, 0);   // Groups = []
    appendCompact(body, 0);   // ParameterIds = []
    appendGuids(body, instruments);
    appendF(body, 1.0f);      // MinimumDistance
    appendF(body, 20.0f);     // MaximumDistance

    return chunk("LIST", "EVNT" + chunk("EVTB", body) + emptyProps());
}

std::string buildCountedList(std::string_view form, const std::vector<std::string>& items) {
    if (items.empty()) return chunk("LIST", form);
    if (items.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("RIFF counted list exceeds 32-bit element limit");
    }
    std::string lcnt;
    appendU(lcnt, items.size(), 4);
    std::string body(form);
    body.append(chunk("LCNT", lcnt));
    for (const auto& item : items) body.append(item);
    return chunk("LIST", body);
}
}

std::string WriteSimpleBank(const std::vector<SimpleEventSpec>& events, const SimpleBankOptions& options) {
    if (events.empty()) throw FormatError("WriteSimpleBank requires at least one event");
    if (events.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("WriteSimpleBank event count exceeds 32-bit limit");
    }
    if (options.Version < 139 || options.Version > 143) {
        throw FormatError("WriteSimpleBank requires FEV version in [139, 143]");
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

    std::vector<std::string> masterBusChunks;
    masterBusChunks.push_back(buildMasterBus(projectMasterBus));

    std::vector<std::string> wavChunks;
    std::vector<std::string> waisChunks;
    std::vector<std::string> muisChunks;
    std::vector<std::string> eventChunks;
    std::vector<CatalogEntry> catalogEntries;
    if (options.IncludeMasterBusPath) {
        catalogEntries.push_back(CatalogEntry{projectMasterBus, "bus:/"});
    }

    std::uint32_t sampleIndex = 0;
    for (std::size_t evIdx = 0; evIdx < events.size(); ++evIdx) {
        const auto evIndex = static_cast<std::uint32_t>(evIdx);
        const auto& ev = events[evIdx];
        const Guid evId = makeDeterministicGuid("event", evIndex, seed);
        const Guid evMasterBus = makeDeterministicGuid("event_master_bus", evIndex, seed);
        masterBusChunks.push_back(buildMasterBus(evMasterBus));
        catalogEntries.push_back(CatalogEntry{evId, ev.Path});

        const std::int32_t loopCount = ev.Looped ? -1 : 0;

        if (ev.Samples.size() == 1) {
            const Guid waveId = makeDeterministicGuid("wave", sampleIndex, seed);
            const Guid instId = makeDeterministicGuid("wais", sampleIndex, seed);

            std::string wavBody;
            appendGuid(wavBody, waveId);
            appendU(wavBody, 12, 2);
            appendU(wavBody, 0, 4);           // bankIndex = 0
            appendU(wavBody, sampleIndex, 4); // sampleIndex
            appendU(wavBody, 0, 4);           // LoadingMode::Compressed
            wavChunks.push_back(chunk("WAV ", wavBody));

            waisChunks.push_back(buildWaveInstrument(instId, waveId, evId, evMasterBus,
                                                     loopCount, ev.VolumeDecibels, ev.PitchSemitones));
            eventChunks.push_back(buildEventChunk(evId, projectMasterBus, evMasterBus, {instId}));
            ++sampleIndex;
        } else {
            const Guid multiId = makeDeterministicGuid("muis", evIndex, seed);
            std::vector<Guid> childInsts;
            childInsts.reserve(ev.Samples.size());
            for (std::size_t k = 0; k < ev.Samples.size(); ++k) {
                const Guid waveId = makeDeterministicGuid("wave", sampleIndex, seed);
                const Guid childId = makeDeterministicGuid("wais", sampleIndex, seed);

                std::string wavBody;
                appendGuid(wavBody, waveId);
                appendU(wavBody, 12, 2);
                appendU(wavBody, 0, 4);
                appendU(wavBody, sampleIndex, 4);
                appendU(wavBody, 0, 4);
                wavChunks.push_back(chunk("WAV ", wavBody));

                waisChunks.push_back(buildWaveInstrument(childId, waveId, multiId, Guid{}, 0, 0.0f, 0.0f));
                childInsts.push_back(childId);
                ++sampleIndex;
            }
            muisChunks.push_back(buildMultiInstrument(multiId, childInsts, evId, evMasterBus,
                                                      loopCount, ev.VolumeDecibels, ev.PitchSemitones));
            eventChunks.push_back(buildEventChunk(evId, projectMasterBus, evMasterBus, {multiId}));
        }
    }

    std::string fmtPayload;
    appendU(fmtPayload, options.Version, 4);
    appendU(fmtPayload, options.Version, 4);
    const std::string fmtChunk = chunk("FMT ", fmtPayload);

    std::string bnkiPayload(reinterpret_cast<const char*>(bankId.data()), bankId.size());
    bnkiPayload.append(16, '\0');
    const std::string bnkiChunk = chunk("BNKI", bnkiPayload);

    const std::string stdtChunk = chunk("STDT", WriteCatalog(catalogEntries));
    const std::string mbssChunk = buildCountedList("MBSS", masterBusChunks);
    const std::string wavsChunk = buildCountedList("WAVS", wavChunks);
    const std::string waisChunk = buildCountedList("WAIS", waisChunks);
    const std::string muisChunk = buildCountedList("MUIS", muisChunks);
    const std::string evtsChunk = buildCountedList("EVTS", eventChunks);

    auto makeSndh = [](std::uint32_t offset, std::uint32_t size) {
        std::string d;
        appendCompact(d, (1u << 1) | 1u);
        appendU(d, 8, 2);
        appendU(d, offset, 4);
        appendU(d, size, 4);
        return chunk("SNDH", d);
    };

    const std::string projSuffix = stdtChunk + mbssChunk + wavsChunk + waisChunk + muisChunk + evtsChunk;
    const std::string dummyProj = chunk("LIST", "PROJ" + bnkiChunk + makeSndh(0, 0) + projSuffix);
    const std::size_t sndPayloadOffset = 12 + fmtChunk.size() + dummyProj.size() + 8;

    // 32-byte align FSB5 inside SND payload.
    std::string sndPayload;
    const std::size_t rem = sndPayloadOffset % 32;
    if (rem != 0) sndPayload.append(32 - rem, '\0');
    const std::size_t fsbFileOffset = sndPayloadOffset + sndPayload.size();
    if (fsbFileOffset > std::numeric_limits<std::uint32_t>::max()
        || fsb5.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Bank exceeds 4 GiB RIFF limit");
    }
    sndPayload.append(fsb5);

    const std::string realProj = chunk("LIST", "PROJ" + bnkiChunk
        + makeSndh(static_cast<std::uint32_t>(fsbFileOffset), static_cast<std::uint32_t>(fsb5.size()))
        + projSuffix);
    const std::string sndChunk = chunk("SND ", sndPayload);

    const std::string body = "FEV " + fmtChunk + realProj + sndChunk;
    if (body.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Bank exceeds 4 GiB RIFF limit");
    }
    std::string bank;
    bank.reserve(8 + body.size());
    bank.append("RIFF", 4);
    appendU(bank, body.size(), 4);
    bank.append(body);
    return bank;
}
}
