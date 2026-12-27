#include "OpenFmod/Sound/Decode.hpp"
#include "OpenFmod/Sound/Vorbis/Decoder.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
namespace OpenFmod::Sound {
namespace {
constexpr std::array<int, 89> kImaStepTable{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
    3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

constexpr std::array<int, 16> kImaIndexTable{
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

// FADPCM linear predictor coefficients (64-scaled fixed point: pred = hist1 * c1 - hist2 * c2).
constexpr std::array<std::array<std::int32_t, 2>, 8> kFadpcmCoefs{{
    {0, 0},
    {60, 0},
    {122, 60},
    {115, 52},
    {98, 55},
    {0, 0},
    {0, 0},
    {0, 0}
}};

std::uint16_t readU16Le(const unsigned char* p) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8));
}

std::int16_t readS16Le(const unsigned char* p) {
    return static_cast<std::int16_t>(readU16Le(p));
}

std::uint32_t readU32Le(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16)
        | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int32_t readS24Le(const unsigned char* p) {
    std::uint32_t v = static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16);
    if (v & 0x800000u) v |= 0xff000000u;
    return static_cast<std::int32_t>(v);
}

std::int32_t readS32Le(const unsigned char* p) {
    return static_cast<std::int32_t>(readU32Le(p));
}

int decodeImaNibble(std::uint8_t nibble, int& predictor, int& stepIndex) {
    const int step = kImaStepTable[static_cast<std::size_t>(stepIndex)];
    int diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) diff = -diff;
    predictor = std::clamp(predictor + diff, -32768, 32767);
    stepIndex = std::clamp(stepIndex + kImaIndexTable[static_cast<std::size_t>(nibble & 0x0Fu)], 0, 88);
    return predictor;
}

std::vector<float> decodePcm(const Sample& sample, std::size_t bytesPerSample) {
    const std::size_t totalSamples = static_cast<std::size_t>(sample.Frames) * sample.Channels;
    if (totalSamples > std::numeric_limits<std::size_t>::max() / bytesPerSample) {
        throw FormatError("Decoded PCM sample is too large");
    }
    const std::size_t needed = totalSamples * bytesPerSample;
    if (sample.Data.size() < needed) {
        throw FormatError("Truncated PCM sample data");
    }
    const auto* src = reinterpret_cast<const unsigned char*>(sample.Data.data());
    std::vector<float> out(totalSamples);
    switch (static_cast<CodecId>(sample.Codec)) {
    case CodecId::Pcm8:
        for (std::size_t i = 0; i < totalSamples; ++i) {
            out[i] = (static_cast<int>(src[i]) - 128) / 128.0f;
        }
        break;
    case CodecId::Pcm16:
        for (std::size_t i = 0; i < totalSamples; ++i) {
            out[i] = static_cast<float>(readS16Le(src + i * 2)) / 32768.0f;
        }
        break;
    case CodecId::Pcm24:
        for (std::size_t i = 0; i < totalSamples; ++i) {
            out[i] = static_cast<float>(readS24Le(src + i * 3)) / 8388608.0f;
        }
        break;
    case CodecId::Pcm32:
        for (std::size_t i = 0; i < totalSamples; ++i) {
            out[i] = static_cast<float>(static_cast<double>(readS32Le(src + i * 4)) / 2147483648.0);
        }
        break;
    case CodecId::PcmFloat:
        for (std::size_t i = 0; i < totalSamples; ++i) {
            const std::uint32_t bits = readU32Le(src + i * 4);
            float value = 0.0f;
            std::memcpy(&value, &bits, sizeof(value));
            if (!std::isfinite(value)) throw FormatError("Nonfinite PCM float sample");
            out[i] = value;
        }
        break;
    default:
        throw FormatError("Unexpected PCM codec");
    }
    return out;
}

// FMOD FSB5 IMA-ADPCM: 36 * channels bytes per block, 64 frames per block.
// Header per block for channels <= 2: `channels` entries of {int16_t predictor, int8_t stepIndex, uint8_t reserved}.
// For channels > 2 all predictors come first, then all {stepIndex, reserved} pairs.
// The predictor is the block's first frame, so the last nibble of each channel is unused.
// Data: interleaved chunks of 4 bytes/channel (8 nibbles) for channels <= 2 (Xbox IMA layout),
// or 2 bytes/channel (4 nibbles) for channels > 2 (multi-channel FSB IMA layout).
std::vector<float> decodeImaAdpcm(const Sample& sample) {
    const std::size_t channels = sample.Channels;
    const std::size_t frames = sample.Frames;
    constexpr std::size_t kFramesPerBlock = 64;
    if (channels > std::numeric_limits<std::size_t>::max() / 36) {
        throw FormatError("IMA-ADPCM block size overflow");
    }
    const std::size_t blockBytes = 36 * channels;
    const std::size_t blocksNeeded = 1 + (frames - 1) / kFramesPerBlock;
    if (blocksNeeded > sample.Data.size() / blockBytes) {
        throw FormatError("Truncated IMA-ADPCM sample data");
    }
    const auto* src = reinterpret_cast<const unsigned char*>(sample.Data.data());
    std::vector<float> out(frames * channels, 0.0f);
    std::vector<int> predictor(channels);
    std::vector<int> stepIndex(channels);

    const std::size_t chunkBytes = channels <= 2 ? 4 : 2;
    const std::size_t chunksPerBlock = 32 / chunkBytes; // 8 for <=2ch, 16 for >2ch

    for (std::size_t block = 0; block < blocksNeeded; ++block) {
        const unsigned char* ptr = src + block * blockBytes;
        for (std::size_t ch = 0; ch < channels; ++ch) {
            const unsigned char* history = ptr + ch * (channels <= 2 ? 4 : 2);
            const unsigned char* step = channels <= 2 ? history + 2 : history + channels * 2;
            predictor[ch] = static_cast<int>(readS16Le(history));
            stepIndex[ch] = *step > 127 ? 0 : std::min(static_cast<int>(*step), 88);
            const std::size_t first = block * kFramesPerBlock;
            if (first < frames) out[first * channels + ch] = static_cast<float>(predictor[ch]) / 32768.0f;
        }
        const unsigned char* dataPtr = ptr + channels * 4;
        const std::size_t blockEnd = std::min(frames, (block + 1) * kFramesPerBlock);
        std::size_t blockFrame = 1;
        for (std::size_t chunk = 0; chunk < chunksPerBlock; ++chunk) {
            for (std::size_t ch = 0; ch < channels; ++ch) {
                for (std::size_t b = 0; b < chunkBytes; ++b) {
                    const std::uint8_t byte = *dataPtr++;
                    const std::size_t f0 = block * kFramesPerBlock + blockFrame + b * 2;
                    const int s0 = decodeImaNibble(static_cast<std::uint8_t>(byte & 0x0Fu), predictor[ch], stepIndex[ch]);
                    if (f0 < blockEnd) out[f0 * channels + ch] = static_cast<float>(s0) / 32768.0f;
                    const std::size_t f1 = f0 + 1;
                    const int s1 = decodeImaNibble(static_cast<std::uint8_t>((byte >> 4) & 0x0Fu), predictor[ch], stepIndex[ch]);
                    if (f1 < blockEnd) out[f1 * channels + ch] = static_cast<float>(s1) / 32768.0f;
                }
            }
            blockFrame += chunkBytes * 2;
        }
    }
    return out;
}

// FMOD FADPCM: 140 bytes per channel block, 256 frames per block.
// Per-channel 140-byte block layout:
//   [0..3]   uint32_t coefs   (8 x 4-bit indices modulo 7, one per 32-sample group)
//   [4..7]   uint32_t shifts  (8 x 4-bit shift values, one per 32-sample group)
//   [8..9]   int16_t  hist1   (s[n-1])
//   [10..11] int16_t  hist2   (s[n-2])
//   [12..139] 8 groups x 4 x uint32_t = 128 bytes (256 signed 4-bit nibbles, low-to-high per word).
std::vector<float> decodeFadpcm(const Sample& sample) {
    const std::size_t channels = sample.Channels;
    const std::size_t frames = sample.Frames;
    constexpr std::size_t kFramesPerBlock = 256;
    constexpr std::size_t kChannelBlockBytes = 140;
    if (channels > std::numeric_limits<std::size_t>::max() / kChannelBlockBytes) {
        throw FormatError("FADPCM block size overflow");
    }
    const std::size_t blockBytes = kChannelBlockBytes * channels;
    const std::size_t blocksNeeded = 1 + (frames - 1) / kFramesPerBlock;
    if (blocksNeeded > sample.Data.size() / blockBytes) {
        throw FormatError("Truncated FADPCM sample data");
    }
    const auto* src = reinterpret_cast<const unsigned char*>(sample.Data.data());
    std::vector<float> out(frames * channels, 0.0f);

    for (std::size_t block = 0; block < blocksNeeded; ++block) {
        for (std::size_t ch = 0; ch < channels; ++ch) {
            const unsigned char* ptr = src + block * blockBytes + ch * kChannelBlockBytes;
            std::uint32_t coefs = readU32Le(ptr);
            std::uint32_t shifts = readU32Le(ptr + 4);
            std::int32_t hist1 = static_cast<std::int32_t>(readS16Le(ptr + 8));
            std::int32_t hist2 = static_cast<std::int32_t>(readS16Le(ptr + 10));
            const unsigned char* nibblePtr = ptr + 12;

            std::size_t blockFrame = 0;
            for (std::size_t group = 0; group < 8; ++group) {
                const std::size_t coefIdx = static_cast<std::size_t>((coefs & 0x0Fu) % 7u);
                const std::uint32_t shift = shifts & 0x0Fu;
                coefs >>= 4;
                shifts >>= 4;

                const std::int32_t c1 = kFadpcmCoefs[coefIdx][0];
                const std::int32_t c2 = kFadpcmCoefs[coefIdx][1];
                const std::int32_t scale = static_cast<std::int32_t>(1u << (6u + shift));

                for (std::size_t wordIdx = 0; wordIdx < 4; ++wordIdx) {
                    std::uint32_t word = readU32Le(nibblePtr);
                    nibblePtr += 4;
                    for (std::size_t nibIdx = 0; nibIdx < 8; ++nibIdx) {
                        const std::uint32_t n = word & 0x0Fu;
                        word >>= 4;
                        const std::int32_t s = (n >= 8u ? static_cast<std::int32_t>(n) - 16 : static_cast<std::int32_t>(n));
                        const std::int32_t residual = s * scale;
                        std::int32_t decoded = (residual + hist1 * c1 - hist2 * c2) >> 6;
                        decoded = std::clamp(decoded, -32768, 32767);
                        hist2 = hist1;
                        hist1 = decoded;
                        const std::size_t frame = block * kFramesPerBlock + blockFrame++;
                        if (frame < frames) {
                            out[frame * channels + ch] = static_cast<float>(decoded) / 32768.0f;
                        }
                    }
                }
            }
        }
    }
    return out;
}
}

std::vector<float> DecodeSample(const Sample& sample, Vorbis::SetupRegistry* vorbisRegistry) {
    if (!sample.Rate || !sample.Channels) throw FormatError("Invalid sample format");
    if (sample.Frames > std::numeric_limits<std::size_t>::max() / sample.Channels) {
        throw FormatError("Decoded sample is too large");
    }
    if (!sample.Frames) return {};
    switch (static_cast<CodecId>(sample.Codec)) {
    case CodecId::Pcm8:
        return decodePcm(sample, 1);
    case CodecId::Pcm16:
        return decodePcm(sample, 2);
    case CodecId::Pcm24:
        return decodePcm(sample, 3);
    case CodecId::Pcm32:
        return decodePcm(sample, 4);
    case CodecId::PcmFloat:
        return decodePcm(sample, 4);
    case CodecId::ImaAdpcm:
        return decodeImaAdpcm(sample);
    case CodecId::Fadpcm:
        return decodeFadpcm(sample);
    case CodecId::Vorbis:
        if (vorbisRegistry) return Vorbis::Decode(sample, *vorbisRegistry);
        {
            Vorbis::SetupRegistry localRegistry;
            return Vorbis::Decode(sample, localRegistry);
        }
    default:
        throw FormatError("Unsupported sample codec: " + std::to_string(sample.Codec));
    }
}

std::vector<float> DecodeSample(const Bank& bank, std::size_t sampleIndex, Vorbis::SetupRegistry* vorbisRegistry) {
    if (sampleIndex >= bank.Samples.size()) throw FormatError("Sample index out of range");
    Sample copy = bank.Samples[sampleIndex];
    copy.Codec = bank.Codec;
    return DecodeSample(copy, vorbisRegistry);
}
}
