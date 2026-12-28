#ifndef OPENFMOD_BANK_PATCHER_HPP
#define OPENFMOD_BANK_PATCHER_HPP
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank {
struct SoundPatch {
    // Sub-bank index => its new FSB5 bytes.
    std::map<std::size_t, std::string> Replaced;
    // FSB5 banks to append, each in a "SND " chunk of its own.
    std::vector<std::string> Added;
    // Sub-bank index => the new index of each of its old samples, unset for a
    // removed one. Waves and audio tables are renumbered; one that uses a removed sample is an error.
    std::map<std::size_t, std::vector<std::optional<std::uint32_t>>> Samples;
};

// Replaces and adds embedded FSB5 sub-banks of a RIFF/FEV `.bank` file, however many
// `SND ` chunks hold them. Rewrites the `SNDH` table and the RIFF sizes, keeps sub-banks
// 32-byte aligned, and copies every other chunk unchanged. The result is verified through
// `ReadContainer` and `ReadSources`. An empty patch returns the same bytes.
std::string PatchSounds(std::string_view bankBytes, const SoundPatch& patch);

// Replaces embedded FSB5 sub-bank `bankIndex` inside a RIFF/FEV `.bank` file.
std::string PatchBankSnd(std::string_view bankBytes, std::size_t bankIndex, std::string_view replacementFsb5);
}
#endif
