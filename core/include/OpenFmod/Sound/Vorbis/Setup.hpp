#ifndef OPENFMOD_SOUND_VORBIS_SETUP_HPP
#define OPENFMOD_SOUND_VORBIS_SETUP_HPP
#include "OpenFmod/Sound/Vorbis/ISetupCache.hpp"
#include <set>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
namespace OpenFmod::Sound::Vorbis {
struct Headers {
    std::array<std::vector<unsigned char>, 3> Packets;
};
// The rate to set the encoder up for. FMOD's runtime finds a setup by its checksum
// among those of its own encoder, and libvorbis makes the same ones at 32, 44.1
// and 48 kHz. Audio of any other rate is encoded with the nearest of these.
std::uint32_t EncoderRate(std::uint32_t rate);
class DecoderSetup;
class SetupRegistry {
public:
    void SetCache(std::shared_ptr<ISetupCache> cache);
    std::shared_ptr<const Headers> Resolve(std::uint32_t rate, std::uint32_t channels, std::uint32_t checksum);
    std::shared_ptr<const DecoderSetup> Prepare(std::uint32_t rate, std::uint32_t channels, std::uint32_t checksum);
private:
    std::shared_ptr<ISetupCache> cache;
    std::set<std::array<std::uint32_t, 3>> published;
    std::shared_ptr<const Headers> publish(const std::array<std::uint32_t, 3>& key, std::shared_ptr<const Headers> value);
    std::mutex mutex;
    std::map<std::array<std::uint32_t, 3>, std::shared_ptr<const Headers>> headers;
    std::map<std::array<std::uint32_t, 2>, int> positions;
    // Apart from the mutex above, which is held while a setup is searched.
    std::mutex decoderMutex;
    std::map<std::array<std::uint32_t, 3>, std::shared_ptr<const DecoderSetup>> decoders;
};
}
#endif
