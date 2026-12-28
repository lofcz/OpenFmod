#ifndef OPENFMOD_BANK_BUILDER_HPP
#define OPENFMOD_BANK_BUILDER_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
namespace OpenFmod::Bank {
struct SimpleEventSpec {
    std::string Path; // e.g. "event:/SFX/Laser"
    std::vector<Sound::SampleInput> Samples; // 1 => WAIS wave instrument, >1 => MUIS playlist + WAIS children
    bool Looped = false;
    float VolumeDecibels = 0.0f;
    float PitchSemitones = 0.0f;
};

struct SimpleBankOptions {
    Guid BankId{}; // zero => derived deterministically from content
    Sound::CodecId Codec = Sound::CodecId::Vorbis; // Vorbis, Pcm16, or PcmFloat
    int VorbisQuality = 30; // [-10, 100] when Codec == Vorbis
    std::uint32_t Version = 143; // FEV version (134..143)
    std::optional<Guid> MasterBusId{}; // unset => derived deterministically from content
    bool IncludeMasterBusPath{true}; // false => omit "bus:/" from STDT catalog
};

// Build a standalone, self-contained FEV `.bank` in the shape of FMOD Studio's own: a master
// bus, an event with timeline, buses and instrument for each spec, and the FSB5 in SND.
// The paths are in its STDT, so it needs no strings bank.
std::string WriteSimpleBank(const std::vector<SimpleEventSpec>& events, const SimpleBankOptions& options = {});
}
#endif
