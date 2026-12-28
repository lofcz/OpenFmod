#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include <set>
namespace OpenFmod::Studio {
System::System(std::uint32_t sampleRate, std::uint32_t seed) : context(std::make_shared<RuntimeContext>(sampleRate, seed)) { SetProgrammerSoundFactory({}); }
System::~System() { context->StopAll(true); }
Bank::Guid System::LoadBank(std::string bytes) { return LoadBank(ReadProject(std::move(bytes))); }
Bank::Guid System::LoadBank(Project project) {
    const auto bank = context->Resources.Load(std::move(project));
    context->Globals.Refresh(context->Resources);
    context->Buses.Refresh();
    return bank;
}
void System::SetVorbisSetupCache(std::shared_ptr<Sound::Vorbis::ISetupCache> cache) { context->Sources.SetVorbisSetupCache(std::move(cache)); }
void System::SetPcmCache(std::shared_ptr<IPcmCache> cache) { context->Sources.SetPcmCache(std::move(cache)); }
void System::PrepareBank(const Bank::Guid& bank, bool decodeCompressed) {
    const auto project = context->Resources.GetProject(bank);
    for (const auto& wave : project->Sources.Waves) context->Sources.Prepare(wave.first, decodeCompressed);
}
void System::UnloadBank(const Bank::Guid& bank) {
    context->Resources.GetProject(bank);
    const bool output = context->Buses.OwnsOutput(bank);
    if (output) context->StopAll(true);
    std::set<const EventRouting*> unloadedRoutings;
    if (!output) {
        for (const auto& entry : context->Events) if (auto instance = entry.lock()) {
            if (instance->state->BankId == bank && instance->state->Routing)
                unloadedRoutings.insert(instance->state->Routing.get());
        }
    }
    std::vector<std::shared_ptr<EventInstance>> affected;
    for (const auto& entry : context->Events) if (auto instance = entry.lock()) {
        bool unload = output || instance->state->BankId == bank;
        if (!unload && instance->state->Routing) {
            for (auto* parent = instance->state->Routing->Parent.get(); parent; parent = parent->Parent.get()) {
                if (unloadedRoutings.count(parent)) { unload = true; break; }
            }
        }
        if (unload) affected.push_back(std::move(instance));
    }
    for (auto& instance : affected) {
        instance->Stop(true);
        instance->state->Available = false;
    }
    for (auto it = affected.rbegin(); it != affected.rend(); ++it) (*it)->state->Routing.reset();
    affected.clear();
    context->Retain({});
    if (output) context->Buses.ClearOutput();
    else {
        std::vector<SnapshotLayer> activeSnapshots;
        for (const auto& entry : context->Events) if (auto instance = entry.lock(); instance && instance->IsPlaying() && instance->state->Snapshot) {
            const auto& layers = instance->state->Snapshot->GetLayers();
            activeSnapshots.insert(activeSnapshots.end(), layers.begin(), layers.end());
        }
        context->Buses.SetSnapshots(activeSnapshots);
    }
    context->Resources.Unload(bank);
    context->Globals.Refresh(context->Resources);
    context->Buses.Refresh();
    context->Sources.PruneDecoded();
    context->Playlists.Prune();
}
void System::ExchangeSamples(Library& prepared, const Bank::Guid& bank) {
    context->Resources.ExchangeSamples(prepared, bank);
    context->Sources.PruneDecoded();
}
std::vector<Bank::Guid> System::GetEvents() const {
    std::vector<Bank::Guid> result;
    for (const auto& event : context->Resources.GetAll<PropertyModel<Event>>()) if (event->Definition.Flags & 1) result.push_back(event->Definition.Id);
    return result;
}
std::vector<Bank::Guid> System::GetEvents(const Bank::Guid& bank) const {
    std::vector<Bank::Guid> result;
    const auto project = context->Resources.GetProject(bank);
    for (const auto& [id, event] : project->Events) if (event.Definition.Flags & 1) result.push_back(id);
    return result;
}
Bank::Guid System::FindParameter(const std::string& name) const { return context->Globals.FindId(name); }
Bank::Guid System::FindId(const std::string& path) const { return context->Resources.FindId(path); }
std::string System::GetPath(const Bank::Guid& id) const { return context->Resources.GetPath(id); }
std::shared_ptr<EventInstance> System::CreateInstance(const Bank::Guid& event, EventCreationProfile* profile) { return context->Create(event, {}, {}, profile); }
void System::SetBusVolume(const Bank::Guid& bus, float volume) { context->Buses.SetVolume(bus, volume); }
void System::SetParameter(const Bank::Guid& parameter, float value, bool immediate) { context->Globals.SetValue(parameter, value, immediate); }
void System::SetMixBlock(std::uint32_t frames) {
    context->MixBlock = frames;
    context->Buses.SetSendDelay(frames);
}
void System::SetVoiceLimits(const Audio::VoiceLimits& limits) { context->Buses.SetVoiceLimits(limits); }
Audio::VoiceCount System::CountVoices() const { return context->Buses.CountVoices(); }
void System::SetProgrammerSoundFactory(ProgrammerSoundFactory factory) {
    context->Programmer = std::move(factory);
    if (context->Programmer) return;
    context->Programmer = [&sources = context->Sources](const std::string& name) {
        auto result = sources.CreateFromTable(name);
        if (!result) throw FormatError("Programmer instrument requires a sound provider: " + name);
        return result;
    };
}
std::unique_ptr<Audio::IAudioSource> System::CreateTableSound(const std::string& key) { return context->Sources.CreateFromTable(key); }
void System::Render(float* stereo, std::size_t frames, RenderProfile* profile) { context->Render(stereo, frames, profile); }
void System::StopAll(bool immediate) { context->StopAll(immediate); }
}
