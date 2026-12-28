#include "OpenFmod/Sound/Writer.hpp"
#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include "OpenFmod/Sound/Vorbis/State.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Md5.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <vorbis/vorbisenc.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
namespace OpenFmod::Sound {
namespace {
constexpr std::array<std::uint32_t, 11> kRateTable{
    4000, 8000, 11000, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 96000
};
constexpr std::array<std::uint32_t, 4> kChannelTable{1, 2, 6, 8};

void appendUnsigned(std::string& out, std::uint64_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) {
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xFFu));
    }
}

void appendFloat(std::string& out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    appendUnsigned(out, bits, 4);
}

struct EncodedSample {
    std::string Name;
    std::uint32_t Rate{};
    std::uint32_t Channels{};
    std::uint32_t Frames{};
    std::optional<Loop> Repeat;
    std::optional<std::uint32_t> VorbisSetup;
    std::vector<SeekPoint> SeekPoints;
    std::vector<Cue> Cues;
    float Peak = 1.0f;
    std::string Payload;
};

struct MetadataChunk {
    std::uint32_t Type{};
    std::string Payload;
};

std::string writeFsb5(CodecId codec, const std::vector<EncodedSample>& samples) {
    if (samples.empty()) throw FormatError("Cannot write an empty FSB5 sound bank");
    if (samples.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Too many samples for FSB5 sound bank");
    }

    std::string headers;
    std::string dataSection;
    bool hasNames = false;

    for (const auto& sample : samples) {
        if (!sample.Rate) throw FormatError("Sample rate must be positive");
        if (!sample.Channels || sample.Channels > 255) throw FormatError("Invalid sample channel count");
        if (!sample.Frames || sample.Frames > 0x3FFFFFFFu) throw FormatError("Invalid sample frame count");
        if (!std::isfinite(sample.Peak) || sample.Peak < 0.0f) throw FormatError("Invalid sample peak");
        if (sample.Repeat) {
            if (sample.Repeat->Begin > sample.Repeat->End || sample.Repeat->End >= sample.Frames) {
                throw FormatError("Invalid sample loop range");
            }
        }
        for (const auto& cue : sample.Cues) {
            if (cue.Frame > sample.Frames) throw FormatError("Sample cue outside sample range");
            if (cue.Name.size() >= 256) throw FormatError("Sample cue name exceeds 255 bytes");
            if (cue.Name.find('\0') != std::string::npos) {
                throw FormatError("Sample cue name contains embedded NUL byte");
            }
        }
        if (!sample.Name.empty()) hasNames = true;

        if (dataSection.size() % 32 != 0) {
            dataSection.append(32 - (dataSection.size() % 32), '\0');
        }
        const std::size_t dataOffset = dataSection.size();
        if ((dataOffset / 32) > 0x7FFFFFFu) throw FormatError("FSB5 sample data offset overflow");

        dataSection.append(sample.Payload);
        if (dataSection.size() % 32 != 0) {
            dataSection.append(32 - (dataSection.size() % 32), '\0');
        }

        std::uint64_t rateIndex = 0;
        bool needRateMeta = true;
        for (std::size_t i = 0; i < kRateTable.size(); ++i) {
            // Readers disagree about the 12000 Hz code, so store that rate in full.
            if (kRateTable[i] == sample.Rate && sample.Rate != 12000) {
                rateIndex = i;
                needRateMeta = false;
                break;
            }
        }

        std::uint64_t channelIndex = 0;
        bool needChannelMeta = true;
        for (std::size_t i = 0; i < kChannelTable.size(); ++i) {
            if (kChannelTable[i] == sample.Channels) {
                channelIndex = i;
                needChannelMeta = false;
                break;
            }
        }

        std::vector<MetadataChunk> metadata;
        if (needRateMeta) {
            MetadataChunk chunk{2, {}};
            appendUnsigned(chunk.Payload, sample.Rate, 4);
            metadata.push_back(std::move(chunk));
        }
        if (sample.Repeat) {
            MetadataChunk chunk{3, {}};
            appendUnsigned(chunk.Payload, sample.Repeat->Begin, 4);
            appendUnsigned(chunk.Payload, sample.Repeat->End, 4);
            metadata.push_back(std::move(chunk));
        }
        if (!sample.Cues.empty()) {
            const bool named = std::any_of(sample.Cues.begin(), sample.Cues.end(),
                [](const auto& cue) { return !cue.Name.empty(); });
            MetadataChunk chunk{named ? 4u : 5u, {}};
            for (const auto& cue : sample.Cues) {
                appendUnsigned(chunk.Payload, cue.Frame, 4);
                if (!named) continue;
                chunk.Payload.append(cue.Name);
                chunk.Payload.append(256 - cue.Name.size(), '\0');
            }
            metadata.push_back(std::move(chunk));
        }
        if (sample.VorbisSetup) {
            MetadataChunk chunk{11, {}};
            appendUnsigned(chunk.Payload, *sample.VorbisSetup, 4);
            appendUnsigned(chunk.Payload, sample.SeekPoints.size() * 8, 4);
            for (const auto& point : sample.SeekPoints) {
                appendUnsigned(chunk.Payload, point.Frame, 4);
                appendUnsigned(chunk.Payload, point.Offset, 4);
            }
            metadata.push_back(std::move(chunk));
        }
        if (sample.Peak != 1.0f) {
            MetadataChunk chunk{13, {}};
            appendFloat(chunk.Payload, sample.Peak);
            metadata.push_back(std::move(chunk));
        }
        if (needChannelMeta) {
            // As layers of the one channel that the header counts.
            MetadataChunk chunk{14, {}};
            appendUnsigned(chunk.Payload, sample.Channels, 4);
            metadata.push_back(std::move(chunk));
        }

        const std::uint64_t bits =
            (static_cast<std::uint64_t>(sample.Frames) << 34)
            | ((static_cast<std::uint64_t>(dataOffset / 32) & 0x7FFFFFFu) << 7)
            | ((channelIndex & 0x3u) << 5)
            | ((rateIndex & 0xFu) << 1)
            | (metadata.empty() ? 0u : 1u);
        appendUnsigned(headers, bits, 8);

        for (std::size_t i = 0; i < metadata.size(); ++i) {
            const auto& chunk = metadata[i];
            if (chunk.Payload.size() > 0xFFFFFFu) throw FormatError("FSB5 metadata chunk too large");
            const std::uint32_t metaHeader =
                ((chunk.Type & 0x7Fu) << 25)
                | ((static_cast<std::uint32_t>(chunk.Payload.size()) & 0xFFFFFFu) << 1)
                | (i + 1 < metadata.size() ? 1u : 0u);
            appendUnsigned(headers, metaHeader, 4);
            headers.append(chunk.Payload);
        }
    }

    std::string nameSection;
    if (hasNames) {
        if (samples.size() > std::numeric_limits<std::uint32_t>::max() / 4) {
            throw FormatError("FSB5 name table overflow");
        }
        const std::size_t tableBytes = samples.size() * 4;
        std::string stringBlob;
        std::vector<std::uint32_t> nameOffsets;
        nameOffsets.reserve(samples.size());
        for (const auto& sample : samples) {
            if (sample.Name.find('\0') != std::string::npos) {
                throw FormatError("Sample name contains embedded NUL byte");
            }
            if (stringBlob.size() > std::numeric_limits<std::uint32_t>::max() - tableBytes) {
                throw FormatError("FSB5 name table overflow");
            }
            const std::size_t offset = tableBytes + stringBlob.size();
            nameOffsets.push_back(static_cast<std::uint32_t>(offset));
            stringBlob.append(sample.Name);
            stringBlob.push_back('\0');
        }
        for (const auto offset : nameOffsets) appendUnsigned(nameSection, offset, 4);
        nameSection.append(stringBlob);
    }

    return JoinFsb5(codec, codec == CodecId::Vorbis ? 1u : 0u, samples.size(), std::move(headers), std::move(nameSection), dataSection);
}

std::int16_t floatToPcm16(float value) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite PCM sample input");
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    // The inverse of the decoder's scale, so that 16-bit input survives unchanged.
    const long rounded = std::lround(static_cast<double>(clamped) * 32768.0);
    return static_cast<std::int16_t>(std::clamp<long>(rounded, -32768L, 32767L));
}

std::string encodeInteger(const SampleInput& input, std::size_t width) {
    std::string result;
    result.reserve(input.Samples.size() * width);
    const double scale = std::ldexp(1.0, static_cast<int>(width) * 8 - 1);
    for (const float value : input.Samples) {
        if (!std::isfinite(value)) throw FormatError("Nonfinite PCM sample input");
        auto rounded = std::llround(static_cast<double>(value) * scale);
        rounded = std::clamp(rounded, static_cast<long long>(-scale), static_cast<long long>(scale) - 1);
        if (width == 1) rounded += 128; // PCM8 is unsigned.
        appendUnsigned(result, static_cast<std::uint64_t>(rounded), width);
    }
    return result;
}

// Blocks of 140 bytes per channel, as DecodeSample describes. Every group of 32
// frames takes the predictor and shift with the least squared error.
std::string encodeFadpcm(const SampleInput& input) {
    constexpr std::size_t kFrames = 256;
    constexpr std::array<std::array<std::int32_t, 2>, 5> kPredictors{{{0, 0}, {60, 0}, {122, 60}, {115, 52}, {98, 55}}};
    const std::size_t frames = input.Samples.size() / input.Channels;
    const std::size_t blocks = (frames + kFrames - 1) / kFrames;
    std::string result;
    result.reserve(blocks * input.Channels * 140);
    for (std::size_t block = 0; block < blocks; ++block) {
        for (std::size_t channel = 0; channel < input.Channels; ++channel) {
            const auto read = [&](std::size_t frame) -> std::int32_t {
                return frame < frames ? floatToPcm16(input.Samples[frame * input.Channels + channel]) : 0;
            };
            const std::size_t first = block * kFrames;
            std::int32_t last = block ? read(first - 1) : 0;
            std::int32_t older = block ? read(first - 2) : 0;
            const auto header = std::array<std::int32_t, 2>{last, older};
            std::uint32_t predictors = 0;
            std::uint32_t shifts = 0;
            std::string words;
            for (std::size_t group = 0; group < 8; ++group) {
                std::int64_t least = std::numeric_limits<std::int64_t>::max();
                std::array<std::int32_t, 2> state{};
                std::array<std::uint32_t, 4> chosen{};
                std::uint32_t predictor = 0;
                std::uint32_t shift = 0;
                for (std::uint32_t candidate = 0; candidate < kPredictors.size(); ++candidate) {
                    for (std::uint32_t bits = 0; bits < 14; ++bits) {
                        const std::int32_t scale = std::int32_t{1} << (6 + bits);
                        std::int32_t h1 = last;
                        std::int32_t h2 = older;
                        std::int64_t error = 0;
                        std::array<std::uint32_t, 4> packed{};
                        for (std::size_t index = 0; index < 32 && error < least; ++index) {
                            const std::int32_t target = read(first + group * 32 + index);
                            const std::int32_t predicted = h1 * kPredictors[candidate][0] - h2 * kPredictors[candidate][1];
                            const auto residual = static_cast<double>(target * 64 - predicted) / scale;
                            const auto nibble = static_cast<std::int32_t>(std::clamp(std::lround(residual), -8L, 7L));
                            const std::int32_t decoded = std::clamp((nibble * scale + predicted) >> 6, -32768, 32767);
                            const std::int64_t difference = decoded - target;
                            error += difference * difference;
                            packed[index / 8] |= (static_cast<std::uint32_t>(nibble) & 0x0Fu) << (index % 8 * 4);
                            h2 = h1;
                            h1 = decoded;
                        }
                        if (error >= least) continue;
                        least = error;
                        state = {h1, h2};
                        chosen = packed;
                        predictor = candidate;
                        shift = bits;
                    }
                }
                last = state[0];
                older = state[1];
                predictors |= predictor << (group * 4);
                shifts |= shift << (group * 4);
                for (const auto word : chosen) appendUnsigned(words, word, 4);
            }
            appendUnsigned(result, predictors, 4);
            appendUnsigned(result, shifts, 4);
            for (const auto value : header) appendUnsigned(result, static_cast<std::uint32_t>(value), 2);
            result.append(words);
        }
    }
    return result;
}
}

std::string WriteFsb5Pcm16(const std::vector<Pcm16SampleInput>& samples) {
    std::vector<EncodedSample> encoded;
    encoded.reserve(samples.size());
    for (const auto& input : samples) {
        if (!input.Channels) throw FormatError("Invalid sample channel count");
        if (input.Samples.empty() || input.Samples.size() % input.Channels != 0) {
            throw FormatError("Sample count must be a positive multiple of channel count");
        }
        const std::size_t totalFrames = input.Samples.size() / input.Channels;
        if (totalFrames > 0x3FFFFFFFu) {
            throw FormatError("PCM16 sample exceeds FSB5 frame limit");
        }
        if (input.Samples.size() > std::numeric_limits<std::size_t>::max() / 2) {
            throw FormatError("PCM16 sample payload exceeds size limit");
        }
        EncodedSample item;
        item.Name = input.Name;
        item.Rate = input.Rate;
        item.Channels = input.Channels;
        item.Frames = static_cast<std::uint32_t>(totalFrames);
        item.Repeat = input.Repeat;
        item.Cues = input.Cues;
        item.Peak = input.Peak;
        item.Payload.reserve(input.Samples.size() * 2);
        for (const auto s : input.Samples) {
            appendUnsigned(item.Payload, static_cast<std::uint16_t>(s), 2);
        }
        // FMOD's own banks have 16 silent frames after PCM16 audio.
        item.Payload.append(std::size_t{16} * input.Channels * 2, '\0');
        encoded.push_back(std::move(item));
    }
    return writeFsb5(CodecId::Pcm16, encoded);
}

std::string WriteFsb5Pcm16(const std::vector<SampleInput>& samples) {
    std::vector<Pcm16SampleInput> converted;
    converted.reserve(samples.size());
    for (const auto& input : samples) {
        Pcm16SampleInput item;
        item.Name = input.Name;
        item.Rate = input.Rate;
        item.Channels = input.Channels;
        item.Repeat = input.Repeat;
        item.Cues = input.Cues;
        item.Peak = input.Peak;
        item.Samples.reserve(input.Samples.size());
        for (const float v : input.Samples) item.Samples.push_back(floatToPcm16(v));
        converted.push_back(std::move(item));
    }
    return WriteFsb5Pcm16(converted);
}

std::string WriteFsb5Float(const std::vector<SampleInput>& samples) {
    std::vector<EncodedSample> encoded;
    encoded.reserve(samples.size());
    for (const auto& input : samples) {
        if (!input.Channels) throw FormatError("Invalid sample channel count");
        if (input.Samples.empty() || input.Samples.size() % input.Channels != 0) {
            throw FormatError("Sample count must be a positive multiple of channel count");
        }
        const std::size_t totalFrames = input.Samples.size() / input.Channels;
        if (totalFrames > 0x3FFFFFFFu) {
            throw FormatError("PCM float sample exceeds FSB5 frame limit");
        }
        if (input.Samples.size() > std::numeric_limits<std::size_t>::max() / 4) {
            throw FormatError("PCM float sample payload exceeds size limit");
        }
        EncodedSample item;
        item.Name = input.Name;
        item.Rate = input.Rate;
        item.Channels = input.Channels;
        item.Frames = static_cast<std::uint32_t>(totalFrames);
        item.Repeat = input.Repeat;
        item.Cues = input.Cues;
        item.Peak = input.Peak;
        item.Payload.reserve(input.Samples.size() * 4);
        for (const float v : input.Samples) {
            if (!std::isfinite(v)) throw FormatError("Nonfinite PCM float sample input");
            appendFloat(item.Payload, v);
        }
        encoded.push_back(std::move(item));
    }
    return writeFsb5(CodecId::PcmFloat, encoded);
}

std::string WriteFsb5Vorbis(const std::vector<SampleInput>& samples, int quality) {
    if (quality < -10 || quality > 100) {
        throw FormatError("Vorbis quality must be in [-10, 100]");
    }
    std::vector<EncodedSample> encoded;
    encoded.reserve(samples.size());

    for (const auto& input : samples) {
        if (!input.Rate || input.Rate > static_cast<std::uint32_t>(std::numeric_limits<long>::max())) {
            throw FormatError("Invalid Vorbis sample rate");
        }
        if (!input.Channels || input.Channels > 255) {
            throw FormatError("Invalid Vorbis channel count");
        }
        if (input.Samples.empty() || input.Samples.size() % input.Channels != 0) {
            throw FormatError("Sample count must be a positive multiple of channel count");
        }
        const std::size_t totalFrames = input.Samples.size() / input.Channels;
        if (totalFrames > 0x3FFFFFFFu) throw FormatError("Vorbis sample exceeds FSB5 frame limit");

        Vorbis::State encoder;
        // libvorbis has a 5.1 mode of its own that FMOD's runtime does not know.
        int coupling = input.Channels == 2 ? 1 : 0;
        if (vorbis_encode_setup_vbr(&encoder.Info, static_cast<long>(input.Channels),
                                    static_cast<long>(Vorbis::EncoderRate(input.Rate)), quality / 100.0f)) {
            throw FormatError("Cannot configure Vorbis encoder");
        }
        if (vorbis_encode_ctl(&encoder.Info, OV_ECTL_COUPLING_SET, &coupling)
            || vorbis_encode_setup_init(&encoder.Info)) {
            throw FormatError("Cannot initialize Vorbis encoder setup");
        }
        if (vorbis_analysis_init(&encoder.Dsp, &encoder.Info)
            || vorbis_block_init(&encoder.Dsp, &encoder.Block)) {
            throw FormatError("Cannot initialize Vorbis analysis state");
        }

        ogg_packet identification{}, comment{}, setup{};
        if (vorbis_analysis_headerout(&encoder.Dsp, &encoder.Comment, &identification, &comment, &setup)) {
            throw FormatError("Cannot generate Vorbis headers");
        }

        EncodedSample item;
        item.Name = input.Name;
        item.Rate = input.Rate;
        item.Channels = input.Channels;
        item.Frames = static_cast<std::uint32_t>(totalFrames);
        item.Repeat = input.Repeat;
        item.Cues = input.Cues;
        item.Peak = input.Peak;
        item.VorbisSetup = Binary::Crc32(
            {reinterpret_cast<const char*>(setup.packet), static_cast<std::size_t>(setup.bytes)});

        // As in FMOD's own banks there is a seek point for each full second:
        // the last packet that ends by then.
        std::uint64_t nextSecond = input.Rate;
        SeekPoint previous{};
        bool complete = false;
        auto drainBlocks = [&]() {
            while (vorbis_analysis_blockout(&encoder.Dsp, &encoder.Block) == 1) {
                if (vorbis_analysis(&encoder.Block, nullptr) || vorbis_bitrate_addblock(&encoder.Block)) {
                    throw FormatError("Cannot encode Vorbis audio block");
                }
                ogg_packet packet{};
                while (vorbis_bitrate_flushpacket(&encoder.Dsp, &packet)) {
                    if (packet.bytes <= 0 || complete) continue;
                    if (packet.bytes > 65535) throw FormatError("Vorbis packet exceeds FSB5 size limit");
                    const std::size_t pktOffset = item.Payload.size();
                    if (pktOffset > std::numeric_limits<std::uint32_t>::max()) {
                        throw FormatError("Vorbis sample payload exceeds 4 GiB limit");
                    }
                    appendUnsigned(item.Payload, static_cast<std::uint16_t>(packet.bytes), 2);
                    item.Payload.append(reinterpret_cast<const char*>(packet.packet),
                                        static_cast<std::size_t>(packet.bytes));
                    const auto end = static_cast<std::uint64_t>(std::max<ogg_int64_t>(packet.granulepos, 0));
                    for (; end > nextSecond && nextSecond < totalFrames; nextSecond += input.Rate) {
                        item.SeekPoints.push_back(previous);
                    }
                    complete = end >= totalFrames;
                    previous = {static_cast<std::uint32_t>(std::min<std::uint64_t>(end, totalFrames)), static_cast<std::uint32_t>(pktOffset)};
                }
            }
        };

        constexpr std::size_t kChunkFrames = 4096;
        std::size_t submitted = 0;
        while (submitted < totalFrames) {
            const std::size_t count = std::min(kChunkFrames, totalFrames - submitted);
            float** buffer = vorbis_analysis_buffer(&encoder.Dsp, static_cast<int>(count));
            if (!buffer) throw FormatError("Cannot allocate Vorbis analysis buffer");
            for (std::size_t f = 0; f < count; ++f) {
                const std::size_t base = (submitted + f) * input.Channels;
                for (std::uint32_t ch = 0; ch < input.Channels; ++ch) {
                    const float v = input.Samples[base + ch];
                    if (!std::isfinite(v)) throw FormatError("Nonfinite Vorbis sample input");
                    buffer[ch][f] = v;
                }
            }
            if (vorbis_analysis_wrote(&encoder.Dsp, static_cast<int>(count))) {
                throw FormatError("Cannot submit PCM frames to Vorbis encoder");
            }
            drainBlocks();
            submitted += count;
        }
        if (vorbis_analysis_wrote(&encoder.Dsp, 0)) {
            throw FormatError("Cannot finalize Vorbis encoder");
        }
        drainBlocks();
        if (item.Payload.empty()) throw FormatError("Vorbis encoder produced no audio packets");
        encoded.push_back(std::move(item));
    }
    return writeFsb5(CodecId::Vorbis, encoded);
}

bool CanEncode(CodecId codec) {
    switch (codec) {
    case CodecId::Pcm8:
    case CodecId::Pcm16:
    case CodecId::Pcm24:
    case CodecId::Pcm32:
    case CodecId::PcmFloat:
    case CodecId::Fadpcm:
    case CodecId::Vorbis:
        return true;
    default:
        return false;
    }
}

std::string WriteFsb5(CodecId codec, const std::vector<SampleInput>& samples, int quality) {
    if (codec == CodecId::Pcm16) return WriteFsb5Pcm16(samples);
    if (codec == CodecId::PcmFloat) return WriteFsb5Float(samples);
    if (codec == CodecId::Vorbis) return WriteFsb5Vorbis(samples, quality);
    if (!CanEncode(codec)) {
        throw FormatError(std::string("No encoder for codec ") + CodecName(static_cast<std::uint32_t>(codec)));
    }
    std::vector<EncodedSample> encoded;
    encoded.reserve(samples.size());
    for (const auto& input : samples) {
        if (!input.Channels || input.Channels > 255) throw FormatError("Invalid sample channel count");
        if (input.Samples.empty() || input.Samples.size() % input.Channels != 0) {
            throw FormatError("Sample count must be a positive multiple of channel count");
        }
        const std::size_t totalFrames = input.Samples.size() / input.Channels;
        if (totalFrames > 0x3FFFFFFFu) throw FormatError("Sample exceeds FSB5 frame limit");
        EncodedSample item;
        item.Name = input.Name;
        item.Rate = input.Rate;
        item.Channels = input.Channels;
        item.Frames = static_cast<std::uint32_t>(totalFrames);
        item.Repeat = input.Repeat;
        item.Cues = input.Cues;
        item.Peak = input.Peak;
        if (codec == CodecId::Fadpcm) item.Payload = encodeFadpcm(input);
        else if (codec == CodecId::Pcm8) item.Payload = encodeInteger(input, 1);
        else if (codec == CodecId::Pcm24) item.Payload = encodeInteger(input, 3);
        else item.Payload = encodeInteger(input, 4);
        encoded.push_back(std::move(item));
    }
    return writeFsb5(codec, encoded);
}

std::string JoinFsb5(CodecId codec, std::uint32_t dataVersion, std::size_t sampleCount,
                     std::string headers, std::string names, std::string_view data) {
    constexpr std::size_t kHeaderBytes = 60;
    (names.empty() ? headers : names).append((32 - (kHeaderBytes + headers.size() + names.size()) % 32) % 32, '\0');
    if (headers.size() > std::numeric_limits<std::uint32_t>::max()
        || names.size() > std::numeric_limits<std::uint32_t>::max()
        || data.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("FSB5 section exceeds 4 GiB limit");
    }

    if (headers.size() > std::numeric_limits<std::size_t>::max() - kHeaderBytes
        || names.size() > std::numeric_limits<std::size_t>::max() - kHeaderBytes - headers.size()
        || data.size() > std::numeric_limits<std::size_t>::max() - kHeaderBytes - headers.size() - names.size()) {
        throw FormatError("FSB5 total size exceeds memory limit");
    }

    std::string result;
    result.reserve(kHeaderBytes + headers.size() + names.size() + data.size());
    result.append("FSB5", 4);
    appendUnsigned(result, 1, 4); // version
    appendUnsigned(result, sampleCount, 4);
    appendUnsigned(result, headers.size(), 4);
    appendUnsigned(result, names.size(), 4);
    appendUnsigned(result, data.size(), 4);
    appendUnsigned(result, static_cast<std::uint32_t>(codec), 4);
    appendUnsigned(result, dataVersion, 4);
    appendUnsigned(result, 0, 4); // flags
    // The hash covers the sample headers and this header, up to here and zeroed after.
    const auto hash = Binary::Md5(headers + result + std::string(kHeaderBytes - result.size(), '\0'));
    appendUnsigned(result, 0, 8);
    result.append(reinterpret_cast<const char*>(hash.data()), hash.size());
    result.append(headers);
    result.append(names);
    result.append(data);
    return result;
}
}
