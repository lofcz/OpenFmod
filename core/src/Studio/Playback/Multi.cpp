#include "OpenFmod/Studio/Playback/Multi.hpp"
#include "OpenFmod/Studio/Event/Model.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Studio {
MultiPlayback::MultiPlayback(const Library& library, const Bank::Guid& instrument, const AutomationBindings& bindings, std::function<float()> random, std::shared_ptr<PlaylistCursor> cursor, PlaybackFactory factory)
    : library(library), model(library.Retain<Instrument>(instrument)), controls(library, *model, bindings, random),
      random(std::move(random)), cursor(std::move(cursor)), factory(std::move(factory)) {
    if (!std::holds_alternative<MultiInstrument>(model->Definition.Source) || !model->Variants) throw FormatError("Multi playback requires a playlist instrument");
    const auto& settings = std::get<MultiInstrument>(model->Definition.Source).Scatter;
    if (settings) {
        scatter = &*settings;
        const auto mode = static_cast<StealingMode>(scatter->Mode);
        if (mode != StealingMode::Reject && mode != StealingMode::Oldest) throw FormatError("Unsupported scatter voice stealing mode");
    }
    if (!this->random || !this->cursor || !this->factory) throw FormatError("Missing playlist playback dependency");
}
void MultiPlayback::next(const AutomationInput& input, double milliseconds, const SoundStart& offset) {
    const auto mode = model->Variants->PlayMode;
    std::optional<std::size_t> index;
    if (model->Variants->SelectionMode == 0 && selected) index = selected;
    else {
        index = cursor->Advance(mode == 1 || mode == 2 ? random() : 0);
        if (model->Variants->SelectionMode == 0) selected = index;
    }
    if (!index || *index >= model->Variants->Entries.size()) throw FormatError("Invalid instrument playlist selection");
    const auto& id = model->Variants->Entries[*index].Id;
    const auto& settings = library.Require<Instrument>(id).Settings;
    if (offset.OffsetTicks > std::numeric_limits<std::uint32_t>::max() - settings.SourceOffsetTicks) throw FormatError("Playlist source offset overflow");
    auto playback = factory(id);
    if (!playback) throw FormatError("Playback factory returned an empty instrument");
    playback->Start({settings.SourceOffsetTicks + offset.OffsetTicks, offset.OffsetPercent, settings.LoopCount}, input);
    child = std::move(playback);
    childStart = milliseconds;
}
void MultiPlayback::spawn(const AutomationInput& input, double milliseconds) {
    if (voices.size() >= scatter->MaxVoices) {
        if (static_cast<StealingMode>(scatter->Mode) != StealingMode::Oldest) return;
        auto& [begin, oldest] = voices.front();
        oldest->Stop(true, milliseconds - begin);
        voices.erase(voices.begin());
    }
    const auto offset = pendingStart.value_or(SoundStart{});
    pendingStart.reset();
    next(input, milliseconds, offset);
    voices.emplace_back(milliseconds, std::move(child));
    ++spawned;
    if (scatter->HasSpawnLimit() && spawned >= scatter->SpawnTotal) emitting = false;
}
void MultiPlayback::scatterVoices(const AutomationInput& input, double milliseconds, double elapsed, float pitch) {
    // The spawn rate and pitch speed up the countdown to the next voice. They
    // act at once: at a rate of zero it stands still, and it goes on from
    // there when the rate rises. A full scatterer that may not steal misses
    // its turn and draws the next interval; it does not wait for a free voice.
    untilSpawn -= elapsed * spawnSpeed;
    spawnSpeed = std::max(0.0f, controls.Get(22)) / 100 * pitch;
    if (!emitting || spawnSpeed <= 0 || untilSpawn > 0 || (lastSpawn && milliseconds <= *lastSpawn)) return;
    const auto minimum = static_cast<double>(scatter->MinimumIntervalSeconds);
    const auto maximum = static_cast<double>(scatter->MaximumIntervalSeconds);
    untilSpawn = std::max(0.0, untilSpawn + 1000 * (minimum + random() * (maximum - minimum)));
    lastSpawn = milliseconds;
    spawn(input, milliseconds);
}
void MultiPlayback::Start(const SoundStart& start, const AutomationInput& input) {
    if (started) throw FormatError("Playlist playback has already started");
    if (start.Repeats < -1 || !std::isfinite(start.OffsetPercent) || start.OffsetPercent < 0 || start.OffsetPercent > 100) throw FormatError("Invalid playlist start position");
    if (model->Variants->Entries.empty()) {
        started = true;
        finished = true;
        return;
    }
    controls.Update(input, 0);
    if (scatter) {
        emitting = true;
        pendingStart = controls.Begin(start);
    } else next(input, 0, controls.Begin(start));
    repeats = start.Repeats;
    started = true;
    Update(input, 0);
}
void MultiPlayback::Update(const AutomationInput& input, double milliseconds, float parentGain, float parentPitch) {
    if (!started) throw FormatError("Playlist playback has not started");
    if (!std::isfinite(milliseconds) || milliseconds < lastUpdate || !std::isfinite(parentGain) || parentGain < 0
        || !std::isfinite(parentPitch) || parentPitch < 0) throw FormatError("Invalid playlist playback update");
    const auto elapsed = milliseconds - lastUpdate;
    lastUpdate = milliseconds;
    if (finished) return;
    controls.Update(input, milliseconds);
    if (releasing && controls.IsFinished(input.Held(milliseconds))) {
        Stop(true, milliseconds);
        return;
    }
    if (scatter) {
        voices.erase(std::remove_if(voices.begin(), voices.end(), [](const auto& voice) {
            return !voice.second->IsPlaying();
        }), voices.end());
        const auto pitch = parentPitch * controls.GetPitch(input);
        scatterVoices(input, milliseconds, elapsed, pitch);
        for (auto& [begin, voice] : voices)
            voice->Update(input, milliseconds - begin, parentGain * controls.GetGain(), pitch);
        finished = !emitting && voices.empty();
        return;
    }
    std::size_t empty = 0;
    while (!child->IsPlaying()) {
        if (releasing || repeats == 0) {
            finished = true;
            return;
        }
        if (repeats > 0) --repeats;
        else if (++empty > model->Variants->Entries.size()) throw FormatError("Infinite playlist made no playback progress");
        next(input, milliseconds, {});
    }
    child->Update(input, milliseconds - childStart, parentGain * controls.GetGain(), parentPitch * controls.GetPitch(input));
}
void MultiPlayback::Stop(bool immediate, double milliseconds) {
    if (!started) throw FormatError("Playlist playback has not started");
    if (!std::isfinite(milliseconds) || milliseconds < lastUpdate) throw FormatError("Invalid playlist stop time");
    if (finished) return;
    emitting = false;
    if (immediate) {
        if (child) child->Stop(true, milliseconds - childStart);
        for (auto& [begin, voice] : voices) voice->Stop(true, milliseconds - begin);
        finished = true;
    } else if (!releasing) {
        controls.Release(milliseconds);
        releasing = true;
        repeats = 0;
        if (controls.IsFinished(milliseconds)) Stop(true, milliseconds);
    }
}
bool MultiPlayback::IsPlaying() const {
    if (!started || finished) return false;
    if (scatter) return emitting || !voices.empty();
    return child->IsPlaying() || (!releasing && repeats != 0);
}
void MultiPlayback::End(bool cutOff, double milliseconds) {
    if (!started || !std::isfinite(milliseconds) || milliseconds < lastUpdate) throw FormatError("Invalid playlist end time");
    if (finished) return;
    if (cutOff || (model->Settings.Flags & 1) || controls.HasEnvelope()) Stop(false, milliseconds);
    else {
        repeats = 0;
        emitting = false;
        if (child) child->End(false, milliseconds - childStart);
        for (auto& [begin, voice] : voices) voice->End(false, milliseconds - begin);
    }
}
}
