#include "DocumentRecord.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace OpenFmod::Bank::Detail {
namespace {
Range elements(Binary::Reader& reader) {
    Range result{reader.Position(), 0};
    reader.Elements();
    result.End = reader.Position();
    return result;
}
std::size_t skip(Binary::Reader& reader, std::size_t size) {
    const auto position = reader.Position();
    reader.Read(size);
    return position;
}
// A length of 4 bytes and as many bytes after it.
Range block(Binary::Reader& reader) {
    Range result{reader.Position(), 0};
    reader.Read(static_cast<std::size_t>(reader.Unsigned(4)));
    result.End = reader.Position();
    return result;
}
}
void Append(std::string& bytes, std::uint64_t value, std::size_t width) {
    for (std::size_t index = 0; index < width; ++index) bytes += static_cast<char>((value >> (index * 8)) & 0xffu);
}
void AppendFloat(std::string& bytes, float value) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite value in bank edit");
    std::uint32_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    Append(bytes, bits, 4);
}
void AppendCompact(std::string& bytes, std::size_t value) {
    if (value > 0x7fffffffu) throw FormatError("Compact integer overflow");
    if (value < 0x8000u) return Append(bytes, value, 2);
    Append(bytes, (value & 0x7fffu) | 0x8000u, 2);
    Append(bytes, value >> 15, 2);
}
void AppendGuid(std::string& bytes, const Guid& id) {
    bytes.append(reinterpret_cast<const char*>(id.data()), id.size());
}
std::string FixedElements(const std::vector<std::string>& entries, std::size_t size) {
    std::string result;
    AppendCompact(result, entries.size() << 1 | 1u);
    if (!entries.empty()) Append(result, size, 2);
    for (const auto& entry : entries) {
        if (entry.size() != size) throw FormatError("Unexpected element size: " + std::to_string(entry.size()));
        result += entry;
    }
    return result;
}
std::string VariableElements(const std::vector<std::string>& entries) {
    std::string result;
    AppendCompact(result, entries.size() << 1);
    for (const auto& entry : entries) {
        if (entry.empty() || entry.size() > 0xffffu) throw FormatError("Unexpected element size: " + std::to_string(entry.size()));
        Append(result, entry.size(), 2);
        result += entry;
    }
    return result;
}
std::string GuidElements(const std::vector<Guid>& ids) {
    std::vector<std::string> entries(ids.size());
    for (std::size_t index = 0; index < ids.size(); ++index) AppendGuid(entries[index], ids[index]);
    return FixedElements(entries, 16);
}
std::vector<std::string_view> ReadElements(std::string_view bytes, const Range& range) {
    Binary::Reader reader(bytes.substr(range.Begin, range.End - range.Begin));
    return reader.Elements();
}
std::vector<Guid> ReadGuidElements(std::string_view bytes, const Range& range) {
    Binary::Reader reader(bytes.substr(range.Begin, range.End - range.Begin));
    return ReadGuids(reader);
}
Guid GuidAt(std::string_view bytes, std::size_t position) {
    Binary::Reader reader(bytes);
    reader.Read(position);
    return ReadGuid(reader);
}
std::uint32_t UnsignedAt(std::string_view bytes, std::size_t position) {
    Binary::Reader reader(bytes);
    reader.Read(position);
    return static_cast<std::uint32_t>(reader.Unsigned(4));
}
float FloatAt(std::string_view bytes, std::size_t position) {
    Binary::Reader reader(bytes);
    reader.Read(position);
    return reader.Float();
}
std::vector<std::string> CopyElements(std::string_view bytes, const Range& range) {
    std::vector<std::string> result;
    for (const auto entry : ReadElements(bytes, range)) result.emplace_back(entry);
    return result;
}
void SortById(std::vector<std::string>& entries) {
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return std::memcmp(a.data(), b.data(), 16) < 0; });
}
std::string SortedGuids(std::string_view bytes, const Range& range, const Guid& added) {
    auto entries = CopyElements(bytes, range);
    std::string entry;
    AppendGuid(entry, added);
    entries.push_back(std::move(entry));
    SortById(entries);
    return FixedElements(entries, 16);
}
std::string Replaced(std::string_view bytes, const Range& range, std::string_view value) {
    if (range.Begin > range.End || range.End > bytes.size()) throw FormatError("Bank edit outside its record");
    std::string result(bytes.substr(0, range.Begin));
    result += value;
    result += bytes.substr(range.End);
    return result;
}
std::string WithUnsigned(std::string_view bytes, std::size_t position, std::uint32_t value) {
    std::string field;
    Append(field, value, 4);
    return Replaced(bytes, {position, position + 4}, field);
}
std::string WithFloat(std::string_view bytes, std::size_t position, float value) {
    std::string field;
    AppendFloat(field, value);
    return Replaced(bytes, {position, position + 4}, field);
}
std::string WithGuid(std::string_view bytes, std::size_t position, const Guid& id) {
    std::string field;
    AppendGuid(field, id);
    return Replaced(bytes, {position, position + 16}, field);
}
const Guid LoopIdentity{0xf9, 0x50, 0x15, 0x07, 0x9b, 0x58, 0x5f, 0x4f, 0x99, 0x36, 0xa8, 0xa8, 0x3c, 0xbc, 0x04, 0x1e};
const Guid SnapshotIdentity{0x8f, 0x05, 0x8f, 0x9b, 0x15, 0xe2, 0x1b, 0x49, 0x80, 0x8b, 0xba, 0x06, 0x1f, 0x27, 0xaf, 0xd8};
const Guid SnapshotBusIdentity{0x87, 0x15, 0xdc, 0x44, 0x49, 0x6b, 0xfe, 0x42, 0x90, 0x5d, 0x69, 0x83, 0xc5, 0x7b, 0x6b, 0x8f};
const Guid CursorIdentity{0x8f, 0x37, 0xa9, 0x81, 0x27, 0x89, 0xbc, 0x40, 0xa1, 0xbc, 0x51, 0xe8, 0x31, 0x2b, 0x25, 0xf0};
Guid Combined(const Guid& a, const Guid& b) {
    Guid result{};
    for (std::size_t byte = 0; byte < result.size(); ++byte) result[byte] = static_cast<std::uint8_t>(a[byte] ^ b[byte]);
    return result;
}
std::uint32_t SnapshotKey(const Guid& target, std::uint32_t property) {
    for (std::size_t byte = 0; byte < target.size(); ++byte) property ^= static_cast<std::uint32_t>(target[byte]) << (byte % 4 * 8);
    return property;
}
namespace {
std::uint64_t mix(std::uint64_t value) {
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9u;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebu;
    return value ^ (value >> 31);
}
std::uint64_t digest(std::string_view bytes, std::uint64_t seed) {
    std::uint64_t result = 0xcbf29ce484222325u ^ mix(seed + 0x9e3779b97f4a7c15u);
    for (const char byte : bytes) result = (result ^ static_cast<unsigned char>(byte)) * 0x100000001b3u;
    return mix(result);
}
}
Guid DerivedGuid(std::string_view key) {
    Guid result{};
    for (std::size_t half = 0; half < 2; ++half) {
        const auto bits = digest(key, half);
        for (std::size_t byte = 0; byte < 8; ++byte) result[half * 8 + byte] = static_cast<std::uint8_t>(bits >> (byte * 8));
    }
    // Marked as a random GUID, as FMOD Studio's are.
    result[7] = static_cast<std::uint8_t>((result[7] & 0x0fu) | 0x40u);
    result[8] = static_cast<std::uint8_t>((result[8] & 0x3fu) | 0x80u);
    return result;
}
// Bob Jenkins' lookup3 (public domain).
void Lookup3(std::string_view key, std::uint32_t& first, std::uint32_t& second) {
    const auto rotate = [](std::uint32_t value, int bits) { return value << bits | value >> (32 - bits); };
    const auto word = [&](std::size_t position) {
        std::uint32_t result = 0;
        for (std::size_t byte = 0; byte < 4 && position + byte < key.size(); ++byte) result |= static_cast<std::uint32_t>(static_cast<unsigned char>(key[position + byte])) << (byte * 8);
        return result;
    };
    auto a = 0xdeadbeefu + static_cast<std::uint32_t>(key.size()) + first;
    auto b = a;
    auto c = a + second;
    for (; key.size() > 12; key.remove_prefix(12)) {
        a += word(0);
        b += word(4);
        c += word(8);
        a -= c; a ^= rotate(c, 4); c += b;
        b -= a; b ^= rotate(a, 6); a += c;
        c -= b; c ^= rotate(b, 8); b += a;
        a -= c; a ^= rotate(c, 16); c += b;
        b -= a; b ^= rotate(a, 19); a += c;
        c -= b; c ^= rotate(b, 4); b += a;
    }
    a += word(0);
    b += word(4);
    c += word(8);
    if (key.empty()) {
        first = c;
        second = b;
        return;
    }
    c ^= b; c -= rotate(b, 14);
    a ^= c; a -= rotate(c, 11);
    b ^= a; b -= rotate(a, 25);
    c ^= b; c -= rotate(b, 16);
    a ^= c; a -= rotate(c, 4);
    b ^= a; b -= rotate(a, 14);
    c ^= b; c -= rotate(b, 24);
    first = c;
    second = b;
}
std::string ParameterNumber(const Guid& parameter) {
    std::string bytes;
    AppendGuid(bytes, parameter);
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    // The four fields of a GUID, one after the other.
    std::size_t position = 0;
    for (const std::size_t size : {4u, 2u, 2u, 8u}) {
        Lookup3(std::string_view(bytes).substr(position, size), first, second);
        position += size;
    }
    std::string result;
    Append(result, first, 4);
    Append(result, second, 4);
    return result;
}
EventFields::EventFields(std::string_view bytes, std::uint32_t version) {
    Binary::Reader reader(bytes);
    reader.Read(Scheduling + 4);
    Layouts = elements(reader);
    elements(reader); // Numeric and string properties.
    elements(reader);
    Doppler = skip(reader, 4);
    Stealing = skip(reader, 4);
    Cooldown = skip(reader, 4);
    Flags = skip(reader, 4);
    Groups = elements(reader);
    ParameterIds = elements(reader);
    Instruments = elements(reader);
    if (Studio::Format{version}.HasEventDistances()) Distances = skip(reader, 8);
}
TimelineFields::TimelineFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(16);
    Triggered = elements(reader);
    TimeLocked = elements(reader);
    SustainPoints = elements(reader);
    Markers = elements(reader);
    Tempo = elements(reader);
}
TransitionFields::TransitionFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(End + 4);
    Condition = block(reader);
    QuantizationMode = skip(reader, 4);
    QuantizationInterval = skip(reader, 4);
    Probability = skip(reader, 4);
    Flags = skip(reader, 4);
}
bool ClosesLoop(std::string_view transition) {
    // The flag gives way to a transition timeline, the identity stays.
    return (UnsignedAt(transition, TransitionFields(transition).Flags) & 2u)
        || GuidAt(transition, 0) == Combined(GuidAt(transition, TransitionFields::Destination), LoopIdentity);
}
SequenceFields::SequenceFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(4);
    Curves = elements(reader);
    // The other way round than on the timeline of an event.
    TimeLocked = elements(reader);
    Triggered = elements(reader);
    SourceLength = skip(reader, 8);
    SourceFades = elements(reader);
    DestinationFades = elements(reader);
    FadeMapping = skip(reader, 16);
    CurveReplacements = elements(reader);
}
InstrumentFields::InstrumentFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(Bus - 2);
    reader.Read(static_cast<std::size_t>(reader.Unsigned(2)));
    Stealing = skip(reader, 4);
    SourceOffset = skip(reader, 4);
    StartOffset = skip(reader, 4);
    reader.Read(4); // Automatic pitch minimum.
    Condition = block(reader);
}
BusFields::BusFields(std::string_view bytes, std::uint32_t version) {
    Binary::Reader reader(bytes);
    reader.Read(Studio::Format{version}.HasPorts() ? 8 : 5);
    PreEffects = elements(reader);
    PostEffects = elements(reader);
    if (reader.Unsigned(2) != 8) throw FormatError("Unexpected mix control size");
    Volume = skip(reader, 4);
    Pitch = skip(reader, 4);
    VolumeControls = elements(reader);
    MaximumInstances = skip(reader, 4);
    Stealing = skip(reader, 4);
    PreLayouts = elements(reader);
    PostLayouts = elements(reader);
}
ParameterFields::ParameterFields(std::string_view bytes, std::uint32_t version) {
    Binary::Reader reader(bytes);
    reader.Read(Type + 4);
    Name.Begin = reader.Position();
    reader.Read(reader.Compact());
    Name.End = reader.Position();
    Minimum = skip(reader, 4);
    Maximum = skip(reader, 4);
    Default = skip(reader, 4);
    reader.Read(4); // Auxiliary value.
    if (Studio::Format{version}.HasParameterSeekSpeeds()) SeekSpeeds = skip(reader, 8);
    if (Studio::Format{version}.HasParameterLabels()) Labels = elements(reader);
}
LayoutFields::LayoutFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(32);
    Instruments = elements(reader);
}
PropertyFields::PropertyFields(std::string_view bytes) {
    Binary::Reader reader(bytes);
    reader.Read(24);
    Curves = elements(reader);
    Modulators = elements(reader);
}
}
