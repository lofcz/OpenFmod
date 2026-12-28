#ifndef OPENFMOD_BANK_AUDIOTABLE_HPP
#define OPENFMOD_BANK_AUDIOTABLE_HPP
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank {
// The audio table of a bank (STBL): sounds that a game asks for by key, such as
// the lines of dialogue that it hands to a programmer instrument. A bank holds
// hashes of the keys, not the keys. Upper and lower case differ.
struct AudioTableEntry {
    std::uint64_t Key{};
    std::uint32_t Sample{};
};
struct AudioTable {
    std::uint32_t SoundBank{}; // One for all entries.
    std::uint32_t Mode{};
    std::vector<AudioTableEntry> Entries; // In the order of their keys.
    const AudioTableEntry* Find(std::uint64_t key) const;
};
std::uint64_t HashAudioKey(std::string_view key);
// The payload of STBL. A bank without a table has an empty one.
AudioTable ReadAudioTable(std::string_view bytes);
std::string WriteAudioTable(const AudioTable& table);
}
#endif
