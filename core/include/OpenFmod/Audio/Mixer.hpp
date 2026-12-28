#ifndef OPENFMOD_AUDIO_MIXER_HPP
#define OPENFMOD_AUDIO_MIXER_HPP
#include "OpenFmod/Audio/Voice.hpp"
#include <atomic>
#include <map>
#include <functional>
#include <mutex>
namespace OpenFmod::Audio {
class Mixer {
public:
    enum class Access { Synchronized, Serialized };
    explicit Mixer(std::uint32_t rate, SpeakerMode layout = SpeakerMode::Stereo, Access access = Access::Synchronized);
    std::uint64_t Play(std::unique_ptr<IAudioSource> source, VoiceSettings settings = {});
    bool Stop(std::uint64_t voice);
    void Finish(std::uint64_t voice);
    bool IsPlaying(std::uint64_t voice) const;
    void SetGain(float value);
    void SetPitch(float value);
    float GetPitch() const;
    void SetVoiceGain(std::uint64_t voice, float value);
    void SetVoicePitch(std::uint64_t voice, float value);
    std::optional<std::uint64_t> FramesUntilNextEnd() const;
    std::optional<std::uint64_t> PruneAndGetNextEnd();
    void Render(float* stereo, std::size_t frames);
private:
    friend class Graph;
    bool render(float* output, std::size_t frames, bool unheard, bool clearSilence,
                const std::function<void(const char*)>& onError = {});
    // As render does for a dormant mixer. False when it is not one. Its voices
    // are only touched when somebody asks for them: they lie far apart.
    bool rest(std::size_t frames);
    void settle();
    bool isLive(const Voice& voice) const;
    // Frames that its voices have yet to go, while it rests or sleeps.
    std::uint64_t debt() const { return owed + (asleep ? clock->load(std::memory_order_relaxed) - asleepSince : 0); }
    // One that the graph has yet to rank began after that and owes nothing.
    std::uint64_t debt(const Voice& voice) const { return voice.order ? debt() : 0; }
    void sleep();
    void wake();
    bool isIdle() const { const auto lock = lockAccess(); return voices.empty() || dormant; }
    std::uint64_t owed{};
    // The graph's, which goes on while others use this mixer.
    const std::atomic<std::uint64_t>* clock{};
    std::uint64_t asleepSince{};
    bool asleep{};
    Voice& requireVoice(std::uint64_t voice);
    std::unique_lock<std::mutex> lockAccess() const;
    mutable std::optional<std::mutex> mutex;
    std::map<std::uint64_t, Voice> voices;
    // Tells the graph that a voice began since it last ranked them.
    std::atomic<bool>* unranked{};
    // No voice was heard in the last block nor is to be in the next.
    bool dormant{};
    std::uint64_t nextId{1};
    std::uint32_t rate;
    SpeakerMode layout;
    std::size_t channels;
    float gain{1};
    float pitch{1};
};
}
#endif
