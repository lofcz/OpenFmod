#include "OpenFmod/Studio/Parameter/Scope.hpp"
#include "OpenFmod/Studio/Timeline/Timing/TempoGrid.hpp"
#include <cmath>
#include <limits>
namespace OpenFmod::Studio {
ParameterScope::ParameterScope(const Library& library, std::function<float()> random)
    : random(std::move(random)), global(true) {
    Refresh(library);
}
ParameterScope::ParameterScope(const Library& library, const Event& event, ParameterScope& globals, std::function<float()> random)
    : random(std::move(random)), global(false) {
    if (!globals.global) throw FormatError("Event requires a global parameter scope");
    globals.Refresh(library);
    float tempo = 120.0f;
    if (event.Timeline != Bank::Guid{} && library.Contains<TimelineResource>(event.Timeline)) {
        tempo = TempoAt(library.Require<TimelineResource>(event.Timeline).Definition.Tempo, 0);
    }
    for (const auto& id : event.ParameterLayouts) {
        add(library, library.Retain<Parameter>(library.Require<ParameterLayout>(id).ParameterId), &globals, tempo);
    }
}
void ParameterScope::Inherit(const ParameterScope& parent, const Instrument& instrument) {
    // A shared parameter GUID means the outer event owns its live value and
    // seek speed. A curve on the event instrument supplies an explicit override.
    const auto& nested = std::get<EventInstrument>(instrument.Definition.Source);
    for (const auto& parameter : nested.Parameters) {
        if (instrument.Properties.count(parameter.PropertyId)) continue;
        const auto outer = parent.entries.find(parameter.Parameter);
        const auto local = entries.find(parameter.Parameter);
        if (outer != parent.entries.end() && local != entries.end() && local->second.Owned)
            local->second = Entry{outer->second.State, false};
        ParameterState::Touch();
    }
}
void ParameterScope::Refresh(const Library& library) {
    if (!global) throw FormatError("Only the global parameter scope can be refreshed");
    if (refreshedLibrary == &library && refreshedRevision == library.GetRevision()) return;
    auto updated = *this;
    updated.entries.clear();
    updated.names.clear();
    for (auto model : library.GetAll<Parameter>()) {
        if ((model->Flags & 1) == 0) continue;
        if (!updated.names.emplace(model->Name, model->Id).second) throw FormatError("Ambiguous global parameter name");
        const auto found = entries.find(model->Id);
        if (found != entries.end()) updated.entries.emplace(model->Id, found->second);
        else {
            if (model->Default == std::numeric_limits<float>::max()) throw FormatError("Parameter requires an explicit initial value");
            updated.entries.emplace(model->Id, Entry{std::make_shared<ParameterState>(model, model->Default, library, random), true});
        }
    }
    entries.swap(updated.entries);
    names.swap(updated.names);
    refreshedLibrary = &library;
    refreshedRevision = library.GetRevision();
}
void ParameterScope::add(const Library& library, std::shared_ptr<const Parameter> model, ParameterScope* globals, float tempo) {
    if (entries.count(model->Id)) return;
    if (const auto found = names.find(model->Name); found != names.end()) {
        // Several distance curves may share a display name. Each has
        // its own GUID and range and follows the same listener distance.
        const auto& prior = *require(found->second).State;
        if (!(model->Flags & 16) || model->Type != 1 || !prior.IsReadOnly() || prior.GetModel().Type != 1)
            throw FormatError("Ambiguous parameter name in scope");
    }
    Entry entry;
    if (globals && (model->Flags & 1) != 0) {
        entry.State = globals->require(model->Id).State;
    } else {
        float initial = model->Default;
        if (initial == std::numeric_limits<float>::max()) {
            // Automatic parameters have no author-specified default. Start
            // with coincident source and listener until a transform arrives.
            if (!model->Type) throw FormatError("Parameter requires an explicit initial value");
            initial = 0;
        }
        entry.State = std::make_shared<ParameterState>(model, initial, library, random, tempo);
        entry.Owned = true;
    }
    names.emplace(model->Name, model->Id);
    entries.emplace(model->Id, std::move(entry));
}
const ParameterScope::Entry& ParameterScope::require(const Bank::Guid& id) const {
    const auto found = entries.find(id);
    if (found == entries.end()) throw FormatError("Parameter does not belong to this scope");
    return found->second;
}
float ParameterScope::GetValue(const Bank::Guid& id) const { return require(id).State->GetValue(); }
float ParameterScope::GetTarget(const Bank::Guid& id) const { return require(id).State->GetTarget(); }
Bank::Guid ParameterScope::FindId(const std::string& name) const {
    const auto found = names.find(name);
    if (found == names.end()) throw FormatError("Parameter name not found in scope");
    return found->second;
}
void ParameterScope::SetValue(const Bank::Guid& id, float value, bool immediate) {
    auto& entry = require(id);
    if (!entry.Owned) {
        if (entry.State->IsGlobal()) throw FormatError("Global parameter cannot be set through an event");
        return; // A nested instrument must not overwrite its parent's state.
    }
    entry.State->SetValue(value, immediate || beginning);
}
void ParameterScope::SetAutomaticValue(const Bank::Guid& id, float value, bool immediate) {
    auto& entry = require(id);
    if (!entry.Owned) throw FormatError("Global parameter cannot be set through an event");
    entry.State->SetAutomaticValue(value, immediate);
}
void ParameterScope::SetAutomaticDistance(float value) {
    for (auto& [id, entry] : entries) {
        if (entry.Owned && entry.State->IsReadOnly() && entry.State->GetModel().Type == 1)
            entry.State->SetAutomaticValue(value, true);
    }
}
void ParameterScope::SetTempo(float beatsPerMinute, std::uint32_t tick) {
    if (!std::isfinite(beatsPerMinute) || beatsPerMinute < 0) throw FormatError("Invalid modulation tempo");
    for (auto& item : entries) {
        if (!item.second.Owned) continue;
        item.second.State->SetTempo(beatsPerMinute, tick);
    }
}
void ParameterScope::Release() {
    for (auto& item : entries) {
        if (!item.second.Owned) continue;
        item.second.State->Release();
    }
}
void ParameterScope::Begin() {
    beginning = true;
    for (auto& item : entries) {
        if (!item.second.Owned) continue;
        item.second.State->SetHeld(false);
        item.second.State->ResetModulation();
        const auto target = item.second.State->GetTarget();
        if (item.second.State->IsReadOnly()) item.second.State->SetAutomaticValue(target, true);
        else item.second.State->SetValue(target, true);
    }
}
void ParameterScope::Advance(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) throw FormatError("Invalid parameter elapsed time");
    const bool lock = seconds > 0 && beginning && !global;
    if (seconds > 0) beginning = false;
    for (auto& item : entries) {
        if (!item.second.Owned) continue;
        if (lock) item.second.State->SetHeld(true);
        item.second.State->Advance(seconds);
    }
}
}
