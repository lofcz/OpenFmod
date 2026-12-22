#include "OpenFmod/Studio/Project/StreamPool.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

using namespace OpenFmod;
namespace {
using Source = std::unique_ptr<Audio::IAudioSource>;
using Sample = std::shared_ptr<Sound::Sample>;
void check(bool ok) {
    if (!ok) throw std::runtime_error("PCM stream isolation check failed");
}

struct Counter final : Audio::IAudioSource {
    std::shared_ptr<const Sound::Sample> sample;
    std::uint64_t cursor{};
    inline static unsigned decodes{};
    Counter(std::shared_ptr<const Sound::Sample> sample,
            std::shared_ptr<Sound::Vorbis::SetupRegistry>) : sample(std::move(sample)) {}
    Audio::Format GetFormat() const override {
        return {sample->Rate, sample->Channels, sample->Frames};
    }
    void Seek(std::uint64_t frame) override {
        if (frame > sample->Frames) throw FormatError("Past end");
        cursor = frame;
    }
    std::size_t Read(float* output, std::size_t frames) override {
        ++decodes;
        frames = std::min(frames, static_cast<std::size_t>(sample->Frames - cursor));
        for (std::size_t i = 0; i < frames * sample->Channels; ++i)
            output[i] = static_cast<float>(cursor * sample->Channels + i) + sample->Peak;
        cursor += frames;
        return frames;
    }
};
using Pool = Studio::StreamPool<Counter>;
Sample wave(float marker = 0, unsigned channels = 2) {
    auto sample = std::make_shared<Sound::Sample>();
    sample->Peak = marker;
    sample->Channels = channels;
    sample->Rate = 48000;
    sample->Frames = 8192;
    return sample;
}
void read(Source& voice, std::size_t offset, std::size_t frames = 512, float marker = 0) {
    auto format = voice->GetFormat();
    voice->Seek(offset);
    std::vector<float> out(frames * format.Channels, -1.f);
    auto n = voice->Read(out.data(), frames);
    check(n == std::min(frames, static_cast<std::size_t>(format.Frames) - offset));
    for (std::size_t i = 0; i < out.size(); ++i)
        check(out[i] == (i < n * format.Channels
            ? static_cast<float>(offset * format.Channels + i) + marker : -1.f));
}

}
void CheckStreamPool() {
    Pool library;
    auto sample = wave();
    auto a = library.Create(sample), b = library.Create(sample), paused = library.Create(sample);
    for (auto pos : {0, 512, 1024, 1536}) read(a, pos);
    for (auto pos : {0, 512, 1024, 1536}) read(b, pos);
    // Either voice can lead a loop, and a short final page has no tail.
    for (auto pos : {8100, 0, 512, 0}) {
        read(b, pos);
        read(a, pos);
    }
    check(Counter::decodes == 8);
    read(paused, 0);
    check(Counter::decodes == 9);
    read(a, 200);
    read(b, 600);
    read(a, 712);
    read(b, 1112);
    check(Counter::decodes == 13);

    auto large = library.Create(sample), normal = library.Create(sample);
    read(large, 0, 1024);
    read(normal, 0);
    try { normal->Seek(8193); check(false); } catch (const FormatError&) {}
    read(normal, 8192);

    // Independent libraries may retain the same source. Distinct samples
    // may share metadata and length. Neither can share playback state.
    Pool other;
    auto one = library.Create(sample), two = other.Create(sample), three = library.Create(wave(5));
    const auto prior = Counter::decodes;
    read(one, 0);
    read(two, 0);
    read(three, 0, 512, 5);
    check(Counter::decodes == prior + 3);

    std::weak_ptr<const Sound::Sample> released;
    {
        auto ephemeral = wave();
        released = ephemeral;
        auto left = library.Create(ephemeral), right = library.Create(ephemeral);
        read(left, 0);
        read(right, 0);
    }
    check(released.expired());
    Pool bounded;
    std::vector<Source> held;
    for (int i = 0; i < 33; ++i) {
        auto same = wave(0, 1);
        held.push_back(bounded.Create(same));
        held.push_back(bounded.Create(same));
    }
    const auto start = Counter::decodes;
    for (auto& voice : held) read(voice, 0);
    check(Counter::decodes == start + 32 + 2);
    auto surround = bounded.Create(wave(0, 6));
    read(surround, 0);
}
