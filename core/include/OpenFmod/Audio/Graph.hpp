#ifndef OPENFMOD_AUDIO_GRAPH_HPP
#define OPENFMOD_AUDIO_GRAPH_HPP
#include "OpenFmod/Audio/Mixer.hpp"
#include "OpenFmod/Audio/Processing/IAudioProcessor.hpp"
#include "OpenFmod/Audio/Processing/IAudioTransform.hpp"
#include <vector>
#include <set>
namespace OpenFmod::Audio {
enum class ProcessingStage { BeforeFader, AfterFader };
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
    std::optional<std::uint64_t> PruneAndGetNextEnd();
private:
    struct Bus;
    Bus& requireBus(std::uint64_t id);
    const Bus& requireBus(std::uint64_t id) const;
    std::vector<Bus*> resolveOrder(const std::set<std::pair<std::uint64_t, std::uint64_t>>& dependencies) const;
    std::map<std::uint64_t, std::unique_ptr<Bus>> buses;
    std::set<std::pair<std::uint64_t, std::uint64_t>> dependencies;
    std::vector<Bus*> order;
    std::uint64_t nextId{1};
    std::uint32_t sampleRate;
    std::size_t sendDelay{};
    Mixer::Access access;
};
}
#endif
