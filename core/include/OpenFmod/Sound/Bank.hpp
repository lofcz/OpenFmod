#ifndef OPENFMOD_SOUND_BANK_HPP
#define OPENFMOD_SOUND_BANK_HPP
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Sound {
enum class CodecId : std::uint32_t {
    Unknown = 0,
    Pcm8 = 1,
    Pcm16 = 2,
    Pcm24 = 3,
    Pcm32 = 4,
    PcmFloat = 5,
    GcAdpcm = 6,
    ImaAdpcm = 7,
    Vag = 8,
    Hevag = 9,
    Xma = 10,
    Mpeg = 11,
    Celt = 12,
    At9 = 13,
    Xwma = 14,
    Vorbis = 15,
    Fadpcm = 16,
    Opus = 17
};
const char* CodecName(std::uint32_t codec);
struct Loop {
    std::uint32_t Begin;
    std::uint32_t End;
};
struct Cue {
    std::uint32_t Frame;
    std::string Name;
};
struct SeekPoint {
    std::uint32_t Frame;
    std::uint32_t Offset;
};
struct Sample {
    std::string Name;
    std::uint32_t Codec = static_cast<std::uint32_t>(CodecId::Vorbis);
    std::uint32_t Rate{};
    std::uint32_t Channels{};
    std::uint32_t Frames{};
    float Peak = 1;
    std::optional<Loop> Repeat;
    std::optional<std::uint32_t> VorbisSetup;
    std::vector<Cue> Cues;
    std::vector<SeekPoint> SeekPoints;
    std::string_view Data;
};
struct Bank {
    std::uint32_t Codec{};
    std::uint32_t DataVersion{};
    std::uint32_t Flags{};
    std::vector<Sample> Samples;
};
Bank ReadBank(std::string_view bytes);
}
#endif
