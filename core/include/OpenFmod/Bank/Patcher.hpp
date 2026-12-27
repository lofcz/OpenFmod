#ifndef OPENFMOD_BANK_PATCHER_HPP
#define OPENFMOD_BANK_PATCHER_HPP
#include <cstddef>
#include <string>
#include <string_view>
namespace OpenFmod::Bank {
// Replaces embedded FSB5 sub-bank `bankIndex` inside a RIFF/FEV `.bank` file.
// Updates `SND `, recalculates all (offset, size) entries in `LIST/PROJ -> SNDH`,
// preserves RIFF 2-byte chunk padding, updates the outer `RIFF` header size, and
// verifies the patched bank parses cleanly through `ReadContainer` and `ReadSources`.
std::string PatchBankSnd(std::string_view bankBytes, std::size_t bankIndex, std::string_view replacementFsb5);
}
#endif
