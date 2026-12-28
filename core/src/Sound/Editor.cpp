#include "OpenFmod/Sound/Editor.hpp"
#include "OpenFmod/Sound/Decode.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
namespace OpenFmod::Sound {
namespace {
enum MetadataType : std::uint32_t { LoopType = 3, NamedCueType = 4, CueType = 5, PeakType = 13 };
constexpr std::uint64_t kOffsetMask = std::uint64_t{0x7ffffff} << 7;

void appendUnsigned(std::string& out, std::uint64_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) {
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xFFu));
    }
}

std::string describe(std::size_t index, const Sample& sample) {
    return "Sample " + std::to_string(index) + (sample.Name.empty() ? "" : " (" + sample.Name + ")");
}

void validate(std::size_t index, const Sample& sample) {
    const auto frames = std::to_string(sample.Frames);
    if (sample.Repeat && (sample.Repeat->Begin > sample.Repeat->End || sample.Repeat->End >= sample.Frames)) {
        throw FormatError(describe(index, sample) + ": the loop " + std::to_string(sample.Repeat->Begin) + ".."
            + std::to_string(sample.Repeat->End) + " does not fit its " + frames + " frames");
    }
    for (const auto& cue : sample.Cues) {
        if (cue.Frame > sample.Frames) {
            throw FormatError(describe(index, sample) + ": the cue \"" + cue.Name + "\" at "
                + std::to_string(cue.Frame) + " is past its " + frames + " frames");
        }
    }
}

float measurePeak(const std::vector<float>& samples) {
    float peak = 0;
    for (const auto value : samples) peak = std::max(peak, std::abs(value));
    return peak;
}
}

BankEditor::BankEditor(CodecId codec) : codec(codec), dataVersion(codec == CodecId::Vorbis ? 1u : 0u), changed(true) {
    if (!CanEncode(codec)) {
        throw FormatError(std::string("No encoder for codec ") + CodecName(static_cast<std::uint32_t>(codec)));
    }
}
BankEditor::BankEditor(std::string bytes) : codec(CodecId::Unknown) {
    auto owned = std::make_shared<const std::string>(std::move(bytes));
    const std::string_view view = *owned;
    read(std::move(owned), view);
}
BankEditor::BankEditor(std::shared_ptr<const void> storage, std::string_view bytes) : codec(CodecId::Unknown) {
    read(std::move(storage), bytes);
}
void BankEditor::read(std::shared_ptr<const void> source, std::string_view bytes) {
    auto bank = ReadBank(bytes);
    codec = static_cast<CodecId>(bank.Codec);
    dataVersion = bank.DataVersion;
    storage = std::move(source);
    original = bytes;
    originalCount = bank.Samples.size();
    // ReadBank has validated the headers. Keep their metadata as it is stored.
    Binary::Reader headers(bytes.substr(60));
    samples.reserve(bank.Samples.size());
    for (auto& sample : bank.Samples) {
        Entry entry;
        const auto bits = headers.Unsigned(8);
        entry.Bits = bits & ~kOffsetMask & ~std::uint64_t{1};
        for (bool more = (bits & 1) != 0; more;) {
            const auto header = headers.Unsigned(4);
            more = (header & 1) != 0;
            const auto payload = headers.Read(static_cast<std::size_t>(header >> 1 & 0xffffff));
            entry.Metadata.emplace_back(static_cast<std::uint32_t>(header >> 25), payload);
        }
        entry.Value = std::move(sample);
        entry.Storage = storage;
        entry.Origin = samples.size();
        samples.push_back(std::move(entry));
    }
}

std::size_t BankEditor::Count() const { return samples.size(); }
CodecId BankEditor::GetCodec() const { return codec; }
bool BankEditor::IsChanged() const { return changed; }
const Sample& BankEditor::Get(std::size_t index) const {
    if (index >= samples.size()) throw FormatError("Sample index out of range: " + std::to_string(index));
    return samples[index].Value;
}
std::optional<std::size_t> BankEditor::GetOrigin(std::size_t index) const {
    static_cast<void>(Get(index));
    return samples[index].Origin;
}
std::optional<float> BankEditor::GetPeak(std::size_t index) const {
    const auto& sample = Get(index);
    for (const auto& item : samples[index].Metadata) {
        if (item.first == PeakType) return sample.Peak;
    }
    return std::nullopt;
}
BankEditor::Entry& BankEditor::at(std::size_t index) {
    static_cast<void>(Get(index));
    changed = true;
    return samples[index];
}
void BankEditor::store(Entry& entry, std::uint32_t type, std::optional<std::string> payload) {
    auto& items = entry.Metadata;
    const auto found = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.first >= type; });
    const bool exists = found != items.end() && found->first == type;
    if (!payload) {
        if (exists) items.erase(found);
    } else {
        if (payload->size() > 0xFFFFFFu) throw FormatError("FSB5 metadata chunk too large");
        if (exists) found->second = std::move(*payload);
        else items.emplace(found, type, std::move(*payload));
    }
}

void BankEditor::SetName(std::size_t index, std::string name) {
    if (name.find('\0') != std::string::npos) throw FormatError("Sample name contains embedded NUL byte");
    at(index).Value.Name = std::move(name);
}
void BankEditor::SetLoop(std::size_t index, std::optional<Loop> loop) {
    auto& entry = at(index);
    std::optional<std::string> payload;
    if (loop) {
        payload.emplace();
        appendUnsigned(*payload, loop->Begin, 4);
        appendUnsigned(*payload, loop->End, 4);
    }
    store(entry, LoopType, std::move(payload));
    entry.Value.Repeat = loop;
}
void BankEditor::SetCues(std::size_t index, std::vector<Cue> cues) {
    const bool named = std::any_of(cues.begin(), cues.end(), [](const auto& cue) { return !cue.Name.empty(); });
    std::optional<std::string> payload;
    if (!cues.empty()) payload.emplace();
    for (const auto& cue : cues) {
        if (cue.Name.size() >= 256) throw FormatError("Sample cue name exceeds 255 bytes");
        if (cue.Name.find('\0') != std::string::npos) throw FormatError("Sample cue name contains embedded NUL byte");
        appendUnsigned(*payload, cue.Frame, 4);
        if (!named) continue;
        payload->append(cue.Name);
        payload->append(256 - cue.Name.size(), '\0');
    }
    auto& entry = at(index);
    store(entry, named ? CueType : NamedCueType, std::nullopt);
    store(entry, named ? NamedCueType : CueType, std::move(payload));
    entry.Value.Cues = std::move(cues);
}
void BankEditor::SetPeak(std::size_t index, std::optional<float> peak) {
    if (peak && (!std::isfinite(*peak) || *peak < 0)) throw FormatError("Invalid sample peak");
    auto& entry = at(index);
    std::optional<std::string> payload;
    if (peak) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &*peak, sizeof(bits));
        payload.emplace();
        appendUnsigned(*payload, bits, 4);
    }
    store(entry, PeakType, std::move(payload));
    entry.Value.Peak = peak.value_or(1.0f);
}

BankEditor::Entry BankEditor::encode(const AudioInput& audio) const {
    SampleInput input;
    input.Rate = audio.Rate;
    input.Channels = audio.Channels;
    input.Samples = audio.Samples;
    BankEditor single(WriteFsb5(codec, {input}, Quality));
    single.samples.front().Origin.reset();
    return std::move(single.samples.front());
}
void BankEditor::Replace(std::size_t index, const AudioInput& audio) {
    static_cast<void>(Get(index));
    auto entry = encode(audio);
    auto& target = at(index);
    entry.Origin = target.Origin;
    entry.Value.Name = target.Value.Name;
    entry.Value.Repeat = target.Value.Repeat;
    entry.Value.Cues = target.Value.Cues;
    const bool hasPeak = GetPeak(index).has_value();
    for (auto& [type, payload] : target.Metadata) {
        if (type == LoopType || type == NamedCueType || type == CueType) store(entry, type, std::move(payload));
    }
    target = std::move(entry);
    if (hasPeak) SetPeak(index, measurePeak(audio.Samples));
}
std::size_t BankEditor::Add(const SampleInput& sample) {
    samples.push_back(encode({sample.Rate, sample.Channels, sample.Samples}));
    const auto index = samples.size() - 1;
    try {
        SetName(index, sample.Name);
        SetLoop(index, sample.Repeat);
        SetCues(index, sample.Cues);
        SetPeak(index, sample.Peak);
    } catch (...) {
        samples.pop_back();
        throw;
    }
    return index;
}
void BankEditor::Remove(std::size_t index) {
    at(index);
    samples.erase(samples.begin() + static_cast<std::ptrdiff_t>(index));
}
void BankEditor::Convert(CodecId target) {
    if (target == codec) return;
    auto converted = BankEditor(target);
    converted.Quality = Quality;
    Vorbis::SetupRegistry registry;
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const auto& source = samples[index].Value;
        auto entry = converted.encode({source.Rate, source.Channels, DecodeSample(source, &registry)});
        entry.Origin = samples[index].Origin;
        entry.Value.Name = source.Name;
        converted.samples.push_back(std::move(entry));
        converted.SetLoop(index, source.Repeat);
        converted.SetCues(index, source.Cues);
        converted.SetPeak(index, GetPeak(index));
    }
    codec = target;
    dataVersion = converted.dataVersion;
    samples = std::move(converted.samples);
    changed = true;
}

std::vector<std::optional<std::uint32_t>> BankEditor::MapSamples() const {
    std::vector<std::optional<std::uint32_t>> result(originalCount);
    for (std::size_t index = 0; index < samples.size(); ++index) {
        if (const auto origin = samples[index].Origin) result[*origin] = static_cast<std::uint32_t>(index);
    }
    return result;
}
std::string BankEditor::Write() const {
    if (!changed) return std::string(original);
    if (samples.empty()) throw FormatError("A sound bank needs at least one sample");
    std::string headers;
    std::string data;
    bool hasNames = false;
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const auto& entry = samples[index];
        validate(index, entry.Value);
        hasNames = hasNames || !entry.Value.Name.empty();
        data.append((32 - data.size() % 32) % 32, '\0');
        if (data.size() / 32 > 0x7ffffff) throw FormatError("FSB5 sample data offset overflow");
        appendUnsigned(headers, entry.Bits | static_cast<std::uint64_t>(data.size() / 32) << 7
            | (entry.Metadata.empty() ? 0u : 1u), 8);
        for (std::size_t item = 0; item < entry.Metadata.size(); ++item) {
            const auto& [type, payload] = entry.Metadata[item];
            appendUnsigned(headers, type << 25 | static_cast<std::uint32_t>(payload.size()) << 1
                | (item + 1 < entry.Metadata.size() ? 1u : 0u), 4);
            headers.append(payload);
        }
        data.append(entry.Value.Data);
    }
    data.append((32 - data.size() % 32) % 32, '\0');
    std::string names;
    if (hasNames) {
        std::string text;
        for (const auto& entry : samples) {
            if (text.size() > std::numeric_limits<std::uint32_t>::max() - samples.size() * 4) {
                throw FormatError("FSB5 name table overflow");
            }
            appendUnsigned(names, samples.size() * 4 + text.size(), 4);
            text.append(entry.Value.Name);
            text.push_back('\0');
        }
        names.append(text);
    }
    auto result = JoinFsb5(codec, dataVersion, samples.size(), std::move(headers), std::move(names), data);
    // An FMOD Designer project knows its sound banks by this field.
    if (!original.empty()) result.replace(36, 8, original.substr(36, 8));
    static_cast<void>(ReadBank(result));
    return result;
}
}
