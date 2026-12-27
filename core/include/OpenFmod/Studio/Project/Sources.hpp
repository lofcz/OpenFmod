#ifndef OPENFMOD_STUDIO_PROJECT_SOURCES_HPP
#define OPENFMOD_STUDIO_PROJECT_SOURCES_HPP
#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Project/IPcmCache.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include <set>
namespace OpenFmod::Studio {
class SourceLibrary {
public:
    explicit SourceLibrary(const Library& library);
    void SetVorbisSetupCache(std::shared_ptr<Sound::Vorbis::ISetupCache> cache);
    void SetPcmCache(std::shared_ptr<IPcmCache> cache);
    void Prepare(const Bank::Guid& wave, bool decodeCompressed = false);
    std::unique_ptr<Audio::IAudioSource> Create(const Bank::Guid& wave);
    void Invalidate(const Bank::Guid& wave);
    void PruneDecoded();
private:
    struct Decoded {
        std::shared_ptr<const Sound::Sample> Sample;
        std::shared_ptr<const Audio::PcmData> Pcm;
    };
    std::shared_ptr<IPcmCache> cache;
    const Library& library;
    std::shared_ptr<class VorbisStreams> streams;
    std::map<Bank::Guid, Decoded> decoded;
    std::set<Bank::Guid> invalidated;
    std::map<Bank::Guid, std::uint64_t> cacheRevisions;
    std::shared_ptr<const Audio::PcmData> prepareDecoded(const Bank::Guid& wave, std::shared_ptr<const Sound::Sample> sample);
};
}
#endif
