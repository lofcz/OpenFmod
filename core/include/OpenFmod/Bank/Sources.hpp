#ifndef OPENFMOD_BANK_SOURCES_HPP
#define OPENFMOD_BANK_SOURCES_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include "OpenFmod/Bank/AudioTable.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include <map>
namespace OpenFmod::Bank {
enum class LoadingMode { Compressed, Decoded, Streaming };
struct Wave {
    std::uint32_t BankIndex;
    std::uint32_t SampleIndex;
    LoadingMode Mode;
};
struct Sources {
    std::vector<Sound::Bank> Banks;
    std::map<Guid, Wave> Waves;
    AudioTable Table;
    const Sound::Sample& Require(const Guid& id) const;
};
// One embedded sound bank. `Chunk` is the index of the "SND " chunk that holds
// it among the container's children: a bank can give each its own.
struct SoundRange {
    std::size_t Offset;
    std::size_t Size;
    std::size_t Chunk;
};
std::vector<SoundRange> ReadSoundRanges(std::string_view bytes, const Chunk& container);
Sources ReadSources(std::string_view bytes, const Chunk& container);
}
#endif
