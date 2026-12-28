#ifndef OPENFMOD_BANK_DOCUMENTJSONMIX_HPP
#define OPENFMOD_BANK_DOCUMENTJSONMIX_HPP
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Effects.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
// The JSON of effects, the mixer, snapshots and modulators, for DocumentJson.cpp
// with its own reader and writer.
namespace OpenFmod::Bank::Detail {
constexpr std::array<const char*, 5> ModulatorKinds{"adsr", "random", "follower", "oscillator", "seek"};
constexpr std::array<const char*, 7> Waveforms{"sine", "square", "triangle", "saw_up", "saw_down", "noise_step", "noise_smooth"};
// Walks over the settings of a modulator by name.
template<class TVisitor>
void VisitModulator(Studio::Envelope& value, TVisitor&& visit) {
    visit("initial", value.Initial);
    visit("peak", value.Peak);
    visit("sustain", value.Sustain);
    visit("final", value.Final);
    visit("attack_ms", value.AttackMilliseconds);
    visit("hold_ms", value.HoldMilliseconds);
    visit("decay_ms", value.DecayMilliseconds);
    visit("release_ms", value.ReleaseMilliseconds);
    visit("attack_shape", value.Curvature[0]);
    visit("decay_shape", value.Curvature[1]);
    visit("release_shape", value.Curvature[2]);
}
template<class TVisitor>
void VisitModulator(Studio::RandomModulation& value, TVisitor&& visit) { visit("amount", value.Amount); }
template<class TVisitor>
void VisitModulator(Studio::EnvelopeFollower& value, TVisitor&& visit) {
    visit("amount", value.Amount);
    visit("min_db", value.MinimumDecibels);
    visit("max_db", value.MaximumDecibels);
    visit("attack_ms", value.AttackMilliseconds);
    visit("release_ms", value.ReleaseMilliseconds);
    visit("rms", value.RootMeanSquare);
}
template<class TVisitor>
void VisitModulator(Studio::Oscillator& value, TVisitor&& visit) {
    visit("rate", value.Rate);
    visit("depth", value.Depth);
    visit("phase", value.Phase);
    visit("direction", value.Direction);
}
template<class TVisitor>
void VisitModulator(Studio::SeekModulation& value, TVisitor&& visit) {
    visit("ascending", value.AscendingSpeed);
    visit("descending", value.DescendingSpeed);
    visit("asymmetric", value.Asymmetric);
}

template<class TFields>
class MixOperations {
public:
    MixOperations(DocumentEditor& editor, TFields& fields) : editor(editor), fields(fields) {}
    // Nothing for an operation of another kind.
    std::optional<Guid> Run(const std::string& kind) {
        if (kind == "add-effect") {
            const auto place = placeOf("bus");
            const auto changes = effectChanges();
            const auto name = fields.Text("effect");
            if (!name) throw FormatError("Missing member: effect");
            if (FindEffect(*name)) return editor.AddEffect(place, *name, changes);
            // An effect that is there already goes onto this bus as well.
            if (changes.Bypassed || !changes.Parameters.empty()) throw FormatError("An effect that exists keeps its settings; use set-effect");
            const auto effect = fields.RequireId("effect");
            editor.ShareEffect(place, effect);
            return effect;
        }
        if (kind == "set-effect") editor.SetEffect(fields.RequireId("effect"), effectChanges());
        else if (kind == "move-effect") {
            const auto bus = fields.RequireId("bus");
            auto place = placeOf("to");
            if (place.Bus == Guid{}) place.Bus = bus;
            editor.MoveEffect(bus, fields.RequireId("effect"), place);
        } else if (kind == "split-effect") return editor.SplitEffect(fields.RequireId("bus"), fields.RequireId("effect"));
        else if (kind == "remove-effect") editor.RemoveEffect(fields.RequireId("bus"), fields.RequireId("effect"));
        else if (kind == "add-send") {
            const auto result = editor.AddSend(placeOf("bus"), fields.RequireId("return"), fields.Number("level_db").value_or(0));
            if (fields.Flag("bypass")) editor.SetEffect(result, {true, {}});
            return result;
        } else if (kind == "set-send") {
            const auto send = fields.RequireId("send");
            editor.SetSend(send, {fields.Id("return"), fields.Number("level_db")});
            if (fields.Find("bypass")) editor.SetEffect(send, {fields.Flag("bypass"), {}});
        } else if (kind == "add-sidechain") return editor.AddSidechain(placeOf("bus"), {ids("compressors"), fields.Number("level_db")});
        else if (kind == "set-sidechain") editor.SetSidechain(fields.RequireId("sidechain"), {ids("compressors"), fields.Number("level_db")});
        else if (kind == "add-bus") {
            BusSpec spec;
            spec.Parent = fields.RequireId("parent");
            spec.Return = fields.Flag("return");
            spec.Name = fields.Text("name").value_or("");
            spec.Children = ids("children").value_or(std::vector<Guid>{});
            BusChanges changes;
            changes.VolumeDecibels = fields.Number("volume_db");
            changes.PitchSemitones = fields.Number("pitch_semitones");
            const auto result = editor.AddBus(spec);
            editor.SetBus(result, changes);
            return result;
        } else if (kind == "rename-bus") editor.RenameBus(fields.RequireId("bus"), fields.Text("name").value_or(""));
        else if (kind == "remove-bus") editor.RemoveBus(fields.RequireId("bus"));
        else if (kind == "add-vca") return editor.AddVolumeControl(fields.Text("name").value_or(""), {fields.Number("volume_db"), ids("buses")});
        else if (kind == "set-vca") editor.SetVolumeControl(fields.RequireId("vca"), {fields.Number("volume_db"), ids("buses")});
        else if (kind == "remove-vca") editor.RemoveVolumeControl(fields.RequireId("vca"));
        else if (kind == "add-snapshot") {
            const auto result = editor.AddSnapshot(fields.Text("path").value_or(""), snapshotChanges());
            if (const auto* list = fields.Find("entries")) for (const auto& item : list->Items) {
                auto entry = fields.Nested(item);
                editor.SetSnapshotEntry(result, MixOperations(editor, entry).entryOf());
                entry.Finish();
            }
            return result;
        } else if (kind == "set-snapshot") editor.SetSnapshot(fields.RequireId("snapshot"), snapshotChanges());
        else if (kind == "clone-snapshot") {
            const auto snapshot = fields.RequireId("snapshot");
            editor.GetSnapshotEntries(snapshot); // An error for other events.
            return editor.CloneEvent(snapshot, fields.Text("path").value_or(""));
        } else if (kind == "remove-snapshot") {
            const auto snapshot = fields.RequireId("snapshot");
            editor.GetSnapshotEntries(snapshot);
            editor.RemoveEvent(snapshot);
        } else if (kind == "set-snapshot-entry") editor.SetSnapshotEntry(fields.RequireId("snapshot"), entryOf());
        else if (kind == "remove-snapshot-entry") {
            const auto target = fields.RequireId("target");
            editor.RemoveSnapshotEntry(fields.RequireId("snapshot"), target, propertyOf(target));
        } else if (kind == "add-modulator") {
            ModulatorSpec spec;
            spec.Target = fields.RequireId("target");
            spec.Property = Property(spec.Target);
            const auto name = fields.Text("kind").value_or("");
            const auto type = std::find(ModulatorKinds.begin(), ModulatorKinds.end(), name);
            if (type == ModulatorKinds.end()) throw FormatError("Unknown modulator: " + name);
            const ModulatorSettings kinds[]{Studio::Envelope{}, Studio::RandomModulation{}, Studio::EnvelopeFollower{}, Studio::Oscillator{}, Studio::SeekModulation{}};
            spec.Settings = kinds[type - ModulatorKinds.begin()];
            readModulator(spec.Settings);
            spec.Sidechains = ids("sidechains").value_or(std::vector<Guid>{});
            return editor.AddModulator(spec);
        } else if (kind == "set-modulator") {
            const auto modulator = fields.RequireId("modulator");
            auto settings = editor.GetModulator(modulator);
            readModulator(settings);
            editor.SetModulator(modulator, settings);
        } else if (kind == "remove-modulator") editor.RemoveModulator(fields.RequireId("modulator"));
        else return std::nullopt;
        return Guid{};
    }
    // "property" as a name or number; with "entry" that of an entry of a snapshot.
    std::uint32_t Property(const Guid& target) {
        const auto* entry = fields.Find("entry");
        if (!entry) return propertyOf(target);
        const auto changed = fields.Identity(*entry);
        return editor.FindProperty(target, changed, propertyOf(changed));
    }
private:
    std::uint32_t propertyOf(const Guid& target) {
        const auto& value = fields.Require("property");
        using TKind = std::decay_t<decltype(value.Type)>;
        if (value.Type == TKind::Number) return *fields.template Whole<std::uint32_t>("property");
        return editor.FindProperty(target, *fields.Text("property"));
    }
    std::optional<std::vector<Guid>> ids(const char* name) {
        const auto* list = fields.Find(name);
        if (!list) return std::nullopt;
        using TKind = std::decay_t<decltype(list->Type)>;
        if (list->Type != TKind::Array) throw FormatError(std::string("Expected an array: ") + name);
        std::vector<Guid> result;
        for (const auto& item : list->Items) result.push_back(fields.Identity(item));
        return result;
    }
    EffectPlace placeOf(const char* bus) {
        EffectPlace result;
        result.Bus = fields.Id(bus).value_or(Guid{});
        result.AfterFader = fields.Flag("after_fader");
        if (const auto index = fields.template Whole<std::uint32_t>("index")) result.Index = *index;
        return result;
    }
    EffectChanges effectChanges() {
        EffectChanges result;
        if (fields.Find("bypass")) result.Bypassed = fields.Flag("bypass");
        const auto* list = fields.Find("parameters");
        if (!list) return result;
        using TKind = std::decay_t<decltype(list->Type)>;
        if (list->Type != TKind::Object) throw FormatError("Expected an object: parameters");
        for (const auto& member : list->Members) {
            if (member.Value.Type != TKind::Number && member.Value.Type != TKind::Boolean) throw FormatError("Expected a number: " + member.Name);
            if (std::abs(member.Value.Number) > static_cast<double>(std::numeric_limits<float>::max())) throw FormatError("Expected a number: " + member.Name);
            result.Parameters[member.Name] = member.Value.Type == TKind::Boolean ? (member.Value.Boolean ? 1.0f : 0.0f) : static_cast<float>(member.Value.Number);
        }
        return result;
    }
    SnapshotChanges snapshotChanges() {
        SnapshotChanges result;
        if (fields.Find("blending")) result.Blending = fields.Flag("blending");
        result.IntensityPercent = fields.Number("intensity");
        result.Priority = fields.template Whole<std::int32_t>("priority");
        return result;
    }
    SnapshotEntry entryOf() {
        const auto target = fields.RequireId("target");
        const auto value = fields.Number("value");
        if (!value) throw FormatError("Missing member: value");
        return {target, propertyOf(target), *value};
    }
    void readModulator(ModulatorSettings& settings) {
        std::visit([&](auto& value) {
            using TValue = std::decay_t<decltype(value)>;
            VisitModulator(value, [&](const char* name, auto& field) {
                if constexpr (std::is_same_v<std::decay_t<decltype(field)>, bool>) { if (fields.Find(name)) field = fields.Flag(name); }
                else if (const auto number = fields.Number(name)) field = *number;
            });
            if constexpr (std::is_same_v<TValue, Studio::Oscillator>) {
                if (const auto name = fields.Text("waveform")) {
                    const auto found = std::find(Waveforms.begin(), Waveforms.end(), *name);
                    if (found == Waveforms.end()) throw FormatError("Unknown waveform: " + *name);
                    value.Waveform = static_cast<std::uint32_t>(found - Waveforms.begin());
                }
                if (fields.Find("tempo_sync")) value.Sync = fields.Flag("tempo_sync");
            }
        }, settings);
    }
    DocumentEditor& editor;
    TFields& fields;
};

template<class TOutput>
class MixExport {
public:
    MixExport(TOutput& out, const Studio::Project& project) : out(out), project(project) {}
    // The chain of a bus: effects, sends and sidechains in order.
    template<class TReference, class TCurves>
    void WriteChain(const Studio::Bus& bus, TReference reference, TCurves curves) {
        for (const auto* side : {&bus.PreEffects, &bus.PostEffects}) {
            out.Name(side == &bus.PreEffects ? "before_fader" : "after_fader"); out.Open('[');
            for (const auto& item : *side) {
                out.Open('{');
                out.Field("id", item.Id);
                if (const auto effect = project.Effects.find(item.Id); effect != project.Effects.end()) {
                    writeEffect(effect->second);
                    curves(effect->second.Properties, effect->second.Plugin.empty() ? "BEFX" : "PEFX", typeOf(effect->second));
                } else if (const auto send = project.Sends.find(item.Id); send != project.Sends.end()) {
                    out.Field("kind", "send");
                    reference("return", send->second.ReturnBus);
                    out.Field("level_db", send->second.GainDecibels);
                    out.Field("bypass", send->second.Bypassed);
                    curves(send->second.Properties, "SEFX", 0u);
                } else if (const auto sidechain = project.Sidechains.find(item.Id); sidechain != project.Sidechains.end()) {
                    out.Field("kind", "sidechain");
                    if (project.Version >= 136) out.Field("level_db", sidechain->second.GainDecibels);
                    list("compressors", sidechain->second.Effects);
                    list("followers", sidechain->second.Followers);
                }
                out.Close('}');
            }
            out.Close(']');
        }
    }
    template<class TIdentify, class TReference, class TCurves>
    void WriteLists(TIdentify identify, TReference reference, TCurves curves) {
        out.Name("vcas"); out.Open('[');
        for (const auto& [id, control] : project.VolumeControls) {
            out.Open('{');
            identify(id);
            out.Field("volume_db", control.Levels.VolumeDecibels);
            list("buses", control.Targets);
            out.Close('}');
        }
        out.Close(']');
        out.Name("snapshots"); out.Open('[');
        for (const auto& [id, event] : project.Events) {
            const auto found = project.Snapshots.find(event.Definition.Snapshot);
            if (found == project.Snapshots.end()) continue;
            const auto& snapshot = found->second;
            out.Open('{');
            identify(id);
            out.Field("priority", snapshot.Priority);
            out.Field("blending", snapshot.Additive);
            out.Field("intensity", snapshot.Intensity);
            out.Name("entries"); out.Open('[');
            for (const auto& entry : snapshot.Values) {
                out.Open('{');
                reference("target", entry.Target);
                out.Field("property", propertyName(entry.Target, entry.PropertyId));
                out.Field("value", entry.Value);
                out.Close('}');
            }
            out.Close(']');
            curves(snapshot.Properties, "SNAS", 0u);
            out.Close('}');
        }
        out.Close(']');
        out.Name("modulators"); out.Open('[');
        for (const auto& [id, model] : project.Modulators) {
            const auto& modulator = model.Definition;
            out.Open('{');
            out.Field("id", id);
            out.Field("kind", ModulatorKinds[modulator.Parameters.index()]);
            reference("target", modulator.Owner);
            out.Field("property", propertyName(modulator.Owner, modulator.PropertyId));
            auto settings = modulator.Parameters;
            std::visit([&](auto& value) {
                using TValue = std::decay_t<decltype(value)>;
                VisitModulator(value, [&](const char* name, const auto& field) { out.Field(name, field); });
                if constexpr (std::is_same_v<TValue, Studio::Oscillator>) {
                    out.Field("waveform", Waveforms[value.Waveform]);
                    out.Field("tempo_sync", value.Sync != 0);
                }
            }, settings);
            curves(model.Properties, "MODS", static_cast<std::uint32_t>(modulator.Parameters.index()) | (modulator.ValueMode == 1 ? VolumeModulator : 0));
            out.Close('}');
        }
        out.Close(']');
    }
private:
    static std::uint32_t typeOf(const Studio::Effect& effect) {
        if (effect.Type != 27 || effect.Parameters.size() < 22) return effect.Type;
        const auto* mode = std::get_if<std::int32_t>(&effect.Parameters[0]);
        const auto* blend = std::get_if<float>(&effect.Parameters[17]);
        return (blend && *blend != 0) || (mode && *mode == 2) ? effect.Type : StereoPanner;
    }
    void writeEffect(const Studio::Effect& effect) {
        const auto* info = effect.Plugin.empty() ? FindEffect(effect.Type) : nullptr;
        out.Field("kind", "effect");
        if (!effect.Plugin.empty()) out.Field("plugin", effect.Plugin);
        else {
            out.Field("effect", typeOf(effect) == StereoPanner ? "panner" : info ? info->Name : std::to_string(effect.Type));
            out.Field("type", effect.Type);
        }
        out.Field("bypass", effect.LegacyBypass);
        if (!effect.Plugin.empty()) return;
        out.Name("parameters"); out.Open('{');
        for (std::size_t index = 0; index < effect.Parameters.size(); ++index) {
            const bool known = info && index < info->Parameters.size() && !info->Parameters[index].Name.empty();
            // Banks before FEV 137 lack the last two, which the reader makes up.
            if (effect.Type == 27 && project.Version < 137 && index >= 22) break;
            const auto name = known ? info->Parameters[index].Name : std::to_string(index);
            std::visit([&](const auto& value) {
                if constexpr (!std::is_same_v<std::decay_t<decltype(value)>, std::string>) out.Field(name, value);
            }, effect.Parameters[index]);
        }
        out.Close('}');
    }
    std::string propertyName(const Guid& owner, std::uint32_t property) const {
        if (project.Buses.count(owner)) return PropertyName("GBSS", 0, property);
        if (const auto effect = project.Effects.find(owner); effect != project.Effects.end()) return PropertyName(effect->second.Plugin.empty() ? "BEFX" : "PEFX", typeOf(effect->second), property);
        if (project.Sends.count(owner)) return PropertyName("SEFX", 0, property);
        if (project.VolumeControls.count(owner)) return PropertyName("VCAS", 0, property);
        if (project.Snapshots.count(owner)) return PropertyName("SNAS", 0, property);
        if (project.Instruments.count(owner)) return property >= 5 && property <= 7 ? PropertyName("MUIS", 0, property) : PropertyName("SPIS", 0, property);
        if (project.Parameters.count(owner) && property == CursorProperty) return "value";
        return std::to_string(property);
    }
    void list(std::string_view name, const std::vector<Guid>& ids) {
        out.Name(name); out.Open('[');
        for (const auto& id : ids) out.Raw('"' + FormatGuid(id) + '"');
        out.Close(']');
    }
    TOutput& out;
    const Studio::Project& project;
};
}
#endif
