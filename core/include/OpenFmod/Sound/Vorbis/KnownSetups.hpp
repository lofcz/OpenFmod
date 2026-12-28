#ifndef OPENFMOD_SOUND_VORBIS_KNOWNSETUPS_HPP
#define OPENFMOD_SOUND_VORBIS_KNOWNSETUPS_HPP
#include <cstdint>
#include <vector>
namespace OpenFmod::Sound::Vorbis {
// A setup packet of FMOD's encoder that cannot be generated, by its checksum.
// Empty when there is none.
std::vector<unsigned char> FindKnownSetup(std::uint32_t checksum);
}
#endif
