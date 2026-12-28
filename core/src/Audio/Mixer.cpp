#include "OpenFmod/Audio/Mixer.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>
namespace OpenFmod::Audio {
Mixer::Mixer(std::uint32_t rate, SpeakerMode layout, Access access) : rate(rate), layout(layout), channels(Speakers(layout).GetChannels()) {
    if (!rate) throw FormatError("Invalid output sample rate");
    if (access == Access::Synchronized) mutex.emplace();
}
std::unique_lock<std::mutex> Mixer::lockAccess() const {
    if (!mutex) return {};
    return std::unique_lock<std::mutex>(*mutex);
}
std::uint64_t Mixer::Play(std::unique_ptr<IAudioSource> source, VoiceSettings settings) {
    Voice voice(std::move(source), settings, rate, layout);
    const auto lock = lockAccess();
    if (!nextId) throw FormatError("Audio voice identifier overflow");
    settle();
    const auto id = nextId++;
    voices.emplace(id, std::move(voice));
    if (unranked) unranked->store(true, std::memory_order_relaxed);
    dormant = false;
    return id;
}
bool Mixer::Stop(std::uint64_t voice) {
    const auto lock = lockAccess();
    return voices.erase(voice) != 0;
}
void Mixer::Finish(std::uint64_t voice) {
    const auto lock = lockAccess();
    requireVoice(voice);
    settle();
    if (const auto found = voices.find(voice); found != voices.end()) found->second.Finish();
}
bool Mixer::IsPlaying(std::uint64_t voice) const {
    const auto lock = lockAccess();
    const auto found = voices.find(voice);
    return found != voices.end() && isLive(found->second);
}
void Mixer::SetGain(float value) {
    if (!std::isfinite(value) || value < 0) throw FormatError("Invalid mixer gain");
    const auto lock = lockAccess();
    gain = value;
}
Voice& Mixer::requireVoice(std::uint64_t voice) {
    const auto found = voices.find(voice);
    if (found == voices.end()) throw FormatError("Unknown audio voice");
    return found->second;
}
float Mixer::GetPitch() const {
    const auto lock = lockAccess();
    return pitch;
}
void Mixer::SetPitch(float value) {
    if (!std::isfinite(value) || value <= 0) throw FormatError("Invalid mixer pitch");
    const auto lock = lockAccess();
    if (pitch != value) settle();
    pitch = value;
}
void Mixer::SetVoiceGain(std::uint64_t voice, float value) {
    const auto lock = lockAccess();
    requireVoice(voice).SetGain(value);
}
void Mixer::SetVoicePitch(std::uint64_t voice, float value) {
    const auto lock = lockAccess();
    requireVoice(voice);
    settle();
    if (const auto found = voices.find(voice); found != voices.end()) found->second.SetPitch(value);
}
std::optional<std::uint64_t> Mixer::FramesUntilNextEnd() const {
    const auto lock = lockAccess();
    std::optional<std::uint64_t> result;
    for (const auto& [id, voice] : voices) {
        auto end = voice.FramesUntilEnd(pitch);
        if (end) *end -= std::min(*end, debt(voice));
        if (end && (!result || *end < *result)) result = end;
        static_cast<void>(id);
    }
    return result;
}
std::optional<std::uint64_t> Mixer::PruneAndGetNextEnd() {
    const auto lock = lockAccess();
    std::optional<std::uint64_t> result;
    // Nobody hears them end: that need not split a block.
    if (dormant) return result;
    for (auto current = voices.begin(); current != voices.end();) {
        auto& voice = current->second;
        std::optional<std::uint64_t> end;
        if (!voice.measureActive(gain, pitch, end)) {
            current = voices.erase(current);
            continue;
        }
        if (end && (!result || *end < *result)) result = end;
        ++current;
    }
    return result;
}
void Mixer::Render(float* stereo, std::size_t frames) {
    render(stereo, frames, false, true);
}
bool Mixer::rest(std::size_t frames) {
    const auto lock = lockAccess();
    if (voices.empty()) return true;
    if (!dormant) {
        settle();
        return false;
    }
    owed += frames;
    return true;
}
void Mixer::settle() {
    const auto frames = static_cast<std::size_t>(debt());
    owed = 0;
    if (asleep) asleepSince = clock->load(std::memory_order_relaxed);
    if (frames) for (auto current = voices.begin(); current != voices.end();) {
        if (!current->second.order || current->second.Skip(frames, pitch).Playing) ++current;
        else current = voices.erase(current);
    }
}
void Mixer::sleep() {
    const auto lock = lockAccess();
    asleep = true;
    asleepSince = clock->load(std::memory_order_relaxed);
}
void Mixer::wake() {
    const auto lock = lockAccess();
    owed = debt();
    asleep = false;
}
bool Mixer::isLive(const Voice& voice) const {
    const auto end = voice.FramesUntilEnd(pitch);
    return !end || *end > debt(voice);
}
bool Mixer::render(float* stereo, std::size_t frames, bool unheard, bool clearSilence,
                   const std::function<void(const char*)>& onError) {
    if (frames > std::numeric_limits<std::size_t>::max() / channels || (frames && !stereo)) throw FormatError("Invalid mixer output buffer");
    std::vector<std::string> errors;
    bool silent = false;
    {
        const auto lock = lockAccess();
        if (frames && (clearSilence || !voices.empty())) std::fill_n(stereo, frames * channels, 0.0f);
        settle();
        if (voices.empty()) return false;
        // Whether anything was mixed: voices that only run on leave silence.
        bool sounded = false;
        dormant = true;
        for (auto iterator = voices.begin(); iterator != voices.end();) {
            try {
                auto& voice = iterator->second;
                voice.begun = true;
                const bool awake = voice.heard || voice.heardLevel;
                sounded = sounded || (!unheard && awake);
                // Out of a silent bus it goes quietly, and comes back in softly.
                if (unheard && !voice.heard) voice.heardLevel = 0;
                else if (awake) dormant = false;
                if (!(unheard ? voice.Skip(frames, pitch) : voice.Mix(stereo, frames, gain, pitch)).Playing) iterator = voices.erase(iterator);
                else ++iterator;
            } catch (const FormatError& error) {
                if (!onError) throw;
                iterator = voices.erase(iterator);
                errors.emplace_back(error.what());
            }
        }
        if (sounded) for (std::size_t index = 0; index < frames * channels; ++index) {
            if (!std::isfinite(stereo[index])) throw FormatError("Nonfinite mixer output");
        }
        silent = !sounded;
    }
    for (const auto& message : errors) if (onError) onError(message.c_str());
    return !silent;
}
}
