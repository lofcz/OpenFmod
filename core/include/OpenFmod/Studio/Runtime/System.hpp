#ifndef OPENFMOD_STUDIO_RUNTIME_SYSTEM_HPP
#define OPENFMOD_STUDIO_RUNTIME_SYSTEM_HPP
#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Studio/Playback/Sound.hpp"
#include <memory>
#include "OpenFmod/Sound/Vorbis/ISetupCache.hpp"
#include "OpenFmod/Studio/Project/IPcmCache.hpp"
namespace OpenFmod::Studio {
class EventInstance;
class Library;
class RuntimeContext;
struct EventCreationProfile {
    std::uint64_t RoutingMicroseconds{};
    std::uint64_t ResolveBusesMicroseconds{};
    std::uint64_t ConnectBusesMicroseconds{};
    std::uint64_t AllocateBusesMicroseconds{};
    std::uint64_t AttachEffectsMicroseconds{};
    std::uint64_t ApplyLevelsMicroseconds{};
};
struct RenderProfile {
    std::uint64_t BusMicroseconds{};
};
class System {
public:
    RuntimeContext& GetContext() const { return *context; }
    explicit System(std::uint32_t sampleRate = 48000, std::uint32_t seed = 0);
    ~System();
    System(const System&) = delete;
    System& operator=(const System&) = delete;
    Bank::Guid LoadBank(std::string bytes);
    Bank::Guid LoadBank(Project project);
    void SetVorbisSetupCache(std::shared_ptr<Sound::Vorbis::ISetupCache> cache);
    void SetPcmCache(std::shared_ptr<IPcmCache> cache);
    /// Needs no render lock: it may run beside Render, CreateInstance and the
    /// events, which then call the caches set above from their own threads.
    /// Only loading, unloading or exchanging banks must wait until it returns.
    void PrepareBank(const Bank::Guid& bank, bool decodeCompressed = false);
    void UnloadBank(const Bank::Guid& bank);
    void ExchangeSamples(Library& prepared, const Bank::Guid& bank);
    std::vector<Bank::Guid> GetEvents() const;
    std::vector<Bank::Guid> GetEvents(const Bank::Guid& bank) const;
    Bank::Guid FindParameter(const std::string& name) const;
    Bank::Guid FindId(const std::string& path) const;
    std::string GetPath(const Bank::Guid& id) const;
    std::shared_ptr<EventInstance> CreateInstance(const Bank::Guid& event, EventCreationProfile* profile = nullptr);
    void SetBusVolume(const Bank::Guid& bus, float volume);
    void SetParameter(const Bank::Guid& parameter, float value, bool immediate = false);
    // FMOD's DSP buffer length, 1024 frames unless set. Many events sound two
    // blocks after their start and streaming ones 8192 frames; 0 turns it off.
    void SetMixBlock(std::uint32_t frames);
    // How many voices play and are heard at once, chosen by the priority of
    // their event and their level. Without limits, the default, all are heard.
    void SetVoiceLimits(const Audio::VoiceLimits& limits);
    Audio::VoiceCount CountVoices() const;
    // Without a factory, a programmer instrument plays the sound that has its
    // name as the key in the audio table of a loaded bank.
    void SetProgrammerSoundFactory(ProgrammerSoundFactory factory);
    // For a factory that picks the key itself. Nothing when no bank has the key.
    std::unique_ptr<Audio::IAudioSource> CreateTableSound(const std::string& key);
    void Render(float* stereo, std::size_t frames, RenderProfile* profile = nullptr);
    void StopAll(bool immediate = true);
private:
    std::shared_ptr<RuntimeContext> context;
};
}
#endif
