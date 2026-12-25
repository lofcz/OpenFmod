#ifndef OPENFMOD_AUDIO_MIXER_HPP
#define OPENFMOD_AUDIO_MIXER_HPP
#include "OpenFmod/Audio/Voice.hpp"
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
    Voice& requireVoice(std::uint64_t voice);
    std::unique_lock<std::mutex> lockAccess() const;
    mutable std::optional<std::mutex> mutex;
    std::map<std::uint64_t, Voice> voices;
    std::uint64_t nextId{1};
    std::uint32_t rate;
    SpeakerMode layout;
    std::size_t channels;
    float gain{1};
    float pitch{1};
};
}
#endif
