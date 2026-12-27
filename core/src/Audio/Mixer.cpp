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
    const auto id = nextId++;
    voices.emplace(id, std::move(voice));
    return id;
}
bool Mixer::Stop(std::uint64_t voice) {
    const auto lock = lockAccess();
    return voices.erase(voice) != 0;
}
void Mixer::Finish(std::uint64_t voice) {
    const auto lock = lockAccess();
    requireVoice(voice).Finish();
}
bool Mixer::IsPlaying(std::uint64_t voice) const {
    const auto lock = lockAccess();
    const auto found = voices.find(voice);
    return found != voices.end() && found->second.FramesUntilEnd(pitch) != std::optional<std::uint64_t>{0};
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
    pitch = value;
}
void Mixer::SetVoiceGain(std::uint64_t voice, float value) {
    const auto lock = lockAccess();
    requireVoice(voice).SetGain(value);
}
void Mixer::SetVoicePitch(std::uint64_t voice, float value) {
    const auto lock = lockAccess();
    requireVoice(voice).SetPitch(value);
}
std::optional<std::uint64_t> Mixer::FramesUntilNextEnd() const {
    const auto lock = lockAccess();
    std::optional<std::uint64_t> result;
    for (const auto& [id, voice] : voices) {
        const auto end = voice.FramesUntilEnd(pitch);
        if (end && (!result || *end < *result)) result = end;
        static_cast<void>(id);
    }
    return result;
}
std::optional<std::uint64_t> Mixer::PruneAndGetNextEnd() {
    const auto lock = lockAccess();
    std::optional<std::uint64_t> result;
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
bool Mixer::render(float* stereo, std::size_t frames, bool unheard, bool clearSilence,
                   const std::function<void(const char*)>& onError) {
    if (frames > std::numeric_limits<std::size_t>::max() / channels || (frames && !stereo)) throw FormatError("Invalid mixer output buffer");
    std::vector<std::string> errors;
    {
        const auto lock = lockAccess();
        if (frames && (clearSilence || !voices.empty())) std::fill_n(stereo, frames * channels, 0.0f);
        if (voices.empty()) return false;
        for (auto iterator = voices.begin(); iterator != voices.end();) {
            try {
                auto& voice = iterator->second;
                if (!(unheard ? voice.Skip(frames, pitch) : voice.Mix(stereo, frames, gain, pitch)).Playing) iterator = voices.erase(iterator);
                else ++iterator;
            } catch (const FormatError& error) {
                if (!onError) throw;
                iterator = voices.erase(iterator);
                errors.emplace_back(error.what());
            }
        }
        for (std::size_t index = 0; index < frames * channels; ++index) {
            if (!std::isfinite(stereo[index])) throw FormatError("Nonfinite mixer output");
        }
    }
    for (const auto& message : errors) if (onError) onError(message.c_str());
    return true;
}
}
