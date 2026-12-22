#ifndef OPENFMOD_SOUND_VORBIS_LOWRATE_HPP
#define OPENFMOD_SOUND_VORBIS_LOWRATE_HPP
#include <vector>
namespace OpenFmod::Sound::Vorbis {
struct BlockSizes {
    unsigned Short{};
    unsigned Long{};
};
// Below 26 kHz FMOD's encoder keeps libvorbis's codebooks and residues for the
// rate, but uses other block sizes: 256 and 2048 samples from 15 kHz, only 256
// below. The floors are those libvorbis has for these sizes at 44.1 kHz.
// Combine both setup packets. The first gives the residues, the second the
// floors.
std::vector<unsigned char> CombineSetup(const std::vector<unsigned char>& rate, BlockSizes from,
    const std::vector<unsigned char>& floors, BlockSizes to, unsigned channels);
void SetBlockSizes(std::vector<unsigned char>& identification, BlockSizes sizes);
}
#endif
