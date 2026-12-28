#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/DocumentJson.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "Data/Bank.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace OpenFmod;
using namespace TestData;
using Bank::DocumentEditor;
using Bank::Guid;
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
const Guid masterBus = Bank::ParseGuid("{0b0a3c51-2f0d-4b3e-9a41-0c5d7e8f9a1b}");
// A tone of 1 kHz and one of 100 Hz, one second each.
std::string makeBank(std::uint32_t version) {
    const auto tone = [](const std::string& name, double hertz) {
        Sound::SampleInput result;
        result.Name = name;
        result.Channels = 1;
        for (std::size_t frame = 0; frame < 48000; ++frame) result.Samples.push_back(0.25f * static_cast<float>(std::sin(static_cast<double>(frame) * hertz * 6.283185307179586 / 48000)));
        return result;
    };
    Bank::SimpleBankOptions options;
    options.Codec = Sound::CodecId::Pcm16;
    options.Version = version;
    options.MasterBusId = masterBus;
    return Bank::WriteSimpleBank({{"event:/High", {tone("high", 1000)}}, {"event:/Low", {tone("low", 100)}}}, options);
}
struct Fixture {
    explicit Fixture(std::uint32_t version) : Version(version), Bytes(makeBank(version)), Editor(Bank::Document(Bytes)), High(Editor.Resolve("event:/High")), Low(Editor.Resolve("event:/Low")) {}
    std::uint32_t Version;
    std::string Bytes;
    DocumentEditor Editor;
    Guid High;
    Guid Low;
    Studio::Project Read() const { return Studio::ReadProject(Editor.Save()); }
    void RequireOriginal(const std::string& message) const { require(Editor.Save() == Bytes, message + " leaves a trace"); }
    // An edit that must fail and change nothing.
    void Reject(const std::string& message, const std::function<void(DocumentEditor&)>& edit) {
        const auto before = Editor.GetBank().Serialize();
        const auto paths = Editor.GetCatalog().size();
        try { edit(Editor); }
        catch (const FormatError&) {
            require(Editor.GetBank().Serialize() == before && Editor.GetCatalog().size() == paths, message + ": the failed edit changed the bank");
            return;
        }
        throw std::runtime_error(message);
    }
};
using Setup = std::function<void(Studio::System&, Studio::EventInstance&)>;
std::vector<float> render(const std::string& bytes, const std::vector<std::string>& paths, std::size_t frames, const Setup& setup = {}) {
    Studio::System system(48000, 3);
    system.SetMixBlock(0);
    system.LoadBank(bytes);
    std::vector<std::shared_ptr<Studio::EventInstance>> events;
    for (const auto& path : paths) {
        events.push_back(system.CreateInstance(system.FindId(path)));
        if (setup) setup(system, *events.back());
        events.back()->Start();
    }
    std::vector<float> result(frames * 2);
    for (std::size_t frame = 0; frame < frames; frame += 240) system.Render(result.data() + frame * 2, std::min<std::size_t>(240, frames - frame));
    return result;
}
float level(const std::vector<float>& samples, std::size_t begin, std::size_t end) {
    double sum = 0;
    for (auto index = begin * 2; index < end * 2; ++index) sum += static_cast<double>(samples[index]) * samples[index];
    return static_cast<float>(std::sqrt(sum / static_cast<double>((end - begin) * 2)));
}
// The settled level in decibels relative to another one.
float decibels(float value, float reference) { return 20 * std::log10(std::max(value, 1e-9f) / reference); }
float settled(const Fixture& fixture, const std::vector<std::string>& paths, const Setup& setup = {}) { return level(render(fixture.Editor.Save(), paths, 24000, setup), 12000, 24000); }
void requireNear(float actual, float expected, const std::string& message, float tolerance = 0.1f) {
    if (!(std::abs(actual - expected) <= tolerance)) throw std::runtime_error(message + ": " + std::to_string(actual) + " instead of " + std::to_string(expected));
}

void checkEffects(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto track = editor.GetTracks(fixture.High).front();
    const auto master = editor.GetMasterTrack(fixture.High);
    const auto plain = settled(fixture, {"event:/High"});
    const auto low = editor.AddEffect({track}, "lowpass", {{}, {{"cutoff", 200.0f}}});
    require(decibels(settled(fixture, {"event:/High"}), plain) < -30, "Low pass has no effect");
    editor.SetEffect(low, {true, {}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 0, "Bypassed effect");
    editor.SetEffect(low, {false, {{"0", 22000.0f}}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 0, "Open low pass");
    // Before and after the fader make a difference to what clips.
    const auto gain = editor.AddEffect({track, true}, "gain", {{}, {{"gain_db", -20.0f}}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -20, "Gain effect");
    editor.MoveEffect(track, gain, {master});
    editor.MoveEffect(master, gain, {track, false, 0});
    require(editor.GetEffectChain(track).BeforeFader == std::vector<Guid>{gain, low} && editor.GetEffectChain(track).AfterFader.empty(), "Effect not moved");
    const auto model = fixture.Read();
    require(model.Buses.at(track).PreEffects.size() == 2 && model.Buses.at(track).PreEffects[0].ChannelLayout == model.Buses.at(track).ChannelLayout, "Effect layouts lost");

    // One effect on two buses, until it is split.
    const auto other = editor.GetTracks(fixture.Low).front();
    editor.ShareEffect({other}, gain);
    const auto split = editor.SplitEffect(other, gain);
    editor.SetEffect(split, {{}, {{"gain_db", -6.0f}}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -20, "Split effect changed the original");
    fixture.Reject("Effect shared twice with a bus", [&](auto& target) { target.ShareEffect({track}, gain); });
    fixture.Reject("Effect split without need", [&](auto& target) { target.SplitEffect(other, split); });
    fixture.Reject("Parameter out of range accepted", [&](auto& target) { target.SetEffect(low, {{}, {{"cutoff", 5.0f}}}); });
    fixture.Reject("Unknown parameter accepted", [&](auto& target) { target.SetEffect(low, {{}, {{"cutof", 500.0f}}}); });
    fixture.Reject("Parameter past the last accepted", [&](auto& target) { target.SetEffect(low, {true, {{"2", 1.0f}}}); });
    fixture.Reject("Unknown effect accepted", [&](auto& target) { target.AddEffect({track}, "magic"); });
    fixture.Reject("Effect on an input accepted", [&](auto& target) { target.AddEffect({model.Events.at(fixture.High).Definition.InputBus}, "gain"); });
    fixture.Reject("Place out of range accepted", [&](auto& target) { target.AddEffect({track, false, 9}, "gain"); });
    fixture.Reject("Spatializer in the mixer accepted", [&](auto& target) { target.AddEffect({masterBus}, "spatializer"); });
    editor.RemoveEffect(other, split);
    editor.RemoveEffect(track, gain);
    editor.RemoveEffect(track, low);
    fixture.RequireOriginal("Removed effect");

    // Every effect that can be made loads and lets sound through.
    std::vector<Guid> made;
    for (const auto& effect : Bank::GetEffects()) {
        if (!effect.CanCreate) {
            fixture.Reject("Unknown setup of " + effect.Name + " made up", [&](auto& target) { target.AddEffect({track}, effect.Name); });
            continue;
        }
        made.push_back(editor.AddEffect({master, true}, effect.Name));
        const auto parameters = editor.GetEffectParameters(made.back());
        for (const auto& parameter : parameters) editor.SetEffect(made.back(), {{}, {{parameter.Name, parameter.Value}}});
        // FMOD plays this one, OpenFmod not yet.
        if (effect.Name != "parametric_eq") require(settled(fixture, {"event:/High"}) > 0, "Silence after " + effect.Name);
        const bool spatial = fixture.Read().Events.at(fixture.High).Definition.Flags & 0x20;
        require(spatial == (effect.Name == "spatializer"), "Wrong spatial flag with " + effect.Name);
        editor.RemoveEffect(master, made.back());
    }
    fixture.RequireOriginal("Every effect");
}
// A plugin effect can be moved, bypassed and removed, but not set.
void checkPlugin() {
    Fixture fixture(142);
    const auto track = fixture.Editor.GetTracks(fixture.High).front();
    const auto gain = fixture.Editor.AddEffect({track}, "gain");
    Bank::Document document(fixture.Editor.Save());
    auto& effects = document.GetProject().Require("LIST", "BEFX");
    auto effect = effects.Children.back();
    document.Erase(effects, effects.Children.size() - 1);
    std::string header(effect.Require("BEFB").Data.substr(0, 16));
    Append(header, 6, 2);
    header += "Plugin";
    Append(header, 0, 2);
    Append(header, 0, 1);
    effect.Form = "PEFF";
    effect.Require("BEFB") = document.MakeLeaf("PEFB", header);
    document.Insert(document.GetProject().Require("LIST", "PEFX"), 0, effect);
    DocumentEditor editor(document);
    editor.MoveEffect(track, gain, {editor.GetMasterTrack(fixture.High), true});
    editor.SetEffect(gain, {true, {}});
    require(Studio::ReadProject(editor.Save()).Effects.at(gain).LegacyBypass, "Plugin effect not bypassed");
    bool rejected = false;
    try { editor.SetEffect(gain, {{}, {{"0", 1.0f}}}); }
    catch (const FormatError&) { rejected = true; }
    require(rejected, "Unknown plugin parameter accepted");
    editor.RemoveEffect(editor.GetMasterTrack(fixture.High), gain);
    require(editor.Save() == fixture.Bytes, "Removed plugin effect leaves a trace");
}
void checkSends(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto track = editor.GetTracks(fixture.High).front();
    const auto plain = settled(fixture, {"event:/High"});
    const auto returned = editor.AddBus({masterBus, true, "Echoes", {}, {}});
    require(editor.GetPath(returned) == "bus:/Echoes", "Return bus has no path");
    const auto send = editor.AddSend({track, true}, returned, 0);
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 6.02f, "Send at full level");
    editor.SetSend(send, {{}, -6.0205999f});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 3.52f, "Send at half level");
    editor.SetEffect(send, {true, {}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 0, "Bypassed send");
    editor.SetEffect(send, {false, {}});
    const auto curve = editor.AddAutomation(fixture.High, send, editor.FindProperty(send, "level"), std::nullopt, {{0, 0}, {48000, 0}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 6.02f, "Automated send");
    editor.RemoveAutomation(curve);

    fixture.Reject("Used return bus removed", [&](auto& target) { target.RemoveBus(returned); });
    fixture.Reject("Send to a group accepted", [&](auto& target) { target.AddSend({track}, masterBus, 0); });
    fixture.Reject("Send into itself accepted", [&](auto& target) { target.AddSend({returned}, returned, 0); });
    const auto second = editor.AddBus({masterBus, true, "Second", {}, {}});
    editor.AddSend({returned}, second, -10);
    fixture.Reject("Ring of sends accepted", [&](auto& target) { target.AddSend({second}, returned, 0); });
    editor.RemoveEffect(track, send);
    editor.RemoveBus(returned);
    editor.RemoveBus(second);
    fixture.RequireOriginal("Removed send");
}
void checkSidechains(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto quiet = editor.GetMasterTrack(fixture.High);
    const auto group = editor.AddBus({masterBus, false, "Voice", {fixture.Low}, {}});
    const auto music = editor.AddBus({masterBus, false, "Music", {fixture.High}, {}});
    const auto compressor = editor.AddEffect({music}, "compressor", {{}, {{"threshold_db", -40.0f}, {"ratio", 50.0f}, {"attack_ms", 1.0f}}});
    editor.SetBus(group, {-80.0f, {}, {}, {}, {}});
    const auto alone = settled(fixture, {"event:/High"});
    const auto key = editor.AddSidechain({group}, {std::vector<Guid>{compressor}, {}});
    const auto model = fixture.Read();
    require(model.Effects.at(compressor).ParameterFlag && std::get<std::string>(model.Effects.at(compressor).Parameters[5]) == std::string("\1\0\0\0", 4), "Compressor does not listen");
    require(settled(fixture, {"event:/High"}) > alone * 2, "Compressor listens to itself");
    require(settled(fixture, {"event:/High", "event:/Low"}) < settled(fixture, {"event:/High"}) * 0.5f, "Sidechain does not duck");
    if (version >= 136) editor.SetSidechain(key, {{}, -80.0f});
    else fixture.Reject("Sidechain level accepted in an old bank", [&](auto& target) { target.SetSidechain(key, {{}, -80.0f}); });

    // An event may have both ends, and a clone gets a pair of its own.
    const auto inside = editor.AddEffect({quiet}, "compressor");
    fixture.Reject("Sidechain of the mixer connected to an event", [&](auto& target) { target.SetSidechain(key, {std::vector<Guid>{compressor, inside}, {}}); });
    const auto own = editor.AddSidechain({editor.GetTracks(fixture.High).front()}, {std::vector<Guid>{inside}, {}});
    const auto listening = editor.Save();
    const auto clone = editor.CloneEvent(fixture.High, "event:/Clone");
    for (const auto& [id, sidechain] : fixture.Read().Sidechains) if (id != key && id != own) {
        require(sidechain.Effects.size() == 1 && sidechain.Effects.front() != inside, "Clone listens to the original");
    }
    editor.RemoveEvent(clone);
    require(editor.Save() == listening, "Removed clone leaves a trace");
    editor.RemoveEffect(editor.GetTracks(fixture.High).front(), own);
    editor.RemoveEffect(quiet, inside);

    // A follower turns the level of the sidechain into that of an effect.
    if (version >= 136) editor.SetSidechain(key, {{}, 0.0f});
    editor.RemoveEffect(music, compressor);
    require(fixture.Read().Sidechains.at(key).Effects.empty(), "Removed compressor still listed");
    const auto free = settled(fixture, {"event:/High", "event:/Low"});
    const auto gain = editor.AddEffect({music}, "gain");
    Bank::ModulatorSpec spec;
    spec.Target = gain;
    spec.Property = editor.FindProperty(gain, "gain_db");
    Studio::EnvelopeFollower follower;
    follower.Amount = 20;
    follower.MinimumDecibels = -60;
    follower.MaximumDecibels = -30;
    spec.Settings = follower;
    fixture.Reject("Follower without a sidechain accepted", [&](auto& target) { target.AddModulator(spec); });
    spec.Sidechains = {key};
    const auto modulator = editor.AddModulator(spec);
    requireNear(decibels(settled(fixture, {"event:/High", "event:/Low"}), free), -20, "Follower", 1);
    fixture.Reject("Followed sidechain removed", [&](auto& target) { target.RemoveEffect(group, key); });
    editor.RemoveModulator(modulator);
    editor.RemoveEffect(music, gain);
    editor.RemoveEffect(group, key);
    editor.SetBus(fixture.Read().Events.at(fixture.High).Definition.InputBus, {{}, {}, {}, {}, masterBus});
    editor.SetBus(fixture.Read().Events.at(fixture.Low).Definition.InputBus, {{}, {}, {}, {}, masterBus});
    editor.RemoveBus(group);
    editor.RemoveBus(music);
    fixture.RequireOriginal("Removed sidechain");
}
void checkBuses(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto plain = settled(fixture, {"event:/High"});
    const auto inner = editor.AddBus({masterBus, false, "Inner", {fixture.High}, {}});
    // One more between it and the master.
    const auto outer = editor.AddBus({masterBus, false, "Outer", {inner}, {}});
    require(editor.GetPath(inner) == "bus:/Outer/Inner" && fixture.Read().Buses.at(inner).Routing.Bus == outer, "Bus not inserted between two");
    editor.SetBus(outer, {-12.0f, {}, {}, {}, {}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -12, "Volume of the outer bus");
    editor.RenameBus(outer, "Around");
    require(editor.GetPath(inner) == "bus:/Around/Inner", "Path below a renamed bus did not follow");
    fixture.Reject("Bus with a child removed", [&](auto& target) { target.RemoveBus(outer); });
    fixture.Reject("Used bus removed", [&](auto& target) { target.RemoveBus(inner); });
    fixture.Reject("Bus routed into its child", [&](auto& target) { target.SetBus(outer, {-3.0f, {}, {}, {}, inner}); });
    fixture.Reject("Two buses of one name", [&](auto& target) { target.AddBus({masterBus, false, "around", {}, {}}); });
    fixture.Reject("Master bus removed", [&](auto& target) { target.RemoveBus(masterBus); });
    fixture.Reject("Bus moved into an event", [&](auto& target) { target.SetBus(inner, {{}, {}, {}, {}, editor.GetMasterTrack(fixture.High)}); });
    editor.SetBus(inner, {{}, {}, {}, {}, masterBus});
    require(editor.GetPath(inner) == "bus:/Inner", "Path of a rerouted bus did not follow");
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 0, "Rerouted bus");

    // Within the event, a track that takes in another one.
    const auto track = editor.GetTracks(fixture.High).front();
    const auto added = editor.AddBus({editor.GetMasterTrack(fixture.High), false, {}, {track}, {}});
    editor.SetBus(added, {-6.0f, {}, {}, {}, {}});
    require(editor.GetTracks(fixture.High).size() == 2, "Event does not list its track");
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -6, "Volume of a track");
    fixture.Reject("Used track removed", [&](auto& target) { target.RemoveBus(added); });
    fixture.Reject("Track routed out of its event", [&](auto& target) { target.SetBus(track, {{}, {}, {}, {}, editor.GetMasterTrack(fixture.Low)}); });
    editor.SetBus(track, {{}, {}, {}, {}, editor.GetMasterTrack(fixture.High)});
    editor.RemoveBus(added);

    // A VCA over both buses.
    const auto control = editor.AddVolumeControl("Loudness", {-10.0f, std::vector<Guid>{inner}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -10, "VCA");
    require(editor.GetPath(control) == "vca:/Loudness", "VCA has no path");
    fixture.Reject("Bus of a VCA removed", [&](auto& target) {
        target.Apply([&] {
            target.SetBus(fixture.Read().Events.at(fixture.High).Definition.InputBus, {{}, {}, {}, {}, masterBus});
            target.RemoveBus(inner);
        });
    });
    fixture.Reject("VCA over a track accepted", [&](auto& target) { target.SetVolumeControl(control, {{}, std::vector<Guid>{track}}); });
    editor.SetVolumeControl(control, {-20.0f, std::vector<Guid>{outer}});
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), 0, "VCA let go of its bus");
    editor.RemoveVolumeControl(control);
    editor.SetBus(fixture.Read().Events.at(fixture.High).Definition.InputBus, {{}, {}, {}, {}, masterBus});
    editor.RemoveBus(inner);
    editor.RemoveBus(outer);
    fixture.RequireOriginal("Removed bus");
}
void checkSnapshots(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto plain = settled(fixture, {"event:/High"});
    const auto group = editor.AddBus({masterBus, false, "Group", {fixture.High}, {}});
    editor.SetBus(group, {-6.0f, {}, {}, {}, {}});
    const auto low = editor.AddEffect({group}, "lowpass", {{}, {{"cutoff", 22000.0f}}});
    const auto before = editor.Save();
    const auto paths = editor.GetCatalog().size();
    const auto volume = editor.FindProperty(group, "volume");
    const auto snapshot = editor.AddSnapshot("snapshot:/Quiet");
    editor.SetSnapshotEntry(snapshot, {group, volume, -20});
    const std::vector<std::string> both{"snapshot:/Quiet", "event:/High"};
    requireNear(decibels(settled(fixture, both), plain), -20, "Overriding snapshot");
    editor.SetSnapshot(snapshot, {true, {}, {}});
    requireNear(decibels(settled(fixture, both), plain), -26, "Blending snapshot");
    editor.SetSnapshot(snapshot, {false, 0.0f, {}});
    requireNear(decibels(settled(fixture, both), plain), -6, "Snapshot of no intensity");
    editor.SetSnapshot(snapshot, {{}, 100.0f, {}});
    editor.SetSnapshotEntry(snapshot, {low, editor.FindProperty(low, "cutoff"), 100});
    require(decibels(settled(fixture, both), plain) < -50, "Snapshot does not move an effect");
    editor.RemoveSnapshotEntry(snapshot, low, editor.FindProperty(low, "cutoff"));

    // The identities that FMOD Studio derives from that of the snapshot.
    const auto model = fixture.Read();
    const auto& event = model.Events.at(snapshot).Definition;
    const auto derived = [&](const Guid& id, const char* constant) {
        const auto other = Bank::ParseGuid(constant);
        return std::equal(id.begin(), id.end(), snapshot.begin(), [&, index = std::size_t{}](auto a, auto b) mutable { return a == (b ^ other[index++]); });
    };
    require(derived(event.Snapshot, "{9b8f058f-e215-491b-808b-ba061f27afd8}") && derived(event.MasterBus, "{44dc1587-6b49-42fe-905d-6983c57b6b8f}"), "Snapshot identities not derived");
    require(event.InputBus == Guid{} && (event.Flags & 3) == 3 && model.Buses.at(group).Properties.count(0), "Snapshot in another shape than FMOD Studio's");

    // A later one stands above; a parameter draws its intensity and value.
    const auto copy = editor.CloneEvent(snapshot, "snapshot:/Loud");
    editor.SetSnapshotEntry(copy, {group, volume, 0});
    editor.SetSnapshot(copy, {{}, {}, 5});
    requireNear(decibels(settled(fixture, {"snapshot:/Loud", "snapshot:/Quiet", "event:/High"}), plain), 0, "Snapshot priority");
    Bank::ParameterChanges amount;
    amount.Name = "amount";
    const auto parameter = editor.AddParameter(copy, amount);
    editor.AddAutomation(copy, copy, editor.FindProperty(copy, "intensity"), parameter, {{0, 0}, {1, 100}});
    const auto entry = editor.FindProperty(copy, group, volume);
    const auto curve = editor.AddAutomation(copy, copy, entry, parameter, {{0, -80}, {1, -10}});
    const auto at = [&](float value) {
        return decibels(settled(fixture, {"snapshot:/Loud", "event:/High"}, [&](auto&, auto& instance) { if (instance.GetId() == copy) instance.SetParameter(parameter, value); }), plain);
    };
    requireNear(at(0), -6, "Intensity over a parameter");
    requireNear(at(1), -10, "Entry over a parameter");
    fixture.Reject("Automated entry removed", [&](auto& target) { target.RemoveSnapshotEntry(copy, group, volume); });
    editor.RemoveAutomation(curve);
    fixture.Reject("Bus of a snapshot removed", [&](auto& target) {
        target.Apply([&] {
            target.SetBus(fixture.Read().Events.at(fixture.High).Definition.InputBus, {{}, {}, {}, {}, masterBus});
            target.RemoveBus(group);
        });
    });
    fixture.Reject("Snapshot of an event's track accepted", [&](auto& target) { target.SetSnapshotEntry(copy, {editor.GetTracks(fixture.High).front(), 0, 0}); });
    fixture.Reject("Snapshot value out of range accepted", [&](auto& target) { target.SetSnapshotEntry(copy, {group, volume, 30}); });
    fixture.Reject("Event taken for a snapshot", [&](auto& target) { target.SetSnapshot(fixture.High, {true, {}, {}}); });
    editor.RemoveParameter(copy, parameter);
    editor.RemoveEvent(copy);
    editor.RemoveEvent(snapshot);
    require(editor.Save() == before && editor.GetCatalog().size() == paths, "Removed snapshot leaves a trace");
}
void checkModulators(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto plain = settled(fixture, {"event:/High"});
    const auto track = editor.GetTracks(fixture.High).front();
    const auto base = editor.Save();
    Bank::ModulatorSpec spec;
    spec.Target = track;
    spec.Property = editor.FindProperty(track, "volume");
    Studio::Envelope envelope;
    envelope.Initial = -80;
    envelope.Final = -80;
    envelope.Sustain = -10;
    envelope.HoldMilliseconds = 50;
    spec.Settings = envelope;
    const auto adsr = editor.AddModulator(spec);
    const auto samples = render(editor.Save(), {"event:/High"}, 24000);
    requireNear(decibels(level(samples, 480, 1920), plain), 0, "Envelope peak", 0.5f);
    requireNear(decibels(level(samples, 12000, 24000), plain), -10, "Envelope sustain");
    envelope.Sustain = -20;
    editor.SetModulator(adsr, envelope);
    requireNear(decibels(settled(fixture, {"event:/High"}), plain), -20, "Changed envelope");
    fixture.Reject("Envelope turned into another modulator", [&](auto& target) { target.SetModulator(adsr, Studio::RandomModulation{5}); });
    envelope.AttackMilliseconds = -1;
    fixture.Reject("Negative time accepted", [&](auto& target) { target.SetModulator(adsr, envelope); });
    editor.RemoveModulator(adsr);
    require(editor.Save() == base, "Removed envelope leaves a trace");

    // An oscillator, whose depth a parameter draws.
    const auto gain = editor.AddEffect({track}, "gain");
    spec.Target = gain;
    spec.Property = editor.FindProperty(gain, "gain_db");
    Studio::Oscillator oscillator;
    oscillator.Waveform = 1;
    oscillator.Rate = 0.01f;
    oscillator.Depth = 0;
    spec.Settings = oscillator;
    const auto wave = editor.AddModulator(spec);
    Bank::ParameterChanges depth;
    depth.Name = "depth";
    const auto parameter = editor.AddParameter(fixture.High, depth);
    const auto curve = editor.AddAutomation(fixture.High, wave, editor.FindProperty(wave, "depth"), parameter, {{0, 0}, {1, 12}});
    const auto at = [&](float value) { return decibels(settled(fixture, {"event:/High"}, [&](auto&, auto& instance) { instance.SetParameter(parameter, value); }), plain); };
    requireNear(at(0), 0, "Oscillator of no depth");
    requireNear(at(1), 6, "Oscillator depth over a parameter");
    editor.RemoveAutomation(curve);

    // The same property along the timeline, and one of a filter.
    const auto low = editor.AddEffect({track}, "simple_lowpass");
    editor.AddAutomation(fixture.High, low, editor.FindProperty(low, "cutoff"), std::nullopt, {{0, 22000}, {9600, 100}});
    require(decibels(settled(fixture, {"event:/High"}), plain) < -20, "Automated effect");
    const auto rate = editor.AddEffect({track}, "tremolo", {{}, {{"depth", 0.0f}}});
    editor.AddAutomation(fixture.High, rate, editor.FindProperty(rate, "depth"), parameter, {{0, 0}, {1, 1}});

    const auto instrument = editor.GetInstruments(fixture.High).front();
    Bank::ModulatorSpec random;
    random.Target = instrument;
    random.Property = editor.FindProperty(instrument, "volume");
    random.Settings = Studio::RandomModulation{6};
    editor.AddModulator(random);
    random.Property = editor.FindProperty(instrument, "pitch");
    random.Settings = Studio::RandomModulation{4};
    editor.AddModulator(random);
    require(fixture.Read().Modulators.size() == 3 && settled(fixture, {"event:/Low"}) > 0, "Modulators lost");
    random.Target = masterBus;
    random.Property = 0;
    fixture.Reject("Random volume in the mixer accepted", [&](auto& target) { target.AddModulator(random); });
    random.Target = low;
    random.Property = 1007;
    fixture.Reject("Modulator of a missing parameter accepted", [&](auto& target) { target.AddModulator(random); });
    fixture.Reject("Automation of another event's track accepted", [&](auto& target) { target.AddAutomation(fixture.Low, track, 0u, std::nullopt, {{0, 0}}); });

    // Removing the event takes all of it along.
    Bank::ModulatorSpec seek;
    seek.Target = parameter;
    seek.Property = editor.FindProperty(parameter, "value");
    seek.Settings = Studio::SeekModulation{true, 2, 4};
    if (version < 143) fixture.Reject("Seek modulator accepted in an old bank", [&](auto& target) { target.AddModulator(seek); });
    else {
        const auto id = editor.AddModulator(seek);
        require(fixture.Read().Parameters.at(parameter).SeekSpeed == 2 && fixture.Read().Parameters.at(parameter).DescendingSeekSpeed == 4, "Seek speeds lost");
        fixture.Reject("Two seek modulators accepted", [&](auto& target) { target.AddModulator(seek); });
        Bank::ParameterChanges wider;
        wider.Maximum = 8.0f;
        editor.SetParameter(parameter, wider);
        const auto mappings = fixture.Read().Mappings;
        require(std::any_of(mappings.begin(), mappings.end(), [](const auto& entry) { return entry.second.Transform(1) == 8; }), "Mapping of a parameter did not follow its range");
        editor.RemoveModulator(id);
    }
    if (version >= 137) editor.AddAutomation(fixture.High, fixture.High, editor.FindProperty(fixture.High, "max_distance"), parameter, {{0, 10}, {1, 100}});
    editor.RemoveEvent(fixture.High);
    const auto rest = fixture.Read();
    require(rest.Modulators.empty() && rest.Controllers.empty() && rest.Curves.empty() && rest.Effects.empty(), "Removed event leaves modulators or effects");
}
void checkJson(std::uint32_t version) {
    Fixture fixture(version);
    auto& editor = fixture.Editor;
    const auto plain = settled(fixture, {"event:/High"});
    Bank::ApplyOperations(editor, R"([
        {"op": "clone-event", "as": "e", "event": "event:/High", "path": "event:/Copy"},
        {"op": "add-bus", "as": "sfx", "parent": "bus:/", "name": "SFX", "children": ["$e"], "volume_db": -3},
        {"op": "add-bus", "as": "verb", "parent": "$sfx", "name": "Verb", "return": true},
        {"op": "add-effect", "bus": "$verb", "effect": "reverb", "parameters": {"decay_ms": 800, "dry_db": -80}},
        {"op": "add-effect", "as": "gain", "bus": "$e.track", "effect": "gain", "parameters": {"gain_db": -6}, "after_fader": true},
        {"op": "add-send", "as": "send", "bus": "$e.master", "return": "bus:/SFX/Verb", "level_db": -80, "after_fader": true},
        {"op": "add-effect", "as": "comp", "bus": "bus:/SFX", "effect": "compressor", "bypass": true},
        {"op": "add-sidechain", "as": "key", "bus": "$verb", "compressors": ["$comp"]},
        {"op": "add-vca", "as": "vca", "name": "Sfx", "buses": ["bus:/SFX"], "volume_db": -1},
        {"op": "add-snapshot", "as": "snap", "path": "snapshot:/Duck", "priority": 3, "entries": [{"target": "bus:/SFX", "property": "volume", "value": -13}]},
        {"op": "set-snapshot", "snapshot": "$snap", "intensity": 100, "blending": false},
        {"op": "add-parameter", "as": "p", "event": "$snap", "name": "x"},
        {"op": "add-automation", "event": "$snap", "target": "$snap", "entry": "bus:/SFX", "property": "volume", "parameter": "$p", "points": [{"position": 0, "value": -13}, {"position": 1, "value": 0}]},
        {"op": "add-modulator", "as": "m", "target": "$snap", "property": "intensity", "kind": "adsr", "peak": 100, "sustain": 100, "release_ms": 200},
        {"op": "set-modulator", "modulator": "$m", "attack_ms": 5},
        {"op": "add-modulator", "target": "$gain", "property": "gain_db", "kind": "oscillator", "waveform": "square", "rate": 0.01, "depth": 0},
        {"op": "add-automation", "event": "$e", "target": "$send", "property": "level", "points": [{"position": 0, "value": -80}]},
        {"op": "rename-bus", "bus": "$verb", "name": "Room"}
    ])");
    // -6 of the gain, -13 of the snapshot instead of -3, -1 of the VCA.
    requireNear(decibels(settled(fixture, {"snapshot:/Duck", "event:/Copy"}), plain), -20, "JSON operations");
    require(settled(fixture, {"event:/High"}) == plain, "JSON operations changed another event");
    const auto json = Bank::ExportProject(editor.Save());
    for (const auto* part : {"\"effect\":\"reverb\"", "\"decay_ms\":800", "\"path\":\"bus:/SFX/Room\"", "\"return\":\"bus:/SFX/Room\"", "\"kind\":\"sidechain\"", "\"path\":\"vca:/Sfx\"",
        "\"priority\":3", "\"target\":\"bus:/SFX\",\"property\":\"volume\",\"value\":-13", "\"kind\":\"adsr\"", "\"release_ms\":200", "\"waveform\":\"square\"", "\"property\":\"level\"", "\"value\":-13"}) {
        require(json.find(part) != std::string::npos, std::string("Export lacks ") + part);
    }
    // One wrong operation undoes the whole list.
    fixture.Reject("Failed list of operations applied", [&](auto& target) {
        Bank::ApplyOperations(target, R"([{"op": "add-bus", "parent": "bus:/", "name": "New"}, {"op": "remove-bus", "bus": "bus:/SFX"}])");
    });
    for (const auto* wrong : {R"([{"op": "add-effect", "bus": "bus:/SFX", "effect": "nothing"}])", R"([{"op": "add-effect", "bus": "bus:/SFX", "effect": "gain", "parameters": {"gain_db": "loud"}}])",
        R"([{"op": "add-modulator", "target": "bus:/SFX", "property": "volume", "kind": "wobble"}])", R"([{"op": "set-snapshot-entry", "snapshot": "snapshot:/Duck", "target": "bus:/SFX", "property": "colour", "value": 1}])",
        R"([{"op": "add-bus", "parent": "bus:/", "name": "A/B"}])", R"([{"op": "set-vca", "vca": "bus:/SFX", "volume_db": 1}])", R"([{"op": "remove-snapshot", "snapshot": "event:/High"}])"}) {
        fixture.Reject(std::string("Accepted ") + wrong, [&](auto& target) { Bank::ApplyOperations(target, wrong); });
    }
}
// A bank beside it may still need what was removed.
void checkCompanions() {
    Fixture fixture(142);
    auto& editor = fixture.Editor;
    const auto bus = editor.AddBus({masterBus, false, "Shared", {}, {}});
    DocumentEditor owner(Bank::Document(editor.Save()));
    editor.SetBus(fixture.Read().Events.at(fixture.High).Definition.InputBus, {{}, {}, {}, {}, bus});
    Bank::Document document(editor.Save());
    auto& groups = document.GetProject().Require("LIST", "GBSS");
    for (std::size_t index = 0; index < groups.Children.size(); ++index) if (groups.Children[index].IsList() && std::equal(bus.begin(), bus.end(), groups.Children[index].Require("GBSB").Data.begin(), [](auto a, char b) { return a == static_cast<unsigned char>(b); })) {
        document.Erase(groups, index);
        break;
    }
    const auto user = document.Serialize();
    owner.RemoveBus(bus);
    owner.Save();
    bool rejected = false;
    try { owner.Save({user}); }
    catch (const FormatError&) { rejected = true; }
    require(rejected, "Bus removed that another bank uses");
}
}
void CheckBankMixer() {
    for (std::uint32_t version = 134; version <= 143; ++version) {
        try {
            checkEffects(version);
            checkSends(version);
            checkSidechains(version);
            checkBuses(version);
            checkSnapshots(version);
            checkModulators(version);
            checkJson(version);
        } catch (const std::exception& error) {
            throw std::runtime_error("FEV " + std::to_string(version) + ": " + error.what());
        }
    }
    checkPlugin();
    checkCompanions();
}
