#ifndef OPENFMOD_STUDIO_BUS_GRAPH_HPP
#define OPENFMOD_STUDIO_BUS_GRAPH_HPP
#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Snapshot/Mix.hpp"
#include "OpenFmod/Studio/Automation/PropertySet.hpp"
namespace OpenFmod::Studio {
struct EventCreationProfile;
class BusGraph {
public:
    BusGraph(const Library& library, std::uint32_t sampleRate, Audio::Mixer::Access access = Audio::Mixer::Access::Synchronized);
    void SetSendDelay(std::size_t frames);
    void Refresh();
    void SetVoiceLimits(const Audio::VoiceLimits& limits) { graph.SetVoiceLimits(limits); }
    Audio::VoiceCount CountVoices() const { return graph.CountVoices(); }
    bool LimitsVoices() const { return graph.LimitsVoices(); }
    std::uint64_t GetRanking() const { return graph.GetRanking(); }
    std::optional<std::uint64_t> FramesUntilNextEnd(std::uint64_t scope) const;
    // Those of an event itself, without the events nested in it.
    Audio::VoiceCount CountVoices(std::uint64_t scope) const;
    float Audibility(std::uint64_t scope, bool spatial = true, const Bank::Guid& stopBus = {}) const;
    bool OwnsOutput(const Bank::Guid& bank) const;
    void ClearOutput();
    void SetRenderErrorHandler(std::function<void(const char*)> fn) { graph.RenderError = std::move(fn); }
    void SetSnapshots(const std::vector<SnapshotLayer>& layers);
    std::uint64_t CreateScope(const Event& event, std::uint64_t parentScope = 0, std::optional<Bank::Guid> input = {}, EventCreationProfile* profile = nullptr);
    void RemoveScope(std::uint64_t scope);
    void SetPaused(std::uint64_t scope, bool paused);
    void SetSilent(std::uint64_t scope, bool silent);
    std::vector<std::shared_ptr<PropertySet>> BindEffects(std::uint64_t scope,
        std::shared_ptr<const AutomationBindings> bindings, const std::function<float()>& random);
    std::uint64_t Resolve(const Bank::Guid& bus, std::uint64_t scope = 0);
    void SetVolume(const Bank::Guid& bus, float volume, std::uint64_t scope = 0);
    // Silences a bus and keeps its levels, which Audibility goes on to report.
    void SetMuted(const Bank::Guid& bus, bool muted, std::uint64_t scope);
    void SetSendLevel(const Bank::Guid& bus, const Bank::Guid& send, float decibels, std::uint64_t scope);
    void SetLevels(const Bank::Guid& bus, float decibels, float semitones, std::uint64_t scope);
    void SetPitch(const Bank::Guid& bus, float pitch, std::uint64_t scope = 0);
    std::vector<std::shared_ptr<EffectProcessor>> GetPanners(std::uint64_t scope) const;
    Audio::Mixer& GetMixer(const Bank::Guid& bus, std::uint64_t scope = 0);
    void Render(float* stereo, std::size_t frames);
    std::optional<std::uint64_t> FramesUntilNextEnd() const;
    std::optional<std::uint64_t> PruneAndGetNextEnd();
private:
    using Key = std::pair<std::uint64_t, Bank::Guid>;
    using NodeRemoval = std::map<std::uint64_t, Key, std::greater<std::uint64_t>>;
    struct Scope {
        Bank::Guid Master;
        Bank::Guid Input;
        std::set<Bank::Guid> Local;
        std::uint64_t Parent{};
        std::shared_ptr<const AutomationBindings> Bindings;
        std::set<std::uint64_t> External;
        std::uint32_t Priority{};
    };
    struct SendRoute {
        std::shared_ptr<const Send> Model;
        std::shared_ptr<Audio::Graph::Send> Branch;
        float Level;
    };
    struct Node {
        std::set<Bank::Guid> failedControls;
        std::uint64_t AudioId{};
        std::uint64_t ParentAudioId{};
        std::shared_ptr<const Bus> Model;
        float BaseGain{1};
        float BasePitch{1};
        std::optional<MixControls> AnimatedLevels;
        float UserGain{1};
        bool Muted{};
        float Gain() const { return Muted ? 0 : BaseGain * UserGain; }
        float UserPitch{1};
        std::map<Bank::Guid, SendRoute> Sends;
        std::map<Bank::Guid, std::shared_ptr<const Effect>> EffectModels;
        std::map<Bank::Guid, std::shared_ptr<EffectProcessor>> Effects;
        std::map<Bank::Guid, std::shared_ptr<PropertySet>> EffectProperties;
        std::map<Bank::Guid, std::shared_ptr<Audio::SignalTap>> Taps;
        std::map<Bank::Guid, std::shared_ptr<const Sidechain>> Sidechains;
    };
    Key key(const Bank::Guid& bus, std::uint64_t scope) const;
    std::uint64_t resolve(const Bank::Guid& bus, std::uint64_t scope, EventCreationProfile* profile = nullptr);
    void attach(Node& node, const std::vector<BusEffect>& effects, Audio::ProcessingStage stage, bool local);
    void connect();
    void prune();
    void removeNodes(const NodeRemoval& removed);
    void updateEffects(std::size_t frames);
    std::vector<Bank::Guid> sourceBuses(const Bank::Guid& target) const;
    void applySnapshots(Node& node);
    float snapshotProperty(const Bank::Guid& target, std::uint32_t id, float base, const std::map<std::uint32_t, Property>& properties, AutomationType type) const;
    MixControls baseLevels(const Bus& bus, const std::optional<MixControls>& animated = {}) const;
    const Library& library;
    std::uint32_t sampleRate;
    Audio::Graph graph;
    AutomationBindings effectBindings;
    double effectMilliseconds{};
    SnapshotMix snapshots;
    std::map<std::uint64_t, Scope> scopes;
    std::map<Key, Node> nodes;
    // Those with effect properties, in the same order. Usually few.
    std::vector<std::map<Key, Node>::value_type*> modulated;
    bool modulatedDirty{true};
    struct EffectCache {
        std::shared_ptr<const Effect> Model;
        EffectProcessor Prototype;
        std::array<std::shared_ptr<EffectProcessor>, 4> Idle{};
        std::size_t Count{};
    };
    std::map<Bank::Guid, EffectCache> effectTemplates;
    std::size_t idleEffectCount{};
    std::map<Bank::Guid, std::vector<Bank::Guid>> providers;
    std::map<Bank::Guid, std::vector<Bank::Guid>> controls;
    std::set<Key> resolving;
    std::set<std::pair<std::uint64_t, std::uint64_t>> connections;
    std::uint64_t nextScope{1};
    std::optional<std::uint64_t> registryRevision;
    bool connectionsDirty{true};
    bool effectsDirty{true};
};
}
#endif
