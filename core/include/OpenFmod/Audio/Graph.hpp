#ifndef OPENFMOD_AUDIO_GRAPH_HPP
#define OPENFMOD_AUDIO_GRAPH_HPP
#include "OpenFmod/Audio/Mixer.hpp"
#include "OpenFmod/Audio/Processing/IAudioProcessor.hpp"
#include "OpenFmod/Audio/Processing/IAudioTransform.hpp"
#include <atomic>
#include <limits>
#include <vector>
#include <set>
namespace OpenFmod::Audio {
enum class ProcessingStage { BeforeFader, AfterFader };
struct VoiceLimits {
    static constexpr auto Unlimited = std::numeric_limits<std::size_t>::max();
    // How many voices are heard at once. The others run on in silence.
    std::size_t Audible{Unlimited};
    // How many there are at all. A new one ends the least important.
    std::size_t Total{Unlimited};
    // Voices no louder than this are not heard and leave their place to
    // others, except those of priority 0. It counts once any limit is set.
    float Silence{};
    // How many of the voices heard may be compressed ones. Streams are not. FMOD
    // has decoders for 32 Vorbis voices unless its advanced settings say more.
    std::size_t Compressed{Unlimited};
};
struct VoiceCount {
    std::size_t Total{};
    std::size_t Audible{};
};
class Graph {
public:
    explicit Graph(std::uint32_t sampleRate, Mixer::Access access = Mixer::Access::Synchronized);
    ~Graph();
    std::function<void(const char*)> RenderError;
    std::uint64_t AddBus(std::uint64_t parent, SpeakerMode layout = SpeakerMode::Stereo);
    void RemoveBus(std::uint64_t bus);
    void AddDependency(std::uint64_t source, std::uint64_t consumer);
    void AddDependencies(const std::set<std::pair<std::uint64_t, std::uint64_t>>& edges);
    void RemoveDependency(std::uint64_t source, std::uint64_t consumer);
    void RemoveDependencies(const std::set<std::pair<std::uint64_t, std::uint64_t>>& edges);
    Mixer& GetMixer(std::uint64_t bus);
    bool HasVoices(std::uint64_t bus) const;
    void SetPaused(std::uint64_t bus, bool paused);
    void SetSilent(std::uint64_t bus, bool silent);
    void SetVoiceLimits(const VoiceLimits& limits);
    // 0 is the most important and 256 the least, as in FMOD.
    void SetPriority(std::uint64_t bus, std::uint32_t priority);
    bool LimitsVoices() const { return ranks; }
    // Counts the times that voices were chosen anew.
    std::uint64_t GetRanking() const { return rankings; }
    VoiceCount CountVoices() const;
    VoiceCount CountVoices(std::uint64_t bus) const;
    void SetGain(std::uint64_t bus, float gain);
    void SetPitch(std::uint64_t bus, float pitch);
    // A non-destructive branch in the pre/post-fader chain. The owner
    // schedules a dependency on the return bus before rendering.
    struct Send {
        std::uint64_t Destination{};
        float Gain{};
        std::optional<MixMatrix> Matrix;
        SpeakerMode InputLayout{};
        // Like a fader, a send whose bus sounds takes 64 frames to a new gain.
        float Level{};
        float Goal{};
        float Step{};
        std::uint32_t Ramp{};
        void Add(const float* input, float* output, std::size_t frames, std::size_t outputChannels);
    };
    // How long sends are under way; not less than one rendered block for a send
    // to a child of its own bus. FMOD's take one mix block.
    void SetSendDelay(std::size_t frames);
    std::size_t GetSendDelay() const;
    void AddSend(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<Send> send);
    void AddProcessor(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<IAudioProcessor> processor);
    void AddTransform(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<IAudioTransform> processor);
    void Render(float* stereo, std::size_t frames);
    std::optional<std::uint64_t> FramesUntilNextEnd() const;
    std::optional<std::uint64_t> FramesUntilNextEnd(std::uint64_t bus) const;
    std::optional<std::uint64_t> PruneAndGetNextEnd();
private:
    struct Bus;
    Bus& requireBus(std::uint64_t id);
    const Bus& requireBus(std::uint64_t id) const;
    std::vector<Bus*> resolveOrder(const std::set<std::pair<std::uint64_t, std::uint64_t>>& dependencies) const;
    struct Rank;
    void rankVoices(std::size_t frames);
    void endLeastImportant();
    void wake(Bus& bus);
    void refreshAwake();
    VoiceLimits limits;
    bool ranks{};
    // Mixers used from other threads set the one and read the other.
    std::atomic<bool> unranked{};
    std::size_t rankDelay{};
    std::uint64_t rankings{};
    std::uint64_t nextOrder{1};
    std::vector<Rank> ranking;
    std::vector<Rank> kept;
    std::map<std::uint64_t, std::unique_ptr<Bus>> buses;
    std::set<std::pair<std::uint64_t, std::uint64_t>> dependencies;
    std::vector<Bus*> order;
    // Those of order that have work to do. Without voice limits it is all.
    std::vector<Bus*> awake;
    bool awakeStale{true};
    // Frames rendered so far.
    std::atomic<std::uint64_t> clock{};
    std::uint64_t nextId{1};
    std::uint32_t sampleRate;
    std::size_t sendDelay{};
    Mixer::Access access;
};
}
#endif
