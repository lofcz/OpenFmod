#ifndef OPENFMOD_SOUND_WRITER_HPP
#define OPENFMOD_SOUND_WRITER_HPP
#include "OpenFmod/Sound/Bank.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Sound {
struct SampleInput {
    std::string Name;
    std::uint32_t Rate = 48000;
    std::uint32_t Channels = 1;
    std::optional<Loop> Repeat;
    std::vector<Cue> Cues;
    float Peak = 1.0f;
    std::vector<float> Samples; // interleaved float PCM, size = frames * Channels
};

struct Pcm16SampleInput {
    std::string Name;
    std::uint32_t Rate = 48000;
    std::uint32_t Channels = 1;
    std::optional<Loop> Repeat;
    std::vector<Cue> Cues;
    float Peak = 1.0f;
    std::vector<std::int16_t> Samples; // interleaved int16 PCM, size = frames * Channels
};

// Write a valid FSB5 v1 sound bank with Codec = PCM16 (2).
std::string WriteFsb5Pcm16(const std::vector<Pcm16SampleInput>& samples);
std::string WriteFsb5Pcm16(const std::vector<SampleInput>& samples);

// Write a valid FSB5 v1 sound bank with Codec = PCMFLOAT (5).
std::string WriteFsb5Float(const std::vector<SampleInput>& samples);

// Write a valid FSB5 v1 sound bank with Codec = Vorbis (15), DataVersion = 1,
// libvorbisenc-encoded audio packets, Type-11 setup CRC32 + seek table, and metadata.
// `quality` is in [-10, 100] (default 30, matching FMOD Studio and SetupRegistry's first probe).
std::string WriteFsb5Vorbis(const std::vector<SampleInput>& samples, int quality = 30);

// Codecs this library can encode: PCM8, PCM16, PCM24, PCM32, PCMFLOAT, FADPCM, and Vorbis.
bool CanEncode(CodecId codec);

// Write a valid FSB5 v1 sound bank with any codec of `CanEncode`. Only Vorbis uses `quality`.
std::string WriteFsb5(CodecId codec, const std::vector<SampleInput>& samples, int quality = 30);

// Join encoded sections under an FSB5 v1 header with its hash. The names, or the
// headers when there are none, are padded so that the data starts at a multiple of
// 32 bytes: FMOD's runtime needs that.
std::string JoinFsb5(CodecId codec, std::uint32_t dataVersion, std::size_t sampleCount,
                     std::string headers, std::string names, std::string_view data);
}
#endif
