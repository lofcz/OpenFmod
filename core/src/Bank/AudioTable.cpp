#include "OpenFmod/Bank/AudioTable.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
// Runtimes reject every other value.
constexpr std::uint32_t tableType = 1;
bool precedes(const AudioTableEntry& entry, std::uint64_t key) { return entry.Key < key; }
}
std::uint64_t HashAudioKey(std::string_view key) {
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    Lookup3(key, first, second);
    return static_cast<std::uint64_t>(second) << 32 | first;
}
const AudioTableEntry* AudioTable::Find(std::uint64_t key) const {
    const auto found = std::lower_bound(Entries.begin(), Entries.end(), key, precedes);
    return found != Entries.end() && found->Key == key ? &*found : nullptr;
}
AudioTable ReadAudioTable(std::string_view bytes) {
    AudioTable result;
    if (bytes.empty()) return result;
    Binary::Reader reader(bytes);
    if (reader.Unsigned(4) != tableType) throw FormatError("Unknown type of audio table");
    result.SoundBank = static_cast<std::uint32_t>(reader.Unsigned(4));
    const auto count = reader.Compact();
    if (count > reader.Remaining() / 8) throw FormatError("Truncated audio table");
    result.Entries.resize(count);
    for (std::size_t index = 0; index < count; ++index) {
        result.Entries[index].Key = reader.Unsigned(8);
        if (index && result.Entries[index].Key <= result.Entries[index - 1].Key) throw FormatError("Audio table keys are out of order");
    }
    if (reader.Compact() != count) throw FormatError("Audio table keys and sounds differ in count");
    for (auto& entry : result.Entries) entry.Sample = static_cast<std::uint32_t>(reader.Unsigned(3));
    result.Mode = static_cast<std::uint32_t>(reader.Unsigned(4));
    reader.Finish();
    return result;
}
std::string WriteAudioTable(const AudioTable& table) {
    std::string result;
    if (table.Entries.empty()) return result;
    Append(result, tableType, 4);
    Append(result, table.SoundBank, 4);
    AppendCompact(result, table.Entries.size());
    for (std::size_t index = 0; index < table.Entries.size(); ++index) {
        if (index && table.Entries[index].Key <= table.Entries[index - 1].Key) throw FormatError("Audio table keys are out of order");
        Append(result, table.Entries[index].Key, 8);
    }
    AppendCompact(result, table.Entries.size());
    for (const auto& entry : table.Entries) {
        if (entry.Sample > 0xffffffu) throw FormatError("Audio table sample out of range");
        Append(result, entry.Sample, 3);
    }
    Append(result, table.Mode, 4);
    return result;
}
}
