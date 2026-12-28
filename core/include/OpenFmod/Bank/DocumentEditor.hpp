#ifndef OPENFMOD_BANK_DOCUMENTEDITOR_HPP
#define OPENFMOD_BANK_DOCUMENTEDITOR_HPP
#include "OpenFmod/Audio/Spatial/Projection.hpp"
#include "OpenFmod/Bank/AudioTable.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Bank/Document.hpp"
#include "OpenFmod/Bank/Effects.hpp"
#include "OpenFmod/Bank/Mixer.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Studio/Modulation/Curve.hpp"
#include "OpenFmod/Studio/Timeline/Timing/TempoGrid.hpp"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
namespace Detail { struct PropertySetup; }
// Edits the studio layer of a bank: events, instruments, timelines, buses,
// parameters, automation, waves and paths. A record is rewritten only where an
// edit applies. Times are timeline ticks, 48000 a second.
//
// Edits of effects, the mixer, snapshots and modulators, and adding events,
// instruments and spatializers, apply as a whole or not at all. Another edit that
// throws may have been applied in part: run it in Apply(), or drop the editor.
// Save() returns nothing that does not load again.
struct WaveChoice {
    Guid Wave{};
    float Weight = 1;
};
struct RangeCondition {
    Guid Parameter{};
    float Minimum{};
    float Maximum{};
    bool IncludesMaximum = true;
    bool Inverted = false;
};
struct TriggerCondition {
    std::vector<RangeCondition> Ranges; // None: always.
    bool MatchesAny = false; // One condition suffices instead of all.
    std::optional<bool> Stopping = std::nullopt; // Whether the event was told to stop.
};
struct InstrumentChanges {
    std::optional<float> VolumeDecibels;
    std::optional<float> PitchSemitones;
    std::optional<std::int32_t> LoopCount; // -1 repeats without end.
    std::optional<float> Probability; // Percent.
    std::optional<float> MinimumDelayMilliseconds;
    std::optional<float> MaximumDelayMilliseconds;
    std::optional<std::uint32_t> MaximumInstances;
    std::optional<std::uint32_t> Stealing; // 0 rejects, 2 stops the oldest.
    std::optional<std::uint32_t> SourceOffset; // Ticks into the sound.
    std::optional<float> StartOffsetPercent;
    std::optional<TriggerCondition> Trigger;
};
struct PlaylistChanges {
    std::optional<std::uint32_t> PlayMode; // 0 in order, 1 random, 2 shuffled.
    std::optional<std::uint32_t> SelectionMode; // 0 keeps the first choice.
};
struct NestedParameter {
    Guid Parameter{};
    float Value{};
};
struct NestedEvent {
    Guid Event{};
    // Those the instrument sets. Where the event around it has the same
    // parameter, that one drives the nested event instead.
    std::vector<NestedParameter> Parameters;
    float SnapshotIntensity = 100;
};
enum class CommandKind : std::uint32_t { StopEvents, CutEvents, SetParameter, AddToParameter, StartEvent };
struct EventCommand {
    CommandKind Kind = CommandKind::StartEvent;
    Guid Target{}; // An event, or a parameter.
    float Value{}; // For a parameter.
};
struct InstrumentSpec {
    // One of these: waves, an event, a command or the name for a programmer.
    std::vector<WaveChoice> Waves; // One: a single instrument, more: a multi instrument.
    std::uint32_t Start{};
    std::optional<std::uint32_t> Length; // Unset: that of the longest sound.
    bool Asynchronous = false;
    std::optional<Guid> Parameter; // On this parameter's sheet instead of the timeline.
    std::optional<Guid> Track; // A group bus of the event. Unset: its first.
    bool NewTrack = false;
    InstrumentChanges Settings;
    PlaylistChanges Playlist;
    std::optional<Guid> Id;
    std::optional<NestedEvent> Event; // Always asynchronous, as are the next two.
    std::optional<EventCommand> Command;
    std::optional<std::string> Programmer;
    std::optional<Guid> Transition; // On the timeline of this transition, where Start counts from its begin.
};
// A panner that follows the position of an event, at the end of its master track.
struct SpatializerChanges {
    std::optional<Audio::Rolloff> Attenuation; // Linear unless set. Not Custom, which needs the game.
    std::optional<float> MinimumDistance; // 1 and 20 unless set.
    std::optional<float> MaximumDistance;
};
struct EventChanges {
    std::optional<std::uint32_t> MaximumInstances;
    std::optional<std::uint32_t> Stealing; // Studio::StealingMode.
    std::optional<std::uint32_t> Priority;
    std::optional<float> CooldownSeconds;
    std::optional<float> DopplerPercent;
    std::optional<float> MinimumDistance;
    std::optional<float> MaximumDistance;
};
struct EventSpec {
    std::string Path;
    std::optional<Guid> Output; // The bus it plays into; unset: none, as for a master bank.
    std::optional<InstrumentSpec> Instrument;
    bool Looped = false; // Loops the instrument in a loop region over it.
    EventChanges Settings;
    std::optional<Guid> Id;
    std::optional<SpatializerChanges> Spatializer; // Makes the event 3D.
    bool Public = true; // Else only other events can play it.
};
struct BusChanges {
    std::optional<float> VolumeDecibels;
    std::optional<float> PitchSemitones;
    std::optional<std::int32_t> MaximumInstances;
    std::optional<std::int32_t> Stealing;
    std::optional<Guid> Parent;
};
struct ParameterChanges {
    std::optional<std::string> Name;
    std::optional<float> Minimum;
    std::optional<float> Maximum;
    std::optional<float> Default;
    std::optional<float> SeekSpeed; // Up to FEV 142.
    std::optional<float> DescendingSeekSpeed;
    std::optional<std::vector<std::string>> Labels; // From FEV 139 on.
};
struct TransitionChanges {
    std::optional<std::uint32_t> Start;
    std::optional<std::uint32_t> End;
    std::optional<Guid> Destination;
    std::optional<float> Probability;
    std::optional<TriggerCondition> Trigger;
    std::optional<Studio::QuantizationMode> Quantization;
    std::optional<std::uint32_t> QuantizationInterval; // Bars or eighth notes.
    std::optional<bool> Relative; // Keeps the distance from the start of the region.
    std::optional<bool> Inverted; // Counts that distance back from the end.
    std::optional<std::size_t> Order; // Among the transitions of the event. Of several at one position the first wins.
};
struct TransitionSpec {
    std::uint32_t Start{};
    std::optional<std::uint32_t> End; // Unset: a transition marker at the start.
    Guid Destination{}; // A marker. One with a length is a destination region.
    bool Magnet = false; // Leads to its destination from anywhere outside of it.
    TransitionChanges Settings;
    std::optional<Guid> Id;
};
struct AutomationPoint {
    float Position{}; // Ticks on the timeline, else the parameter's value.
    float Value{}; // As the property has it: decibels, semitones, percent, 0 to 1 for a fade.
    float Tension{};
    Studio::Interpolation Type{};
};
struct TransitionFade {
    Guid Track{};
    std::vector<AutomationPoint> Points; // 0 to 1, over the ticks of the transition timeline.
};
// What plays between leaving the source and arriving at the destination.
struct TransitionTimeline {
    std::uint32_t Length{};
    std::uint32_t SourceLength{}; // The source plays on for so long.
    std::uint32_t DestinationLength{}; // The destination starts so long before the end.
    std::vector<TransitionFade> SourceFades;
    std::vector<TransitionFade> DestinationFades;
};
enum class AutomatedProperty : std::uint32_t { Volume = 0, Pitch = 1, Fade = 4, StartOffset = 11 };
class DocumentEditor {
public:
    explicit DocumentEditor(Document bank, std::optional<Document> strings = std::nullopt);
    const Document& GetBank() const;
    // Runs edits as one: when they throw, the bank and its paths stay as they were.
    // Let what an edit throws leave `edits`; one caught inside may stay half done.
    void Apply(const std::function<void()>& edits);
    // A path from either bank, or a GUID in braces.
    Guid Resolve(std::string_view text) const;
    std::string GetPath(const Guid& id) const; // Empty when unnamed.
    const std::vector<CatalogEntry>& GetCatalog() const;

    std::vector<Guid> GetTracks(const Guid& event) const; // Without its master track.
    Guid GetMasterTrack(const Guid& event) const;
    std::vector<Guid> GetInstruments(const Guid& event) const; // On its timeline and sheets.

    Guid AddWave(std::uint32_t bank, std::uint32_t sample, LoadingMode mode = LoadingMode::Compressed, std::optional<Guid> id = std::nullopt);
    // The first wave of that sample; adds one if there is none.
    Guid RequireWave(std::uint32_t bank, std::uint32_t sample);
    Guid RequireWave(std::string_view sampleName);
    void SetWave(const Guid& wave, std::uint32_t bank, std::uint32_t sample, std::optional<LoadingMode> mode = std::nullopt);
    void RemoveWave(const Guid& wave);
    std::uint32_t GetWaveLength(const Guid& wave) const;

    Guid AddEvent(const EventSpec& spec);
    Guid CloneEvent(const Guid& event, const std::string& path, std::optional<Guid> id = std::nullopt);
    void RemoveEvent(const Guid& event);
    void ClearTimeline(const Guid& event);
    void SetEvent(const Guid& event, const EventChanges& changes);
    void SetEventOutput(const Guid& event, const Guid& bus);
    void AddSpatializer(const Guid& event, const SpatializerChanges& changes = {});
    void SetSpatializer(const Guid& event, const SpatializerChanges& changes);
    void RemoveSpatializer(const Guid& event);

    Guid AddInstrument(const Guid& event, const InstrumentSpec& spec);
    void RemoveInstrument(const Guid& event, const Guid& instrument);
    void SetInstrument(const Guid& instrument, const InstrumentChanges& changes);
    void SetInstrumentWave(const Guid& instrument, const Guid& wave);
    void SetNestedEvent(const Guid& instrument, const NestedEvent& source);
    void SetCommand(const Guid& instrument, const EventCommand& command);
    void MoveInstrument(const Guid& event, const Guid& instrument, std::uint32_t start);
    // Ripple moves what follows the old end, loop regions around it included.
    void ResizeInstrument(const Guid& event, const Guid& instrument, std::uint32_t length, bool ripple = false);
    std::uint32_t GetInstrumentLength(const Guid& instrument) const; // Of its longest sound, in ticks.
    Guid AddPlaylistEntry(const Guid& instrument, const WaveChoice& choice, std::optional<std::size_t> index = std::nullopt);
    void RemovePlaylistEntry(const Guid& instrument, std::size_t index);
    void SetPlaylistWeight(const Guid& instrument, std::size_t index, float weight);
    void SetPlaylist(const Guid& instrument, const PlaylistChanges& changes);

    Guid AddMarker(const Guid& event, const std::string& name, std::uint32_t position, std::uint32_t length = 0);
    void SetMarker(const Guid& event, const Guid& marker, std::optional<std::string> name, std::optional<std::uint32_t> position, std::optional<std::uint32_t> length);
    void RemoveMarker(const Guid& event, const Guid& marker);
    // Returns the marker at the start of the region, which stands for it.
    Guid AddLoopRegion(const Guid& event, std::uint32_t start, std::uint32_t length);
    Guid AddLoopRegion(const Guid& event, const Guid& instrument); // Around the instrument.
    void SetLoopRegion(const Guid& event, const Guid& region, std::uint32_t start, std::uint32_t length);
    void RemoveLoopRegion(const Guid& event, const Guid& region);
    void SetTransition(const Guid& event, const Guid& transition, const TransitionChanges& changes);
    void RemoveTransition(const Guid& event, const Guid& transition);
    Guid AddTransition(const Guid& event, const TransitionSpec& spec);
    // Instruments on the transition timeline stay when it changes.
    void SetTransitionTimeline(const Guid& event, const Guid& transition, const TransitionTimeline& timeline);
    void RemoveTransitionTimeline(const Guid& event, const Guid& transition);
    std::optional<TransitionTimeline> GetTransitionTimeline(const Guid& event, const Guid& transition) const;
    // Holds the timeline while its condition is met, until a key off.
    void AddSustainPoint(const Guid& event, std::uint32_t position, const TriggerCondition& trigger = {});
    void SetSustainPoint(const Guid& event, std::uint32_t position, std::optional<std::uint32_t> newPosition, const std::optional<TriggerCondition>& trigger);
    void RemoveSustainPoint(const Guid& event, std::uint32_t position);
    Guid AddTempoMarker(const Guid& event, std::uint32_t position, float beatsPerMinute, std::uint32_t numerator = 4, std::uint32_t denominator = 4);
    void SetTempoMarker(const Guid& event, const Guid& marker, std::optional<std::uint32_t> position, std::optional<float> beatsPerMinute, std::optional<std::uint32_t> numerator, std::optional<std::uint32_t> denominator);
    void RemoveTempoMarker(const Guid& event, const Guid& marker);

    void SetBus(const Guid& bus, const BusChanges& changes);

    // Gives the event a parameter of its own, or one that the bank has already.
    Guid AddParameter(const Guid& event, const ParameterChanges& parameter);
    void AttachParameter(const Guid& event, const Guid& parameter);
    void RemoveParameter(const Guid& event, const Guid& parameter);
    void SetParameter(const Guid& parameter, const ParameterChanges& changes);

    // Draws a property of something that the event owns over its timeline or over
    // a parameter: of an instrument, a bus, an effect, a send, a modulator, the
    // event itself or, for a snapshot, its intensity and entries. Returns the
    // controller.
    Guid AddAutomation(const Guid& event, const Guid& target, AutomatedProperty property, std::optional<Guid> parameter, const std::vector<AutomationPoint>& points);
    Guid AddAutomation(const Guid& event, const Guid& target, std::uint32_t property, std::optional<Guid> parameter, const std::vector<AutomationPoint>& points);
    void SetAutomation(const Guid& controller, const std::vector<AutomationPoint>& points);
    void RemoveAutomation(const Guid& controller);
    std::vector<AutomationPoint> GetAutomation(const Guid& controller) const;

    // The number of a property by its name: volume, cutoff, attack_ms.
    std::uint32_t FindProperty(const Guid& target, std::string_view name) const;
    // Of an entry of a snapshot, to automate or modulate the snapshot by.
    std::uint32_t FindProperty(const Guid& snapshot, const Guid& target, std::uint32_t property) const;

    // Effects. FMOD Studio puts a preset on many buses as one effect: changes
    // apply to all of them unless it is split off first.
    EffectChain GetEffectChain(const Guid& bus) const;
    std::vector<EffectParameterValue> GetEffectParameters(const Guid& effect) const; // Without data.
    Guid AddEffect(const EffectPlace& place, std::string_view effect, const EffectChanges& changes = {}, std::optional<Guid> id = std::nullopt);
    void ShareEffect(const EffectPlace& place, const Guid& effect); // Puts it, or a send, on another bus as well.
    void MoveEffect(const Guid& bus, const Guid& effect, const EffectPlace& place); // The index counts without it.
    Guid SplitEffect(const Guid& bus, const Guid& effect); // Gives the bus a copy for itself.
    void SetEffect(const Guid& effect, const EffectChanges& changes); // Sends can be bypassed too.
    void RemoveEffect(const Guid& bus, const Guid& effect); // Also sends and sidechains.
    Guid AddSend(const EffectPlace& place, const Guid& returnBus, float decibels, std::optional<Guid> id = std::nullopt);
    void SetSend(const Guid& send, const SendChanges& changes);
    // A point of a bus that compressors and followers listen to.
    Guid AddSidechain(const EffectPlace& place, const SidechainChanges& changes, std::optional<Guid> id = std::nullopt);
    void SetSidechain(const Guid& sidechain, const SidechainChanges& changes);

    // Buses and VCAs. Their paths change along with them. What is in use cannot be removed.
    Guid AddBus(const BusSpec& spec);
    void RenameBus(const Guid& bus, const std::string& name);
    void RemoveBus(const Guid& bus);
    Guid AddVolumeControl(const std::string& name, const VolumeControlChanges& changes, std::optional<Guid> id = std::nullopt);
    void SetVolumeControl(const Guid& control, const VolumeControlChanges& changes);
    void RemoveVolumeControl(const Guid& control);

    // Snapshots, by the event that stands for each; CloneEvent and RemoveEvent apply too.
    Guid AddSnapshot(const std::string& path, const SnapshotChanges& changes = {}, std::optional<Guid> id = std::nullopt);
    void SetSnapshot(const Guid& snapshot, const SnapshotChanges& changes);
    std::vector<SnapshotEntry> GetSnapshotEntries(const Guid& snapshot) const;
    void SetSnapshotEntry(const Guid& snapshot, const SnapshotEntry& entry); // Adds or changes it.
    void RemoveSnapshotEntry(const Guid& snapshot, const Guid& target, std::uint32_t property);

    Guid AddModulator(const ModulatorSpec& spec);
    ModulatorSettings GetModulator(const Guid& modulator) const;
    void SetModulator(const Guid& modulator, const ModulatorSettings& settings);
    void RemoveModulator(const Guid& modulator);

    // Sounds that programmer instruments find by key. All of a bank's keys
    // lead into one of its sound banks.
    AudioTable GetAudioTable() const;
    void SetAudioKey(std::string_view key, std::uint32_t soundBank, std::uint32_t sample); // Adds or changes.
    void SetAudioKey(std::uint64_t key, std::uint32_t soundBank, std::uint32_t sample);
    void RemoveAudioKey(std::string_view key);
    void RemoveAudioKey(std::uint64_t key);

    void SetPath(const Guid& id, const std::string& path); // Adds or renames.
    void RemovePath(const Guid& id);

    // Serialise, read back and check. Throws rather than return a bank with a
    // reference that did not dangle before. `others` are banks loaded beside it.
    std::string Save(const std::vector<std::string_view>& others = {}) const;
    bool HasStrings() const;
    bool HasChangedPaths() const;
    std::string SaveStrings() const;
private:
    using Node = Document::Node;
    Document bank;
    std::optional<Document> strings;
    std::uint32_t version{};
    std::vector<CatalogEntry> catalog;
    bool pathsChanged{};
    mutable std::map<std::string, std::map<Guid, std::size_t>> index;
    mutable std::shared_ptr<const Sources> sources;
    std::string identitySeed;
    std::uint64_t created{};

    Node* collection(std::string_view form);
    const Node* collection(std::string_view form) const;
    Node& requireCollection(std::string_view form);
    static Guid identity(const Node& node);
    Node* find(std::string_view form, const Guid& id);
    const Node* find(std::string_view form, const Guid& id) const;
    Node& require(std::string_view form, const Guid& id);
    const Node& require(std::string_view form, const Guid& id) const;
    Node* findInstrument(const Guid& id);
    const Node* findInstrument(const Guid& id) const;
    Node& requireInstrument(const Guid& id);
    const Node& requireInstrument(const Guid& id) const;
    std::string formOf(const Guid& id) const;
    void insert(std::string_view form, Node node);
    void erase(const std::set<Guid>& ids);
    void set(Node& leaf, std::string value);
    Guid newGuid(std::string_view purpose, std::optional<Guid> wanted = std::nullopt);
    const Sources& readSources() const;
    std::optional<Guid> user(const std::set<Guid>& ids) const;
    void removeHashes(const std::set<Guid>& ids);

    std::set<Guid> owned(const Guid& event) const;
    void collectProperties(const Node& owner, std::set<Guid>& result) const;
    void collectInstrument(const Guid& id, std::set<Guid>& result) const;
    void collectBus(std::string_view form, const Guid& id, std::set<Guid>& result) const;
    void dropControllers(const std::set<Guid>& ids);

    Node& timelineOf(const Guid& event);
    const Node& timelineOf(const Guid& event) const;
    Node& timelineBody(const Guid& event);
    std::vector<Guid> eventInstruments(const Guid& event) const;
    void refresh(const Guid& event);
    void refreshUsers(const Guid& object); // Of an instrument, a wave or a nested event.
    // Empty when the answer lies in another bank.
    std::optional<bool> isOneshot(const Guid& event) const;
    std::optional<bool> instrumentOneshot(const Guid& id) const;
    std::optional<bool> streams(const Guid& instrument) const;
    void countEvents(int change);
    // Whether a spatializer or a nested event places the event in space.
    bool isSpatial(const Guid& event) const;
    void clearSpatial(const Guid& event); // After something of the kind went.
    Node* spatializer(const Guid& event);
    const Node* spatializer(const Guid& event) const;
    Node* findTransition(const Guid& event, const Guid& transition); // Or the loop region that it closes.
    Node& requireTransition(const Guid& event, const Guid& transition);
    const Node& requireTransition(const Guid& event, const Guid& transition) const;
    void setEventLayout(const Guid& event, std::uint32_t layout);
    Guid addEvent(const EventSpec& spec);
    Guid addInstrument(const Guid& event, const InstrumentSpec& spec);
    bool contains(const Guid& instrument, const Guid& object) const; // A wave, an event or an instrument.
    void requireNestable(const NestedEvent& source, const std::optional<Guid>& parent) const;
    void requireTarget(const EventCommand& command) const;
    std::string encodeNested(const NestedEvent& source) const;
    std::uint32_t sourceLayout(const InstrumentSpec& spec) const;
    std::pair<std::string, Node> sourceInstrument(const Guid& id, const InstrumentSpec& spec, const Guid& owner, const Guid& bus);

    Node instrumentSettings(const Guid& owner, const Guid& bus, std::uint32_t channelLayout);
    Node waveInstrument(const Guid& id, const Guid& wave, const Guid& owner, const Guid& bus);
    std::uint32_t channelLayout(const Guid& wave) const;
    std::string encodeTrigger(const TriggerCondition& trigger) const;
    Guid layoutOf(const Guid& event, const Guid& parameter) const;
    void addLayout(const Guid& event, const Guid& parameter);
    std::string encodeCurve(const Guid& curve, const Guid& controller, const std::vector<AutomationPoint>& points, bool timeline, const Detail::PropertySetup& setup) const;
    bool followsTimeline(const Guid& controller) const;
    std::vector<std::uint32_t> curveTicks(const Guid& controller) const;
    void setCurveTicks(const Guid& controller, const std::vector<std::uint32_t>& ticks);
    void setPannerRange(const Guid& bus, std::optional<float> minimum, std::optional<float> maximum, bool always);
    void saveCatalog();
    void insertTimeline(const Guid& id);
    void insertEvent(const Guid& id, const Guid& snapshot, const Guid& timeline, const Guid& input, const Guid& master, std::uint32_t flags, float minimumDistance, float maximumDistance);

    unsigned applying{};
    const Node& requireBus(const Guid& id) const;
    Node& requireBus(const Guid& id);
    bool isMixerBus(const Node& bus) const;
    bool isMixerObject(const Guid& id) const;
    bool ownedBySome(const Guid& target) const; // By some event, not by the mixer.
    std::optional<Guid> eventOf(const Guid& bus) const; // Whose track it is.
    std::vector<Guid> effectUsers(const Guid& effect) const;
    bool isSpatializer(const Node& effect) const;
    void setChain(const Guid& bus, const EffectChain& chain);
    void place(const EffectPlace& place, const Guid& effect);
    void take(const Guid& bus, const Guid& effect);
    bool soundsSpatial(const Guid& bus) const;
    void refreshSpatial(const Guid& bus, bool before);
    void checkSend(const Guid& bus, const Guid& target) const;
    void linkCompressor(const Guid& id);
    void unlinkSidechains(const Guid& id);
    void checkSidechain(const Guid& sidechain, const Guid& listener) const;
    void followSidechain(const Guid& sidechain, const Guid& modulator);
    bool hasCatalog() const;
    void movePaths(const std::string& from, const std::string& to);
    void reroute(const Guid& bus, const Guid& parent);
    Guid snapshotOf(const Guid& event) const;
    std::vector<SnapshotEntry> snapshotEntries(const Node& snapshot) const;
    bool inSnapshot(const Guid& target, std::uint32_t property) const;
    Guid propertyOwner(const Guid& id) const;
    std::uint32_t objectType(std::string_view form, const Node& object) const;
    Detail::PropertySetup propertyOf(const Guid& id, std::uint32_t property) const;
    Node& requireProperty(const Guid& id, std::uint32_t property); // Lists it, with its mapping, if it is not yet.
    void releaseProperty(const Guid& owner, std::uint32_t property);
    void dropMappings(const std::set<Guid>& ids); // Those that nothing uses any more.
};
}
#endif
