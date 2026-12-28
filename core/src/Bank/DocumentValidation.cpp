#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
namespace OpenFmod::Bank {
namespace {
using Studio::Project;
// Identities that a bank refers to, each with what refers to it.
class References {
public:
    explicit References(const Project& project) : project(project) {
        for (const auto& [id, event] : project.Events) {
            const auto& model = event.Definition;
            const auto from = name("event", id);
            need(project.Snapshots, model.Snapshot, from);
            need(project.Timelines, model.Timeline, from);
            need(project.Buses, model.InputBus, from);
            need(project.Buses, model.MasterBus, from);
            for (const auto& group : model.Groups) need(project.Buses, group, from);
            for (const auto& layout : model.ParameterLayouts) need(project.ParameterLayouts, layout, from);
            for (const auto& instrument : model.Instruments) need(project.Instruments, instrument, from);
            properties(event.Properties, from);
        }
        for (const auto& [id, timeline] : project.Timelines) {
            const auto from = name("timeline", id);
            const auto& model = timeline.Definition;
            schedule(model.Triggered, from);
            schedule(model.TimeLocked, from);
            for (const auto& controller : timeline.Controllers) need(project.Controllers, controller, from);
            for (const auto& point : model.SustainPoints) condition(point.Trigger, from);
            for (const auto& transition : timeline.Transitions) {
                condition(transition.Trigger, from);
                if (transition.Destination != Guid{} && std::none_of(model.Markers.begin(), model.Markers.end(), [&](const auto& marker) { return marker.Id == transition.Destination; })) {
                    add(transition.Destination, from);
                }
                if (!transition.Sequence) continue;
                schedule(transition.Sequence->Triggered, from);
                schedule(transition.Sequence->TimeLocked, from);
                need(project.Mappings, transition.Sequence->FadeMapping, from);
                for (const auto* fades : {&transition.Sequence->SourceFades, &transition.Sequence->DestinationFades}) for (const auto& fade : *fades) {
                    need(project.Buses, fade.Target, from);
                    need(project.Curves, fade.Curve, from);
                }
            }
        }
        for (const auto& [id, layout] : project.ParameterLayouts) {
            const auto from = name("parameter layout", id);
            need(project.Parameters, layout.ParameterId, from);
            for (const auto& instrument : layout.Instruments) need(project.Instruments, instrument, from);
            for (const auto& controller : layout.Controllers) need(project.Controllers, controller, from);
        }
        for (const auto& [id, instrument] : project.Instruments) {
            const auto from = name("instrument", id);
            need(project.Buses, instrument.Settings.Routing.Bus, from);
            need(project.Parameters, instrument.Settings.AutoPitchParameter, from);
            condition(instrument.Settings.Trigger, from);
            if (const auto* wave = std::get_if<Studio::WaveInstrument>(&instrument.Definition.Source)) need(project.Sources.Waves, wave->Source, from);
            if (const auto* nested = std::get_if<Studio::EventInstrument>(&instrument.Definition.Source)) {
                need(project.Events, nested->Event, from);
                for (const auto& parameter : nested->Parameters) need(project.Parameters, parameter.Parameter, from);
            }
            if (const auto* command = std::get_if<Studio::CommandInstrument>(&instrument.Definition.Source)) {
                if (!project.Parameters.count(command->Target)) need(project.Events, command->Target, from);
            }
            if (instrument.Variants) for (const auto& entry : instrument.Variants->Entries) need(project.Instruments, entry.Id, from);
            properties(instrument.Properties, from);
        }
        for (const auto& [id, bus] : project.Buses) {
            const auto from = name("bus", id);
            need(project.Buses, bus.Routing.Bus, from);
            for (const auto* chain : {&bus.PreEffects, &bus.PostEffects}) for (const auto& effect : *chain) {
                if (!project.Sends.count(effect.Id) && !project.Sidechains.count(effect.Id)) need(project.Effects, effect.Id, from);
            }
            for (const auto& control : bus.Levels.VolumeControls) need(project.VolumeControls, control, from);
            properties(bus.Properties, from);
        }
        for (const auto& [id, effect] : project.Effects) properties(effect.Properties, name("effect", id));
        for (const auto& [id, send] : project.Sends) {
            need(project.Buses, send.ReturnBus, name("send", id));
            properties(send.Properties, name("send", id));
        }
        for (const auto& [id, sidechain] : project.Sidechains) {
            for (const auto& effect : sidechain.Effects) need(project.Effects, effect, name("sidechain", id));
            for (const auto& follower : sidechain.Followers) need(project.Modulators, follower, name("sidechain", id));
            properties(sidechain.Properties, name("sidechain", id));
        }
        for (const auto& [id, control] : project.VolumeControls) {
            for (const auto& bus : control.Targets) if (!project.VolumeControls.count(bus)) need(project.Buses, bus, name("VCA", id));
            properties(control.Properties, name("VCA", id));
        }
        for (const auto& [id, snapshot] : project.Snapshots) properties(snapshot.Properties, name("snapshot", id));
        for (const auto& [id, parameter] : project.Parameters) properties(parameter.Properties, name("parameter", id));
        for (const auto& [id, modulator] : project.Modulators) properties(modulator.Properties, name("modulator", id));
        for (const auto& [id, controller] : project.Controllers) need(project.Curves, controller.CurveId, name("controller", id));
    }
    const std::map<Guid, std::string>& GetMissing() const { return missing; }
private:
    static std::string name(const char* kind, const Guid& id) { return std::string(kind) + ' ' + FormatGuid(id); }
    void add(const Guid& id, const std::string& from) { missing.emplace(id, from); }
    template<class TValue>
    void need(const std::map<Guid, TValue>& objects, const Guid& id, const std::string& from) {
        if (id != Guid{} && !objects.count(id)) add(id, from);
    }
    void schedule(const std::vector<Studio::ScheduledInstrument>& entries, const std::string& from) {
        for (const auto& entry : entries) need(project.Instruments, entry.Instrument, from);
    }
    void condition(const Studio::Condition& value, const std::string& from) {
        std::vector<Guid> parameters;
        value.Collect(parameters);
        for (const auto& parameter : parameters) need(project.Parameters, parameter, from);
    }
    void properties(const std::map<std::uint32_t, Studio::Property>& values, const std::string& from) {
        for (const auto& [id, property] : values) {
            static_cast<void>(id);
            need(project.Mappings, property.MappingId, from);
            for (const auto& curve : property.Curves) need(project.Controllers, curve, from);
            for (const auto& modulator : property.Modulators) need(project.Modulators, modulator, from);
        }
    }
    const Project& project;
    std::map<Guid, std::string> missing;
};
Project load(std::string_view bytes) { return Studio::ReadProject(std::shared_ptr<const void>{}, bytes); }
bool holds(const Project& project, const Guid& id) {
    return project.Buses.count(id) || project.Events.count(id) || project.Parameters.count(id) || project.Mappings.count(id)
        || project.VolumeControls.count(id) || project.Effects.count(id) || project.Instruments.count(id) || project.Snapshots.count(id);
}
}
std::string DocumentEditor::Save(const std::vector<std::string_view>& others) const {
    auto result = bank.Serialize();
    const auto edited = load(result);
    const auto original = load(bank.GetSource());
    const References before(original);
    const References after(edited);
    std::vector<Project> companions;
    for (const auto bytes : others) companions.push_back(load(bytes));
    for (const auto& [id, from] : after.GetMissing()) {
        if (before.GetMissing().count(id) || !GetPath(id).empty()) continue;
        if (std::any_of(companions.begin(), companions.end(), [&, wanted = id](const auto& other) { return holds(other, wanted); })) continue;
        throw FormatError("Unresolved reference to " + FormatGuid(id) + " in " + from);
    }
    // What this bank no longer has, another one may still need.
    for (const auto& other : companions) {
        const References needed(other);
        for (const auto& [id, from] : needed.GetMissing()) {
            const bool elsewhere = std::any_of(companions.begin(), companions.end(), [&, wanted = id](const auto& candidate) { return holds(candidate, wanted); });
            if (holds(original, id) && !holds(edited, id) && !elsewhere) throw FormatError("Another bank still refers to " + FormatGuid(id) + " in " + from);
        }
    }
    // Banks may repeat an object, but then all of them must agree on it.
    if (!companions.empty()) {
        Studio::Library library;
        for (auto& other : companions) library.Load(std::move(other));
        library.Load(load(result));
    }
    return result;
}
std::string DocumentEditor::SaveStrings() const {
    if (!strings) throw FormatError("The strings bank was not given");
    auto result = strings->Serialize();
    const auto project = load(result);
    std::map<Guid, std::string> paths;
    for (const auto& entry : project.Catalog) paths.emplace(entry.Id, entry.Path);
    if (project.Catalog.size() != catalog.size()) throw FormatError("Strings bank lost a path");
    for (const auto& entry : catalog) if (!SamePath(paths.at(entry.Id), entry.Path)) throw FormatError("Strings bank lost a path: " + entry.Path);
    return result;
}
}
