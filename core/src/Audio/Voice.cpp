#include "OpenFmod/Audio/Voice.hpp"
#include "OpenFmod/Audio/Signal/Simd.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace OpenFmod::Audio {
Voice::Voice(std::unique_ptr<IAudioSource> source, VoiceSettings settings, std::uint32_t outputRate, SpeakerMode outputLayout)
    : source(std::move(source)), settings(settings) {
    if (!this->source) throw FormatError("Missing audio source");
    format = this->source->GetFormat();
    if (!outputRate || !format.Rate || !format.Channels || format.Channels > 8 || format.Frames > (std::uint64_t{1} << 53)) {
        throw FormatError("Unsupported audio source format");
    }
    matrix.emplace(SpeakerLayout(format.Channels), outputLayout);
    outputChannels = matrix->GetOutputChannels();
    endFrame = settings.EndFrame.value_or(format.Frames);
    if (endFrame > format.Frames || settings.StartFrame > endFrame) throw FormatError("Invalid voice playback range");
    if (settings.Repeats < -1 || (settings.Repeats && (settings.LoopBegin >= settings.LoopEnd || settings.LoopEnd > endFrame))) {
        throw FormatError("Invalid audio loop range");
    }
    rateRatio = static_cast<double>(format.Rate) / outputRate;
    SetGain(settings.Gain);
    currentGain = settings.GainRampFrames ? 0 : settings.Gain;
    gainRemaining = settings.GainRampFrames;
    if (gainRemaining) gainIncrement = settings.Gain / gainRemaining;
    SetPitch(settings.Pitch);
    position = static_cast<double>(settings.StartFrame);
    this->source->Seek(settings.StartFrame);
}
void Voice::SetGain(float value) {
    if (!std::isfinite(value) || value < 0) throw FormatError("Invalid voice gain");
    if (settings.Gain == value) return;
    settings.Gain = value;
    gainRemaining = settings.GainRampFrames;
    if (gainRemaining) gainIncrement = (value - currentGain) / gainRemaining;
    else currentGain = value;
}
void Voice::SetHeard(bool value) { heard = value; }
void Voice::SetPitch(float value) {
    if (!std::isfinite(value) || value < 0) throw FormatError("Invalid voice pitch");
    settings.Pitch = value;
}
double Voice::rateStep(float masterPitch) const {
    if (!std::isfinite(masterPitch) || masterPitch <= 0) throw FormatError("Invalid master pitch");
    const auto result = rateRatio * settings.Pitch * masterPitch;
    if (!std::isfinite(result) || result < 0) throw FormatError("Voice rate overflow");
    return result;
}
void Voice::advanceLoop() {
    if (!settings.Repeats || position < settings.LoopEnd) return;
    const auto length = settings.LoopEnd - settings.LoopBegin;
    const auto traversals = std::floor((position - settings.LoopBegin) / length);
    if (settings.Repeats < 0 || traversals < settings.Repeats) {
        position = settings.LoopBegin + std::fmod(position - settings.LoopBegin, length);
        if (settings.Repeats > 0) settings.Repeats -= static_cast<std::int32_t>(traversals);
    } else {
        position -= static_cast<double>(settings.Repeats) * length;
        settings.Repeats = 0;
    }
}
void Voice::Finish() {
    if (settings.Repeats != -1) return;
    if (position != settings.LoopEnd) advanceLoop();
    settings.Repeats = 0;
    endFrame = settings.LoopEnd;
    buffered = bufferBegin >= endFrame ? 0 : static_cast<std::size_t>(std::min<std::uint64_t>(buffered, endFrame - bufferBegin));
}
std::optional<std::uint64_t> Voice::FramesUntilEnd(float masterPitch) const {
    return framesUntilEnd(rateStep(masterPitch));
}
bool Voice::measureActive(float masterGain, float masterPitch, std::optional<std::uint64_t>& remaining) const {
    if (!std::isfinite(masterGain) || masterGain < 0) throw FormatError("Invalid master gain");
    if (!std::isfinite(settings.Gain * masterGain)) throw FormatError("Voice gain overflow");
    const auto step = rateStep(masterPitch);
    if (!settings.DelayFrames && !settings.Repeats && position >= endFrame) return false;
    remaining = framesUntilEnd(step);
    return true;
}
std::optional<std::uint64_t> Voice::framesUntilEnd(double step) const {
    if (settings.Repeats < 0) return std::nullopt;
    const auto remaining = std::max(0.0, static_cast<double>(endFrame) - position
        + static_cast<double>(settings.Repeats) * (settings.LoopEnd - settings.LoopBegin));
    if (!step) return remaining ? std::nullopt : std::optional<std::uint64_t>{settings.DelayFrames};
    const auto frames = std::ceil(remaining / step);
    if (frames >= static_cast<double>(std::numeric_limits<std::uint64_t>::max() - settings.DelayFrames)) {
        throw FormatError("Voice duration overflow");
    }
    return settings.DelayFrames + static_cast<std::uint64_t>(frames);
}
void Voice::bufferFrames(std::uint64_t frame) {
    if (buffered && frame >= bufferBegin && frame < bufferBegin + buffered) return;
    source->Seek(frame);
    bufferBegin = frame;
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(512, endFrame - frame));
    buffered = source->Read(buffer.data(), count);
    if (buffered != count) throw FormatError("Audio source duration does not match its data");
    for (std::size_t index = 0; index < buffered * format.Channels; ++index) {
        if (!std::isfinite(buffer[index])) throw FormatError("Nonfinite source sample");
    }
    std::fill_n(converted.data(), buffered * outputChannels, 0.0f);
    matrix->Add(buffer.data(), converted.data(), buffered);
}
std::array<float, 8> Voice::readFrame(std::uint64_t frame) {
    for (const auto& cached : recent) {
        if (cached.Valid && cached.Position == frame) return cached.Value;
    }
    bufferFrames(frame);
    const auto offset = static_cast<std::size_t>(frame - bufferBegin) * outputChannels;
    auto& cached = recent[recentIndex];
    recentIndex = (recentIndex + 1) % recent.size();
    cached.Position = frame;
    cached.Valid = true;
    cached.Value.fill(0);
    std::copy_n(converted.data() + offset, outputChannels, cached.Value.data());
    return cached.Value;
}
VoiceProgress Voice::Skip(std::size_t frames, float masterPitch) {
    const auto step = rateStep(masterPitch);
    std::size_t output = static_cast<std::size_t>(std::min<std::uint64_t>(settings.DelayFrames, frames));
    settings.DelayFrames -= output;
    const auto playing = [&] { return settings.DelayFrames != 0 || settings.Repeats != 0 || position < endFrame; };
    // In one step unless the end or a turn of the loop lies on the way.
    const auto left = frames - output;
    const auto target = position + step * static_cast<double>(left);
    if (left && target < static_cast<double>(settings.Repeats ? settings.LoopEnd : endFrame)) {
        fadePosition += static_cast<std::uint32_t>(std::min<std::size_t>(settings.FadeInFrames - std::min(fadePosition, settings.FadeInFrames), left));
        const auto turned = static_cast<std::uint32_t>(std::min<std::size_t>(gainRemaining, left));
        gainRemaining -= turned;
        if (turned) currentGain = gainRemaining ? currentGain + gainIncrement * static_cast<float>(turned) : settings.Gain;
        position = target;
        return {frames, playing()};
    }
    for (; output < frames; ++output) {
        advanceLoop();
        if (position >= endFrame) return {output, false};
        if (fadePosition < settings.FadeInFrames) ++fadePosition;
        if (gainRemaining) currentGain = --gainRemaining ? currentGain + gainIncrement : settings.Gain;
        position += step;
    }
    return {frames, playing()};
}
std::size_t Voice::mixStretch(float* stereo, std::size_t frames, float masterGain, double step) {
    if (gainRemaining || !heard || heardLevel != heardRamp || fadePosition < settings.FadeInFrames || buffered < 2 || position < bufferBegin) return 0;
    // Every frame and the one after it lie in the buffer, before the end and
    // before a loop turns back.
    auto last = std::min<std::uint64_t>(bufferBegin + buffered, endFrame);
    if (settings.Repeats) last = std::min(last, settings.LoopEnd);
    const auto limit = static_cast<double>(last) - 1;
    const auto gain = currentGain * masterGain;
    const auto* samples = converted.data();
    const auto begin = bufferBegin;
    auto at = position;
    std::size_t count = 0;
#ifdef OPENFMOD_SSE2
    const auto gains = _mm_set1_ps(gain);
    // Two frames at a time: both neighbours of each lie side by side.
    if (outputChannels == 1) for (; count + 3 < frames; count += 4) {
        const double places[4]{at, at + step, at + step + step, at + step + step + step};
        if (!(places[3] < limit)) break;
        __m128 pairs[2];
        alignas(16) float fractions[4];
        const float* from[4];
        for (std::size_t index = 0; index < 4; ++index) {
            const auto frame = static_cast<std::int64_t>(places[index]);
            fractions[index] = static_cast<float>(places[index] - static_cast<double>(frame));
            from[index] = samples + (frame - static_cast<std::int64_t>(begin));
        }
        for (std::size_t half = 0; half < 2; ++half) pairs[half] = _mm_loadh_pi(_mm_loadl_pi(_mm_setzero_ps(),
            reinterpret_cast<const __m64*>(from[2 * half])), reinterpret_cast<const __m64*>(from[2 * half + 1]));
        const auto first = _mm_shuffle_ps(pairs[0], pairs[1], _MM_SHUFFLE(2, 0, 2, 0));
        const auto second = _mm_shuffle_ps(pairs[0], pairs[1], _MM_SHUFFLE(3, 1, 3, 1));
        const auto value = _mm_mul_ps(_mm_add_ps(first, _mm_mul_ps(_mm_sub_ps(second, first), _mm_load_ps(fractions))), gains);
        _mm_storeu_ps(stereo + count, _mm_add_ps(_mm_loadu_ps(stereo + count), value));
        at = places[3] + step;
    }
    else for (; count + 1 < frames; count += 2) {
        const auto after = at + step;
        if (!(after < limit)) break;
        const auto one = static_cast<std::int64_t>(at), two = static_cast<std::int64_t>(after);
        const auto a = _mm_loadu_ps(samples + 2 * (one - static_cast<std::int64_t>(begin)));
        const auto b = _mm_loadu_ps(samples + 2 * (two - static_cast<std::int64_t>(begin)));
        const auto first = _mm_movelh_ps(a, b), second = _mm_movehl_ps(b, a);
        const auto x = static_cast<float>(at - static_cast<double>(one)), y = static_cast<float>(after - static_cast<double>(two));
        const auto fraction = _mm_setr_ps(x, x, y, y);
        const auto value = _mm_mul_ps(_mm_add_ps(first, _mm_mul_ps(_mm_sub_ps(second, first), fraction)), gains);
        _mm_storeu_ps(stereo + 2 * count, _mm_add_ps(_mm_loadu_ps(stereo + 2 * count), value));
        at = after + step;
    }
#endif
    for (; count < frames && at < limit; ++count, at += step) {
        const auto frame = static_cast<std::int64_t>(at);
        const auto fraction = static_cast<float>(at - static_cast<double>(frame));
        const auto* near = samples + outputChannels * (frame - static_cast<std::int64_t>(begin));
        for (std::size_t channel = 0; channel < outputChannels; ++channel) {
            stereo[count * outputChannels + channel] += (near[channel] + (near[channel + outputChannels] - near[channel]) * fraction) * gain;
        }
    }
    position = at;
    return count;
}
VoiceProgress Voice::Mix(float* stereo, std::size_t frames, float masterGain, float masterPitch) {
    if (frames && !stereo) throw FormatError("Missing voice output buffer");
    if (!std::isfinite(masterGain) || masterGain < 0) throw FormatError("Invalid master gain");
    if (!std::isfinite(settings.Gain * masterGain)) throw FormatError("Voice gain overflow");
    const auto step = rateStep(masterPitch);
    if (!frames) return {0, settings.DelayFrames != 0 || settings.Repeats != 0 || position < endFrame};
    if (heardLevel == (heard ? heardRamp : 0)) return heard ? resample(stereo, frames, masterGain, step) : Skip(frames, masterPitch);
    const auto edge = std::min<std::size_t>(frames, heard ? heardRamp - heardLevel : heardLevel);
    const auto turned = resample(stereo, edge, masterGain, step);
    if (!turned.Playing || edge == frames) return turned;
    const auto rest = Mix(stereo + edge * outputChannels, frames - edge, masterGain, masterPitch);
    return {edge + rest.Frames, rest.Playing};
}
VoiceProgress Voice::resample(float* stereo, std::size_t frames, float masterGain, double step) {
    std::size_t output = static_cast<std::size_t>(std::min<std::uint64_t>(settings.DelayFrames, frames));
    settings.DelayFrames -= output;
    if (step == 1 && !settings.Repeats && !gainRemaining && heard && heardLevel == heardRamp && fadePosition >= settings.FadeInFrames && std::trunc(position) == position) {
        auto frame = static_cast<std::uint64_t>(position);
        const auto gain = currentGain * masterGain;
        while (output < frames && frame < endFrame) {
            bufferFrames(frame);
            const auto offset = static_cast<std::size_t>(frame - bufferBegin);
            const auto available = static_cast<std::size_t>(std::min<std::uint64_t>(buffered - offset, endFrame - frame));
            const auto count = std::min(frames - output, available);
            const auto* samples = converted.data() + offset * outputChannels;
            auto* destination = stereo + output * outputChannels;
            for (std::size_t index = 0; index < count * outputChannels; ++index) destination[index] += samples[index] * gain;
            output += count;
            frame += count;
        }
        position = static_cast<double>(frame);
        return {output, settings.DelayFrames != 0 || frame < endFrame};
    }
    for (; output < frames; ++output) {
        if (outputChannels <= 2) output += mixStretch(stereo + output * outputChannels, frames - output, masterGain, step);
        if (output == frames) break;
        advanceLoop();
        if (position >= endFrame) return {output, false};
        const auto frame = static_cast<std::uint64_t>(position);
        const auto fraction = static_cast<float>(position - frame);
        auto next = frame + 1;
        if (settings.Repeats && next == settings.LoopEnd) next = settings.LoopBegin;
        else if (next == endFrame) next = frame;
        const auto mix = [&](const float* first, const float* second) {
            const auto fade = fadePosition < settings.FadeInFrames ? static_cast<float>(fadePosition++) / settings.FadeInFrames : 1;
            const auto gain = currentGain * masterGain * fade * (heardLevel == heardRamp ? 1 : static_cast<float>(heardLevel) / heardRamp);
            for (std::size_t channel = 0; channel < outputChannels; ++channel) {
                stereo[output * outputChannels + channel] += (first[channel] + (second[channel] - first[channel]) * fraction) * gain;
            }
        };
        const auto bufferEnd = bufferBegin + buffered;
        if (frame >= bufferBegin && frame < bufferEnd && (!fraction || (next >= bufferBegin && next < bufferEnd))) {
            const auto* first = converted.data() + static_cast<std::size_t>(frame - bufferBegin) * outputChannels;
            const auto* second = fraction ? converted.data() + static_cast<std::size_t>(next - bufferBegin) * outputChannels : first;
            mix(first, second);
        } else {
            const auto first = readFrame(frame);
            const auto second = fraction ? readFrame(next) : first;
            mix(first.data(), second.data());
        }
        if (heard) heardLevel += heardLevel != heardRamp;
        else if (heardLevel) --heardLevel;
        if (gainRemaining) currentGain = --gainRemaining ? currentGain + gainIncrement : settings.Gain;
        position += step;
    }
    return {frames, settings.DelayFrames != 0 || settings.Repeats != 0 || position < endFrame};
}
}
