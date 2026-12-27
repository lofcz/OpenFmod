#include "OpenFmod/Studio/Project/Sources.hpp"
#include "OpenFmod/Studio/Project/StreamPool.hpp"
#include "OpenFmod/Sound/Decode.hpp"
namespace OpenFmod::Studio {
SourceLibrary::SourceLibrary(const Library& library)
    : library(library), streams(std::make_shared<VorbisStreams>()) {}
void SourceLibrary::SetVorbisSetupCache(std::shared_ptr<Sound::Vorbis::ISetupCache> cache) { streams->setup->SetCache(std::move(cache)); }
void SourceLibrary::SetPcmCache(std::shared_ptr<IPcmCache> cache) {
    if (!decoded.empty()) throw FormatError("Cannot change PCM cache after decoding");
    this->cache = std::move(cache);
}
std::shared_ptr<const Audio::PcmData> SourceLibrary::prepareDecoded(const Bank::Guid& wave, std::shared_ptr<const Sound::Sample> sample) {
    const auto sampleRevision = library.GetSampleRevision(wave);
    const auto cachedRevisionIt = cacheRevisions.find(wave);
    const std::uint64_t cachedRevision = cachedRevisionIt == cacheRevisions.end() ? 0 : cachedRevisionIt->second;
    bool bypassCache = invalidated.count(wave) != 0 || sampleRevision != cachedRevision;
    auto found = decoded.find(wave);
    if (found != decoded.end() && found->second.Sample != sample) {
        decoded.erase(found);
        found = decoded.end();
        bypassCache = true;
    }
    if (found == decoded.end()) {
        const Audio::Format format{sample->Rate, sample->Channels, sample->Frames};
        if (!format.Rate || !format.Channels || !format.Frames) throw FormatError("Invalid PCM source format");
        auto data = (cache && !bypassCache) ? cache->Read(wave, format) : nullptr;
        if (!data) {
            auto fresh = std::make_shared<Audio::PcmData>();
            fresh->Layout = format;
            fresh->Samples = Sound::DecodeSample(*sample, streams->setup.get());
            if (cache) cache->Write(wave, *fresh);
            data = std::move(fresh);
        }
        if (data->Layout.Rate != format.Rate || data->Layout.Channels != format.Channels || data->Layout.Frames != format.Frames
            || data->Samples.size() / format.Channels != format.Frames || data->Samples.size() % format.Channels != 0) {
            throw FormatError("PCM cache returned an incompatible sample");
        }
        found = decoded.emplace(wave, Decoded{std::move(sample), std::move(data)}).first;
        invalidated.erase(wave);
        cacheRevisions[wave] = sampleRevision;
    }
    return found->second.Pcm;
}
void SourceLibrary::Prepare(const Bank::Guid& wave, bool decodeCompressed) {
    auto sample = library.Retain<Sound::Sample>(wave);
    const auto mode = library.GetOwner<Sound::Sample>(wave)->Sources.Waves.at(wave).Mode;
    if (sample->Codec != static_cast<std::uint32_t>(Sound::CodecId::Vorbis)) {
        prepareDecoded(wave, std::move(sample));
        return;
    }
    if (decodeCompressed && mode == Bank::LoadingMode::Compressed) {
        prepareDecoded(wave, std::move(sample));
        return;
    }
    switch (mode) {
        case Bank::LoadingMode::Decoded:
            prepareDecoded(wave, std::move(sample));
            return;
        case Bank::LoadingMode::Compressed:
        case Bank::LoadingMode::Streaming:
            if (!sample->VorbisSetup) throw FormatError("Missing Vorbis setup checksum");
            streams->setup->Prepare(sample->Rate, sample->Channels, *sample->VorbisSetup);
            return;
    }
    throw FormatError("Invalid sound loading mode");
}
std::unique_ptr<Audio::IAudioSource> SourceLibrary::Create(const Bank::Guid& wave) {
    auto sample = library.Retain<Sound::Sample>(wave);
    const auto owner = library.GetOwner<Sound::Sample>(wave);
    const auto mode = owner->Sources.Waves.at(wave).Mode;
    if (const auto found = decoded.find(wave); found != decoded.end() && found->second.Sample == sample)
        return std::make_unique<Audio::PcmSource>(found->second.Pcm);
    if (sample->Codec != static_cast<std::uint32_t>(Sound::CodecId::Vorbis)) {
        return std::make_unique<Audio::PcmSource>(prepareDecoded(wave, std::move(sample)));
    }
    switch (mode) {
        case Bank::LoadingMode::Compressed:
        case Bank::LoadingMode::Streaming:
            return streams->Create(std::move(sample));
        case Bank::LoadingMode::Decoded: {
            return std::make_unique<Audio::PcmSource>(prepareDecoded(wave, std::move(sample)));
        }
    }
    throw FormatError("Invalid sound loading mode");
}
void SourceLibrary::Invalidate(const Bank::Guid& wave) {
    decoded.erase(wave);
    invalidated.insert(wave);
}
void SourceLibrary::PruneDecoded() {
    for (auto entry = decoded.begin(); entry != decoded.end();) {
        if (!library.Contains<Sound::Sample>(entry->first)) {
            entry = decoded.erase(entry);
        } else if (library.Retain<Sound::Sample>(entry->first) != entry->second.Sample) {
            invalidated.insert(entry->first);
            entry = decoded.erase(entry);
        } else {
            ++entry;
        }
    }
    for (auto entry = invalidated.begin(); entry != invalidated.end();) {
        if (!library.Contains<Sound::Sample>(*entry)) entry = invalidated.erase(entry);
        else ++entry;
    }
    for (auto entry = cacheRevisions.begin(); entry != cacheRevisions.end();) {
        if (!library.Contains<Sound::Sample>(entry->first)) entry = cacheRevisions.erase(entry);
        else ++entry;
    }
}
}
