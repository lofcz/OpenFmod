#ifndef OPENFMOD_SOUND_DECODE_HPP
#define OPENFMOD_SOUND_DECODE_HPP
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include <cstddef>
#include <vector>
namespace OpenFmod::Sound {
// Decode an FSB5 sample to interleaved normalized float PCM (Frames * Channels).
// Supports PCM8, PCM16, PCM24, PCM32, PCMFLOAT, IMA-ADPCM, FADPCM, and Vorbis.
// If `vorbisRegistry` is null for a Vorbis sample, a temporary SetupRegistry is used.
std::vector<float> DecodeSample(const Sample& sample, Vorbis::SetupRegistry* vorbisRegistry = nullptr);
std::vector<float> DecodeSample(const Bank& bank, std::size_t sampleIndex, Vorbis::SetupRegistry* vorbisRegistry = nullptr);
}
#endif
