#include "OpenFmod/Audio/VorbisSource.hpp"
#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Sound/Decode.hpp"
#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Project/Sources.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "Data/Writer.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::string makeSingleSampleFsb5(std::uint32_t codec, std::uint32_t rateIdx, std::uint32_t chIdx,
                                 std::uint32_t frames, const std::string& rawData,
                                 std::uint32_t dataVersion = 1) {
    std::string padded = rawData;
    if (padded.size() % 32 != 0) padded.append(32 - (padded.size() % 32), '\0');
    std::string bytes = "FSB5";
    TestData::Append(bytes, 1, 4);               // version
    TestData::Append(bytes, 1, 4);               // count
    TestData::Append(bytes, 8, 4);               // headerSize
    TestData::Append(bytes, 0, 4);               // nameSize
    TestData::Append(bytes, padded.size(), 4);   // dataSize
    TestData::Append(bytes, codec, 4);           // codec
    TestData::Append(bytes, dataVersion, 4);     // dataVersion
    TestData::Append(bytes, 0, 4);               // flags
    bytes.append(24, '\0');                      // hash/guid
    const std::uint64_t bits =
        (static_cast<std::uint64_t>(frames) << 34)
        | ((static_cast<std::uint64_t>(chIdx) & 3u) << 5)
        | ((static_cast<std::uint64_t>(rateIdx) & 15u) << 1);
    TestData::Append(bytes, bits, 8);
    bytes.append(padded);
    return bytes;
}

void assertNear(float actual, float expected, float tol, const char* msg) {
    if (!std::isfinite(actual) || std::fabs(actual - expected) > tol) {
        throw std::runtime_error(std::string(msg) + " (actual=" + std::to_string(actual)
            + ", expected=" + std::to_string(expected) + ")");
    }
}

void checkPcmCodecs() {
    // PCM8 (unsigned 8-bit)
    {
        std::string raw;
        raw.push_back(static_cast<char>(0));
        raw.push_back(static_cast<char>(128));
        raw.push_back(static_cast<char>(255));
        const auto fsb = makeSingleSampleFsb5(1, 9, 0, 3, raw, 0);
        const auto bank = OpenFmod::Sound::ReadBank(fsb);
        const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
        if (pcm.size() != 3) throw std::runtime_error("PCM8 decoded length mismatch");
        assertNear(pcm[0], -1.0f, 1e-6f, "PCM8[0]");
        assertNear(pcm[1], 0.0f, 1e-6f, "PCM8[1]");
        assertNear(pcm[2], 127.0f / 128.0f, 1e-6f, "PCM8[2]");
    }

    // PCM16 (stereo)
    {
        std::string raw;
        const std::int16_t vals[4]{-32768, 0, 16384, 32767};
        for (auto v : vals) TestData::Append(raw, static_cast<std::uint16_t>(v), 2);
        const auto fsb = makeSingleSampleFsb5(2, 9, 1, 2, raw, 0);
        const auto bank = OpenFmod::Sound::ReadBank(fsb);
        const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
        if (pcm.size() != 4) throw std::runtime_error("PCM16 decoded length mismatch");
        assertNear(pcm[0], -1.0f, 1e-6f, "PCM16[0]");
        assertNear(pcm[1], 0.0f, 1e-6f, "PCM16[1]");
        assertNear(pcm[2], 0.5f, 1e-6f, "PCM16[2]");
        assertNear(pcm[3], 32767.0f / 32768.0f, 1e-6f, "PCM16[3]");
    }

    // PCM24
    {
        std::string raw;
        const std::int32_t vals[3]{-8388608, 0, 4194304};
        for (auto v : vals) TestData::Append(raw, static_cast<std::uint32_t>(v) & 0xFFFFFFu, 3);
        const auto fsb = makeSingleSampleFsb5(3, 9, 0, 3, raw, 0);
        const auto bank = OpenFmod::Sound::ReadBank(fsb);
        const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
        if (pcm.size() != 3) throw std::runtime_error("PCM24 decoded length mismatch");
        assertNear(pcm[0], -1.0f, 1e-6f, "PCM24[0]");
        assertNear(pcm[1], 0.0f, 1e-6f, "PCM24[1]");
        assertNear(pcm[2], 0.5f, 1e-6f, "PCM24[2]");
    }

    // PCM32
    {
        std::string raw;
        const std::int32_t vals[3]{std::numeric_limits<std::int32_t>::min(), 0, 1073741824};
        for (auto v : vals) TestData::Append(raw, static_cast<std::uint32_t>(v), 4);
        const auto fsb = makeSingleSampleFsb5(4, 9, 0, 3, raw, 0);
        const auto bank = OpenFmod::Sound::ReadBank(fsb);
        const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
        if (pcm.size() != 3) throw std::runtime_error("PCM32 decoded length mismatch");
        assertNear(pcm[0], -1.0f, 1e-6f, "PCM32[0]");
        assertNear(pcm[1], 0.0f, 1e-6f, "PCM32[1]");
        assertNear(pcm[2], 0.5f, 1e-6f, "PCM32[2]");
    }

    // PCMFLOAT + NaN rejection
    {
        std::string raw;
        TestData::AppendFloat(raw, -0.75f);
        TestData::AppendFloat(raw, 0.25f);
        const auto fsb = makeSingleSampleFsb5(5, 9, 0, 2, raw, 1);
        const auto bank = OpenFmod::Sound::ReadBank(fsb);
        const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
        assertNear(pcm[0], -0.75f, 1e-7f, "PCMFLOAT[0]");
        assertNear(pcm[1], 0.25f, 1e-7f, "PCMFLOAT[1]");

        std::string badRaw;
        TestData::AppendFloat(badRaw, std::numeric_limits<float>::quiet_NaN());
        const auto badFsb = makeSingleSampleFsb5(5, 9, 0, 1, badRaw, 1);
        const auto badBank = OpenFmod::Sound::ReadBank(badFsb);
        bool rejected = false;
        try { static_cast<void>(OpenFmod::Sound::DecodeSample(badBank, 0)); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Nonfinite PCMFLOAT accepted");
    }

    // Unsupported codec rejected
    {
        const auto badFsb = makeSingleSampleFsb5(99, 9, 0, 4, std::string(16, '\0'), 1);
        bool rejected = false;
        try { static_cast<void>(OpenFmod::Sound::ReadBank(badFsb)); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Unsupported FSB5 codec accepted");
    }
}

void checkImaAdpcm() {
    // Mono 36-byte block: initial predictor = 1000, stepIndex = 20 (step = 50).
    // The header predictor is the first frame. FMOD decodes 63 nibbles after it and skips the 64th.
    // First byte = 0x84 => low nibble 4 (+diff = 50>>3 + 50 = 6 + 50 = 56 => 1056, idx=20+2=22, step=60),
    // high nibble 8 (-diff = -(60>>3) = -7 => 1049, idx=22-1=21).
    std::string block;
    TestData::Append(block, static_cast<std::uint16_t>(1000), 2);
    block.push_back(static_cast<char>(20));
    block.push_back('\0');
    block.push_back(static_cast<char>(0x84));
    block.append(30, '\0');
    block.push_back(static_cast<char>(0x70)); // the unused last nibble
    TestData::Append(block, static_cast<std::uint16_t>(-2000), 2);
    block.push_back(static_cast<char>(20));
    block.append(33, '\0');
    const auto fsb = makeSingleSampleFsb5(7, 9, 0, 128, block, 0);
    const auto bank = OpenFmod::Sound::ReadBank(fsb);
    const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
    if (pcm.size() != 128) throw std::runtime_error("IMA-ADPCM mono frame count mismatch");
    assertNear(pcm[0], 1000.0f / 32768.0f, 1e-6f, "IMA-ADPCM mono[0]");
    assertNear(pcm[1], 1056.0f / 32768.0f, 1e-6f, "IMA-ADPCM mono[1]");
    assertNear(pcm[2], 1049.0f / 32768.0f, 1e-6f, "IMA-ADPCM mono[2]");
    assertNear(pcm[64], -2000.0f / 32768.0f, 1e-6f, "IMA-ADPCM mono second block");

    // Stereo 72-byte block with saturation check on channel 0 (pred=32760, idx=88, nibble=7 => clamps at 32767)
    // and channel 1 (pred=-32760, idx=88, nibble=15 => clamps at -32768).
    std::string stereo;
    TestData::Append(stereo, static_cast<std::uint16_t>(32760), 2);
    stereo.push_back(static_cast<char>(88));
    stereo.push_back('\0');
    TestData::Append(stereo, static_cast<std::uint16_t>(-32760), 2);
    stereo.push_back(static_cast<char>(88));
    stereo.push_back('\0');
    // First 4-byte chunk for ch0, then 4-byte chunk for ch1, repeated 8 times (64 bytes total).
    for (int round = 0; round < 8; ++round) {
        stereo.push_back(static_cast<char>(round == 0 ? 0x07 : 0x00));
        stereo.append(3, '\0');
        stereo.push_back(static_cast<char>(round == 0 ? 0x0F : 0x00));
        stereo.append(3, '\0');
    }
    const auto stereoFsb = makeSingleSampleFsb5(7, 9, 1, 64, stereo, 0);
    const auto stereoBank = OpenFmod::Sound::ReadBank(stereoFsb);
    const auto stereoPcm = OpenFmod::Sound::DecodeSample(stereoBank, 0);
    if (stereoPcm.size() != 128) throw std::runtime_error("IMA-ADPCM stereo sample count mismatch");
    assertNear(stereoPcm[0], 32760.0f / 32768.0f, 1e-6f, "IMA-ADPCM stereo ch0 header");
    assertNear(stereoPcm[1], -32760.0f / 32768.0f, 1e-6f, "IMA-ADPCM stereo ch1 header");
    assertNear(stereoPcm[2], 32767.0f / 32768.0f, 1e-6f, "IMA-ADPCM stereo ch0 saturate");
    assertNear(stereoPcm[3], -32768.0f / 32768.0f, 1e-6f, "IMA-ADPCM stereo ch1 saturate");

    // Above two channels a block starts with every predictor, then every step index.
    std::string surround;
    for (int ch = 0; ch < 6; ++ch) TestData::Append(surround, static_cast<std::uint16_t>(1000 * (ch + 1)), 2);
    for (int ch = 0; ch < 6; ++ch) TestData::Append(surround, 20, 2);
    for (int ch = 0; ch < 6; ++ch) TestData::Append(surround, 0x0004, 2); // first nibble 4 => +56, as in mono
    surround.append(180, '\0');
    const auto surroundPcm = OpenFmod::Sound::DecodeSample(
        OpenFmod::Sound::ReadBank(makeSingleSampleFsb5(7, 9, 2, 64, surround, 0)), 0);
    if (surroundPcm.size() != 64 * 6) throw std::runtime_error("IMA-ADPCM surround sample count mismatch");
    for (std::size_t ch = 0; ch < 6; ++ch) {
        const auto start = 1000.0f * static_cast<float>(ch + 1);
        assertNear(surroundPcm[ch], start / 32768.0f, 1e-6f, "IMA-ADPCM surround header");
        assertNear(surroundPcm[6 + ch], (start + 56.0f) / 32768.0f, 1e-6f, "IMA-ADPCM surround first nibble");
    }
}

void checkFadpcm() {
    // Deterministic 140-byte mono FADPCM block:
    // Group 0: coefIdx = 1 ({60, 0}), shift = 4. The sum is truncated, not rounded.
    //   nibble = +2: (2 << 28) >> 18 = 2048.
    //   hist1 = 65, hist2 = 0 => (2048 + 65 * 60) >> 6 = 5948 >> 6 = 92 (92.94).
    //   next nibble = -1 (0xF): (-1 << 28) >> 18 = -1024.
    //   hist1 = 92 => (-1024 + 92 * 60) >> 6 = 4496 >> 6 = 70. The other nibbles let it decay to 4.
    // Group 1: coefIdx = 8, which repeats 1, and shift = 13.
    //   nibble = +1: (1 << 28) >> 9 = 524288 => (524288 + 4 * 60) >> 6 = 8195, then 8195 * 60 >> 6 = 7682.
    std::string block;
    TestData::Append(block, 0x00000081u, 4); // coefIdx = 1, 8
    TestData::Append(block, 0x000000D4u, 4); // shift = 4, 13
    TestData::Append(block, static_cast<std::uint16_t>(65), 2); // hist1 = 65
    TestData::Append(block, static_cast<std::uint16_t>(0), 2);  // hist2 = 0
    // Word 0: low nibble = 2, second nibble = 0xF (-1), rest 0.
    TestData::Append(block, 0x000000F2u, 4);
    block.append(12, '\0');
    TestData::Append(block, 0x00000001u, 4);
    block.append(108, '\0');
    const auto fsb = makeSingleSampleFsb5(16, 9, 0, 256, block, 0);
    const auto bank = OpenFmod::Sound::ReadBank(fsb);
    const auto pcm = OpenFmod::Sound::DecodeSample(bank, 0);
    if (pcm.size() != 256) throw std::runtime_error("FADPCM frame count mismatch");
    assertNear(pcm[0], 92.0f / 32768.0f, 1e-6f, "FADPCM[0]");
    assertNear(pcm[1], 70.0f / 32768.0f, 1e-6f, "FADPCM[1]");
    assertNear(pcm[31], 4.0f / 32768.0f, 1e-6f, "FADPCM[31]");
    assertNear(pcm[32], 8195.0f / 32768.0f, 1e-6f, "FADPCM shift 13");
    assertNear(pcm[33], 7682.0f / 32768.0f, 1e-6f, "FADPCM coefficient index 8");
}

void checkFsb5Writers() {
    // PCM16 multi-sample round-trip including non-table rate & channels, loops, cues, peak, names.
    OpenFmod::Sound::Pcm16SampleInput s0;
    s0.Name = "hero_jump";
    s0.Rate = 48000;
    s0.Channels = 1;
    s0.Repeat = OpenFmod::Sound::Loop{2, 6};
    s0.Cues.push_back(OpenFmod::Sound::Cue{1, "impact"});
    s0.Peak = 0.75f;
    s0.Samples = {0, 4096, 8192, 16384, -16384, -8192, -4096, 32767};

    OpenFmod::Sound::Pcm16SampleInput s1;
    s1.Name = "tri_chord";
    s1.Rate = 37800; // non-table rate => triggers Metadata type 2
    s1.Channels = 3; // non-table channels => triggers Metadata type 1
    s1.Samples = {1000, -1000, 2000, 3000, -3000, 4000, 5000, -5000, 6000};

    const auto fsb16 = OpenFmod::Sound::WriteFsb5Pcm16({s0, s1});
    const auto parsed16 = OpenFmod::Sound::ReadBank(fsb16);
    if (parsed16.Codec != static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::Pcm16)
        || parsed16.DataVersion != 0
        || parsed16.Samples.size() != 2) {
        throw std::runtime_error("WriteFsb5Pcm16 header mismatch");
    }
    if (parsed16.Samples[0].Name != "hero_jump" || parsed16.Samples[0].Rate != 48000
        || parsed16.Samples[0].Channels != 1 || parsed16.Samples[0].Frames != 8
        || !parsed16.Samples[0].Repeat || parsed16.Samples[0].Repeat->Begin != 2
        || parsed16.Samples[0].Repeat->End != 6 || parsed16.Samples[0].Cues.size() != 1
        || parsed16.Samples[0].Cues[0].Name != "impact"
        || std::fabs(parsed16.Samples[0].Peak - 0.75f) > 1e-6f) {
        throw std::runtime_error("WriteFsb5Pcm16 sample 0 metadata mismatch");
    }
    if (parsed16.Samples[1].Name != "tri_chord" || parsed16.Samples[1].Rate != 37800
        || parsed16.Samples[1].Channels != 3 || parsed16.Samples[1].Frames != 3) {
        throw std::runtime_error("WriteFsb5Pcm16 sample 1 custom rate/channel metadata mismatch");
    }
    const auto d0 = OpenFmod::Sound::DecodeSample(parsed16, 0);
    for (std::size_t i = 0; i < s0.Samples.size(); ++i) {
        assertNear(d0[i], static_cast<float>(s0.Samples[i]) / 32768.0f, 1e-6f, "WriteFsb5Pcm16[0]");
    }
    const auto d1 = OpenFmod::Sound::DecodeSample(parsed16, 1);
    for (std::size_t i = 0; i < s1.Samples.size(); ++i) {
        assertNear(d1[i], static_cast<float>(s1.Samples[i]) / 32768.0f, 1e-6f, "WriteFsb5Pcm16[1]");
    }

    // Normalized 16-bit input must come back bit for bit.
    OpenFmod::Sound::SampleInput s16;
    for (int value = -32768; value <= 32767; ++value) s16.Samples.push_back(static_cast<float>(value) / 32768.0f);
    if (OpenFmod::Sound::DecodeSample(OpenFmod::Sound::ReadBank(OpenFmod::Sound::WriteFsb5Pcm16({s16})), 0) != s16.Samples) {
        throw std::runtime_error("WriteFsb5Pcm16 changed 16-bit sample values");
    }

    // PCMFLOAT round-trip
    OpenFmod::Sound::SampleInput sf;
    sf.Name = "float_tone";
    sf.Rate = 44100;
    sf.Channels = 2;
    sf.Samples = {0.125f, -0.25f, 0.5f, -0.75f, 0.999f, -0.999f};
    const auto fsbF = OpenFmod::Sound::WriteFsb5Float({sf});
    const auto parsedF = OpenFmod::Sound::ReadBank(fsbF);
    if (parsedF.Codec != static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::PcmFloat)
        || parsedF.DataVersion != 0
        || parsedF.Samples.size() != 1 || parsedF.Samples[0].Name != "float_tone") {
        throw std::runtime_error("WriteFsb5Float header mismatch");
    }
    const auto df = OpenFmod::Sound::DecodeSample(parsedF, 0);
    if (df.size() != sf.Samples.size()) throw std::runtime_error("WriteFsb5Float decoded size mismatch");
    for (std::size_t i = 0; i < sf.Samples.size(); ++i) {
        assertNear(df[i], sf.Samples[i], 1e-7f, "WriteFsb5Float sample");
    }

    // Embedded NUL byte in cue name must be rejected.
    {
        OpenFmod::Sound::Pcm16SampleInput badCue16;
        badCue16.Name = "bad_cue_16";
        badCue16.Rate = 48000;
        badCue16.Channels = 1;
        badCue16.Samples = {0, 1024, -1024, 0};
        badCue16.Cues.push_back(OpenFmod::Sound::Cue{1, std::string("bad\0cue", 7)});
        bool rejected16 = false;
        try { static_cast<void>(OpenFmod::Sound::WriteFsb5Pcm16({badCue16})); }
        catch (const OpenFmod::FormatError&) { rejected16 = true; }
        if (!rejected16) throw std::runtime_error("WriteFsb5Pcm16 accepted embedded NUL in cue name");

        OpenFmod::Sound::SampleInput badCueFloat;
        badCueFloat.Name = "bad_cue_f";
        badCueFloat.Rate = 48000;
        badCueFloat.Channels = 1;
        badCueFloat.Samples = {0.0f, 0.25f, -0.25f, 0.0f};
        badCueFloat.Cues.push_back(OpenFmod::Sound::Cue{1, std::string("a\0b", 3)});
        bool rejectedFloat = false;
        try { static_cast<void>(OpenFmod::Sound::WriteFsb5Float({badCueFloat})); }
        catch (const OpenFmod::FormatError&) { rejectedFloat = true; }
        if (!rejectedFloat) throw std::runtime_error("WriteFsb5Float accepted embedded NUL in cue name");
    }
}

std::string buildSyntheticFevBank(const std::string& fsb0, const std::string& fsb1,
                                  const OpenFmod::Bank::Guid& bankId,
                                  const OpenFmod::Bank::Guid& wave0Id,
                                  const OpenFmod::Bank::Guid& wave1Id) {
    // Build FMT chunk (version 140).
    std::string fmtData;
    TestData::Append(fmtData, 140, 4);
    const std::string fmtChunk = TestData::Chunk("FMT ", fmtData);

    // Build BNKI chunk.
    std::string bnkiData(reinterpret_cast<const char*>(bankId.data()), bankId.size());
    const std::string bnkiChunk = TestData::Chunk("BNKI", bnkiData);

    // Build empty STDT chunk.
    const std::string stdtChunk = TestData::Chunk("STDT", "");

    // Build WAVS list with 2 WAV entries: wave0 -> (bank 0, sample 0, mode Compressed),
    // wave1 -> (bank 1, sample 0, mode Decoded).
    auto makeWav = [](const OpenFmod::Bank::Guid& id, std::uint32_t bankIdx, std::uint32_t sampleIdx, std::uint32_t mode) {
        std::string body(reinterpret_cast<const char*>(id.data()), id.size());
        TestData::Append(body, 12, 2);
        TestData::Append(body, bankIdx, 4);
        TestData::Append(body, sampleIdx, 4);
        TestData::Append(body, mode, 4);
        return TestData::Chunk("WAV ", body);
    };
    std::string lcnt;
    TestData::Append(lcnt, 2, 4);
    const std::string wavsChunk = TestData::Chunk("LIST", "WAVS" + TestData::Chunk("LCNT", lcnt)
        + makeWav(wave0Id, 0, 0, 0) + makeWav(wave1Id, 1, 0, 1));

    // Precompute SNDH chunk size (fixed-size 2 entries x 8 bytes: 2B header + 2B size + 16B = 20 bytes).
    auto makeSndh = [](std::uint32_t off0, std::uint32_t sz0, std::uint32_t off1, std::uint32_t sz1) {
        std::string data;
        TestData::Append(data, (2u << 1) | 1u, 2); // compact header: count=2, fixedSize=1
        TestData::Append(data, 8u, 2);             // element size = 8
        TestData::Append(data, off0, 4);
        TestData::Append(data, sz0, 4);
        TestData::Append(data, off1, 4);
        TestData::Append(data, sz1, 4);
        return TestData::Chunk("SNDH", data);
    };

    const std::string dummySndh = makeSndh(0, 0, 0, 0);
    const std::string dummyProj = TestData::Chunk("LIST", "PROJ" + bnkiChunk + stdtChunk + dummySndh + wavsChunk);
    // Offset of SND payload = 12 (RIFF+size+FEV ) + fmtChunk.size() + dummyProj.size() + 8 ("SND " + size).
    const std::uint32_t sndPayloadOffset = static_cast<std::uint32_t>(12 + fmtChunk.size() + dummyProj.size() + 8);

    std::string sndPayload;
    const std::uint32_t off0 = sndPayloadOffset;
    sndPayload.append(fsb0);
    if (sndPayload.size() % 32 != 0) sndPayload.append(32 - (sndPayload.size() % 32), '\0');
    const std::uint32_t off1 = static_cast<std::uint32_t>(sndPayloadOffset + sndPayload.size());
    sndPayload.append(fsb1);

    const std::string realSndh = makeSndh(off0, static_cast<std::uint32_t>(fsb0.size()),
                                          off1, static_cast<std::uint32_t>(fsb1.size()));
    const std::string realProj = TestData::Chunk("LIST", "PROJ" + bnkiChunk + stdtChunk + realSndh + wavsChunk);
    const std::string sndChunk = TestData::Chunk("SND ", sndPayload);

    const std::string body = "FEV " + fmtChunk + realProj + sndChunk;
    std::string bank = "RIFF";
    TestData::Append(bank, body.size(), 4);
    bank.append(body);
    return bank;
}

void checkPatchBankAndStudioPlayback() {
    const OpenFmod::Bank::Guid bankId{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const OpenFmod::Bank::Guid wave0Id{0x11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const OpenFmod::Bank::Guid wave1Id{0x22, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};

    OpenFmod::Sound::Pcm16SampleInput orig0;
    orig0.Name = "orig0";
    orig0.Rate = 48000;
    orig0.Channels = 1;
    orig0.Samples = {100, 200, 300, 400};

    OpenFmod::Sound::Pcm16SampleInput orig1;
    orig1.Name = "orig1";
    orig1.Rate = 48000;
    orig1.Channels = 1;
    orig1.Samples = {-500, -600, -700, -800};

    const auto fsb0 = OpenFmod::Sound::WriteFsb5Pcm16({orig0});
    const auto fsb1 = OpenFmod::Sound::WriteFsb5Pcm16({orig1});
    const auto origBank = buildSyntheticFevBank(fsb0, fsb1, bankId, wave0Id, wave1Id);

    // Patch sub-bank 0 with a MUCH LARGER PCM16 FSB5 (tests expansion + SNDH shift of sub-bank 1).
    OpenFmod::Sound::Pcm16SampleInput big0;
    big0.Name = "patched_big_0";
    big0.Rate = 48000;
    big0.Channels = 2;
    big0.Samples.resize(1024 * 2);
    for (std::size_t i = 0; i < big0.Samples.size(); ++i) {
        big0.Samples[i] = static_cast<std::int16_t>((static_cast<int>(i % 64) - 32) * 512);
    }
    const auto replacement0 = OpenFmod::Sound::WriteFsb5Pcm16({big0});
    const auto patched1 = OpenFmod::Bank::PatchBankSnd(origBank, 0, replacement0);

    // Patch sub-bank 1 with a PCMFLOAT FSB5 (tests second patch + codec change).
    OpenFmod::Sound::SampleInput float1;
    float1.Name = "patched_float_1";
    float1.Rate = 48000;
    float1.Channels = 1;
    float1.Samples = {0.25f, -0.5f, 0.75f};
    const auto replacement1 = OpenFmod::Sound::WriteFsb5Float({float1});
    const auto patched2 = OpenFmod::Bank::PatchBankSnd(patched1, 1, replacement1);

    // Verify container + sources + full Studio::Library + SourceLibrary playback!
    const auto container = OpenFmod::Bank::ReadContainer(patched2);
    const auto sources = OpenFmod::Bank::ReadSources(patched2, container);
    if (sources.Banks.size() != 2) throw std::runtime_error("Patched bank lost sub-banks");
    if (sources.Banks[0].Samples[0].Name != "patched_big_0" || sources.Banks[0].Samples[0].Frames != 1024) {
        throw std::runtime_error("Patched sub-bank 0 metadata mismatch");
    }
    if (sources.Banks[1].Samples[0].Name != "patched_float_1" || sources.Banks[1].Samples[0].Frames != 3) {
        throw std::runtime_error("Patched sub-bank 1 metadata mismatch");
    }

    OpenFmod::Studio::Library library;
    library.Load(patched2);
    OpenFmod::Studio::SourceLibrary sourceLib(library);
    sourceLib.Prepare(wave0Id);
    sourceLib.Prepare(wave1Id);

    auto src0 = sourceLib.Create(wave0Id);
    if (src0->GetFormat().Frames != 1024 || src0->GetFormat().Channels != 2) {
        throw std::runtime_error("Patched Studio source 0 format mismatch");
    }
    std::vector<float> buf0(1024 * 2);
    if (src0->Read(buf0.data(), 1024) != 1024) throw std::runtime_error("Patched Studio source 0 short read");
    assertNear(buf0[0], static_cast<float>(big0.Samples[0]) / 32768.0f, 1e-6f, "Patched Studio source 0[0]");
    assertNear(buf0[2047], static_cast<float>(big0.Samples[2047]) / 32768.0f, 1e-6f, "Patched Studio source 0[end]");

    auto src1 = sourceLib.Create(wave1Id);
    std::vector<float> buf1(3);
    if (src1->Read(buf1.data(), 3) != 3) throw std::runtime_error("Patched Studio source 1 short read");
    assertNear(buf1[0], 0.25f, 1e-7f, "Patched Studio source 1[0]");
    assertNear(buf1[1], -0.5f, 1e-7f, "Patched Studio source 1[1]");
    assertNear(buf1[2], 0.75f, 1e-7f, "Patched Studio source 1[2]");

    // Out-of-range bank index must throw FormatError.
    bool rejected = false;
    try { static_cast<void>(OpenFmod::Bank::PatchBankSnd(patched2, 2, replacement1)); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Out-of-range PatchBankSnd index accepted");

    // InspectBank checks (both raw FSB5 and patched FEV bank).
    const auto fsbJson = OpenFmod::Bank::InspectBank(replacement0);
    if (fsbJson.find("\"format\":\"fsb5\"") == std::string::npos
        || fsbJson.find("\"codec_name\":\"pcm16\"") == std::string::npos
        || fsbJson.find("\"name\":\"patched_big_0\"") == std::string::npos) {
        throw std::runtime_error("InspectBank FSB5 JSON missing expected fields: " + fsbJson);
    }
    const auto bankJson = OpenFmod::Bank::InspectBank(patched2);
    if (bankJson.find("\"format\":\"fev_bank\"") == std::string::npos
        || bankJson.find("\"version\":140") == std::string::npos
        || bankJson.find("\"patched_big_0\"") == std::string::npos
        || bankJson.find("\"patched_float_1\"") == std::string::npos
        || bankJson.find("\"codec_name\":\"pcmfloat\"") == std::string::npos
        || bankJson.find("\"{04030201-0605-0807-090a-0b0c0d0e0f10}\"") == std::string::npos) {
        throw std::runtime_error("InspectBank FEV JSON missing expected fields: " + bankJson);
    }
}

void checkVorbisFsb5WriterAndSeek() {
    // 100000 frames @ 48kHz mono + 12000 frames @ 44.1kHz stereo => exercises Type-11 setup CRC32 + seek tables!
    OpenFmod::Sound::SampleInput mono;
    mono.Name = "vorbis_mono_sine";
    mono.Rate = 48000;
    mono.Channels = 1;
    mono.Repeat = OpenFmod::Sound::Loop{1024, 15000};
    mono.Cues.push_back(OpenFmod::Sound::Cue{4096, "mid"});
    mono.Peak = 0.5f;
    mono.Samples.resize(100000);
    for (std::size_t i = 0; i < mono.Samples.size(); ++i) {
        mono.Samples[i] = 0.35f * std::sin(static_cast<float>(i) * 0.057595865f);
    }

    OpenFmod::Sound::SampleInput stereo;
    stereo.Name = "vorbis_stereo_chord";
    stereo.Rate = 44100;
    stereo.Channels = 2;
    stereo.Samples.resize(12000 * 2);
    for (std::size_t f = 0; f < 12000; ++f) {
        stereo.Samples[f * 2 + 0] = 0.3f * std::sin(static_cast<float>(f) * 0.0626f);
        stereo.Samples[f * 2 + 1] = 0.3f * std::sin(static_cast<float>(f) * 0.0940f);
    }

    const auto fsb = OpenFmod::Sound::WriteFsb5Vorbis({mono, stereo}, 30);
    const auto bank = OpenFmod::Sound::ReadBank(fsb);
    if (bank.Codec != static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::Vorbis)
        || bank.DataVersion != 1 || bank.Samples.size() != 2) {
        throw std::runtime_error("WriteFsb5Vorbis header mismatch");
    }
    // One seek point per full second, at the last packet that ends by then.
    if (!bank.Samples[0].VorbisSetup || bank.Samples[0].SeekPoints.size() != 2
        || bank.Samples[0].SeekPoints[1].Frame > 96000 || bank.Samples[0].SeekPoints[1].Frame < 96000 - 1024
        || !bank.Samples[1].SeekPoints.empty()
        || bank.Samples[0].Name != "vorbis_mono_sine"
        || !bank.Samples[0].Repeat || bank.Samples[0].Repeat->Begin != 1024
        || bank.Samples[0].Cues.size() != 1 || bank.Samples[0].Cues[0].Name != "mid") {
        throw std::runtime_error("WriteFsb5Vorbis sample 0 metadata/seek table mismatch");
    }

    auto registry = std::make_shared<OpenFmod::Sound::Vorbis::SetupRegistry>();
    const auto decoded0 = OpenFmod::Sound::DecodeSample(bank, 0, registry.get());
    if (decoded0.size() != mono.Samples.size()) throw std::runtime_error("Vorbis mono decoded size mismatch");
    double err0 = 0.0;
    for (std::size_t i = 0; i < decoded0.size(); ++i) {
        const double d = decoded0[i] - mono.Samples[i];
        err0 += d * d;
    }
    if (std::sqrt(err0 / decoded0.size()) > 0.015) {
        throw std::runtime_error("WriteFsb5Vorbis mono RMS error too high");
    }

    // Verify VorbisSource::Seek using our generated Type-11 seek table matches linear decode!
    auto sampleCopy = std::make_shared<OpenFmod::Sound::Sample>(bank.Samples[0]);
    OpenFmod::Audio::VorbisSource src(sampleCopy, registry);
    const std::uint64_t seekTarget = 60000;
    src.Seek(seekTarget);
    std::vector<float> tail(512);
    if (src.Read(tail.data(), 512) != 512) throw std::runtime_error("VorbisSource seek read failed");
    for (std::size_t i = 0; i < 512; ++i) {
        assertNear(tail[i], decoded0[seekTarget + i], 1e-4f, "VorbisSource seek sample mismatch");
    }

    const auto decoded1 = OpenFmod::Sound::DecodeSample(bank, 1, registry.get());
    if (decoded1.size() != stereo.Samples.size()) throw std::runtime_error("Vorbis stereo decoded size mismatch");
    double err1 = 0.0;
    for (std::size_t i = 0; i < decoded1.size(); ++i) {
        const double d = decoded1[i] - stereo.Samples[i];
        err1 += d * d;
    }
    if (std::sqrt(err1 / decoded1.size()) > 0.02) {
        throw std::runtime_error("WriteFsb5Vorbis stereo RMS error too high");
    }

    // Patch a synthetic FEV bank with this Vorbis FSB5 and play via Studio::SourceLibrary!
    const OpenFmod::Bank::Guid bankId{0x50, 0x51, 0x52, 0x53, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const OpenFmod::Bank::Guid wave0Id{0x31, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const OpenFmod::Bank::Guid wave1Id{0x32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    OpenFmod::Sound::Pcm16SampleInput stub;
    stub.Name = "stub";
    stub.Rate = 48000;
    stub.Channels = 1;
    stub.Samples = {0, 0, 0, 0};
    const auto stubFsb = OpenFmod::Sound::WriteFsb5Pcm16({stub});
    const auto baseBank = buildSyntheticFevBank(stubFsb, stubFsb, bankId, wave0Id, wave1Id);
    const auto patched = OpenFmod::Bank::PatchBankSnd(baseBank, 0, fsb);

    OpenFmod::Studio::Library library;
    library.Load(patched);
    OpenFmod::Studio::SourceLibrary sourceLib(library);
    sourceLib.Prepare(wave0Id);
    auto stream = sourceLib.Create(wave0Id);
    std::vector<float> streamed(1024);
    if (stream->Read(streamed.data(), 1024) != 1024) throw std::runtime_error("Patched Vorbis Studio read failed");
    for (std::size_t i = 0; i < 1024; ++i) {
        assertNear(streamed[i], decoded0[i], 1e-5f, "Patched Vorbis Studio playback mismatch");
    }
}

void checkStringsBankPacker() {
    // GUID format/parse round-trip.
    const OpenFmod::Bank::Guid sampleId{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                        0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10};
    const auto formatted = OpenFmod::Bank::FormatGuid(sampleId);
    if (formatted != "{04030201-0605-0807-090a-0b0c0d0e0f10}") {
        throw std::runtime_error("FormatGuid mismatch: " + formatted);
    }
    if (OpenFmod::Bank::ParseGuid(formatted) != sampleId
        || OpenFmod::Bank::ParseGuid("04030201-0605-0807-090a-0b0c0d0e0f10") != sampleId) {
        throw std::runtime_error("ParseGuid round-trip mismatch");
    }
    {
        // A misplaced dash in the last group must not shift the read past the end of the view.
        const std::string text = "04030201-0605-0807-090a-0b-0c0d0e0f100";
        bool rejected = false;
        try { static_cast<void>(OpenFmod::Bank::ParseGuid(std::string_view(text).substr(0, 36))); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("ParseGuid read past the end of its text");
    }

    // Empty catalog round-trip.
    {
        const auto emptyBank = OpenFmod::Bank::WriteStringsBank({});
        const auto container = OpenFmod::Bank::ReadContainer(emptyBank);
        const auto decoded = OpenFmod::Bank::ReadCatalog(container.Require("LIST", "PROJ").Require("STDT").Data(emptyBank));
        if (!decoded.empty()) throw std::runtime_error("Empty strings bank decoded non-empty");
    }

    // Complex Radix Trie: strict prefix paths ("bus:/", "bus:/sfx", "bus:/sfx/weapons"),
    // shared segments, events, snapshots, VCAs, plus 300 extra entries.
    std::vector<OpenFmod::Bank::CatalogEntry> entries;
    auto addEntry = [&](std::uint32_t seq, std::string path) {
        OpenFmod::Bank::Guid id{};
        id[0] = static_cast<std::uint8_t>(seq & 0xFFu);
        id[1] = static_cast<std::uint8_t>((seq >> 8) & 0xFFu);
        id[2] = static_cast<std::uint8_t>((seq >> 16) & 0xFFu);
        id[15] = 0xABu;
        entries.push_back(OpenFmod::Bank::CatalogEntry{id, std::move(path)});
    };
    addEntry(1, "bus:/");
    addEntry(2, "bus:/sfx");
    addEntry(3, "bus:/sfx/weapons");
    addEntry(4, "bus:/music");
    addEntry(5, "event:/SFX/Player/Jump");
    addEntry(6, "event:/SFX/Player/JumpLand");
    addEntry(7, "event:/SFX/Player/Attack");
    addEntry(8, "snapshot:/PauseMenu");
    addEntry(9, "vca:/Master");
    addEntry(10, "parameter:/Health");
    for (std::uint32_t i = 0; i < 300; ++i) {
        addEntry(100 + i, "event:/Generated/Group" + std::to_string(i / 15) + "/Cue_" + std::to_string(i));
    }

    const auto stringsBank = OpenFmod::Bank::WriteStringsBank(entries, sampleId, 140);
    const auto container = OpenFmod::Bank::ReadContainer(stringsBank);
    const auto decoded = OpenFmod::Bank::ReadCatalog(container.Require("LIST", "PROJ").Require("STDT").Data(stringsBank));
    if (decoded.size() != entries.size()) throw std::runtime_error("Strings bank entry count mismatch");
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (decoded[i].Id != entries[i].Id || decoded[i].Path != entries[i].Path) {
            throw std::runtime_error("Strings bank entry mismatch at index " + std::to_string(i));
        }
    }

    // Verify full Studio::Library load + path lookup!
    OpenFmod::Studio::Library library;
    const auto loadedId = library.Load(stringsBank);
    if (loadedId != sampleId) throw std::runtime_error("Loaded strings bank GUID mismatch");
    if (library.FindId("bus:/") != entries[0].Id
        || library.FindId("bus:/sfx/weapons") != entries[2].Id
        || library.FindId("event:/SFX/Player/JumpLand") != entries[5].Id
        || library.GetPath(entries[8].Id) != "vca:/Master") {
        throw std::runtime_error("Studio::Library strings lookup mismatch");
    }

    // Duplicate path rejected.
    bool dupRejected = false;
    try {
        static_cast<void>(OpenFmod::Bank::WriteCatalog({entries[0], entries[0]}));
    } catch (const OpenFmod::FormatError&) {
        dupRejected = true;
    }
    if (!dupRejected) throw std::runtime_error("Duplicate catalog path accepted");

    // Invalid WriteStringsBank format versions must be rejected; boundary valid versions accepted.
    for (const std::uint32_t badVersion : {0u, 133u, 144u, 999u}) {
        bool versionRejected = false;
        try {
            static_cast<void>(OpenFmod::Bank::WriteStringsBank({entries[0]}, sampleId, badVersion));
        } catch (const OpenFmod::FormatError&) {
            versionRejected = true;
        }
        if (!versionRejected) {
            throw std::runtime_error("WriteStringsBank accepted unsupported version " + std::to_string(badVersion));
        }
    }
    for (const std::uint32_t goodVersion : {134u, 135u, 136u, 139u, 143u}) {
        const auto verBank = OpenFmod::Bank::WriteStringsBank({entries[0]}, sampleId, goodVersion);
        const auto verProj = OpenFmod::Studio::ReadProject(verBank);
        if (verProj.Version != goodVersion || verProj.Catalog.size() != 1
            || verProj.Catalog[0].Path != entries[0].Path) {
            throw std::runtime_error("WriteStringsBank valid version round-trip failed for " + std::to_string(goodVersion));
        }
    }

    // Iterative deep Radix Trie chain: 3000 nested strict prefixes must pack, unpack, and destroy without stack overflow.
    {
        constexpr std::uint32_t kDeepCount = 3000;
        std::vector<OpenFmod::Bank::CatalogEntry> deepEntries;
        deepEntries.reserve(kDeepCount);
        std::string prefix = "event:/";
        prefix.reserve(7 + kDeepCount);
        for (std::uint32_t i = 1; i <= kDeepCount; ++i) {
            prefix.push_back('a');
            OpenFmod::Bank::Guid id{};
            id[0] = static_cast<std::uint8_t>(i & 0xFFu);
            id[1] = static_cast<std::uint8_t>((i >> 8) & 0xFFu);
            id[14] = 0xDEu;
            id[15] = 0xADu;
            deepEntries.push_back(OpenFmod::Bank::CatalogEntry{id, prefix});
        }
        const auto deepBank = OpenFmod::Bank::WriteStringsBank(deepEntries, {}, 143);
        const auto deepContainer = OpenFmod::Bank::ReadContainer(deepBank);
        const auto deepDecoded = OpenFmod::Bank::ReadCatalog(
            deepContainer.Require("LIST", "PROJ").Require("STDT").Data(deepBank));
        if (deepDecoded.size() != deepEntries.size()) {
            throw std::runtime_error("Deep trie strings bank entry count mismatch");
        }
        for (std::size_t i = 0; i < deepEntries.size(); ++i) {
            if (deepDecoded[i].Id != deepEntries[i].Id || deepDecoded[i].Path != deepEntries[i].Path) {
                throw std::runtime_error("Deep trie strings bank mismatch at index " + std::to_string(i));
            }
        }
    }
}

void checkSimpleBankBuilderAndRender() {
    auto makeTone = [](const std::string& name, float freqHz, std::size_t frames, std::uint32_t channels) {
        OpenFmod::Sound::SampleInput s;
        s.Name = name;
        s.Rate = 48000;
        s.Channels = channels;
        s.Samples.resize(frames * channels);
        for (std::size_t f = 0; f < frames; ++f) {
            const float val = 0.4f * std::sin(2.0f * 3.14159265f * freqHz * static_cast<float>(f) / 48000.0f);
            for (std::uint32_t c = 0; c < channels; ++c) s.Samples[f * channels + c] = val;
        }
        return s;
    };

    OpenFmod::Bank::SimpleEventSpec singleEv;
    singleEv.Path = "event:/SFX/Laser";
    singleEv.Samples.push_back(makeTone("laser_01", 440.0f, 4800, 1));
    singleEv.Looped = false;

    OpenFmod::Bank::SimpleEventSpec multiEv;
    multiEv.Path = "event:/SFX/Footstep";
    multiEv.Samples.push_back(makeTone("step_a", 220.0f, 4800, 2));
    multiEv.Samples.push_back(makeTone("step_b", 330.0f, 4800, 2));
    multiEv.Looped = true;

    for (const auto codec : {OpenFmod::Sound::CodecId::Vorbis, OpenFmod::Sound::CodecId::Pcm16}) {
        OpenFmod::Bank::SimpleBankOptions opts;
        opts.Codec = codec;
        opts.VorbisQuality = 30;
        opts.Version = 143;

        const std::string bankBytes = OpenFmod::Bank::WriteSimpleBank({singleEv, multiEv}, opts);

        // Verify InspectBank sees FEV 143, 2 events, catalog, and expected codec.
        const std::string json = OpenFmod::Bank::InspectBank(bankBytes);
        if (json.find("\"version\":143") == std::string::npos
            || json.find("\"event:/SFX/Laser\"") == std::string::npos
            || json.find("\"event:/SFX/Footstep\"") == std::string::npos
            || json.find(OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(codec))) == std::string::npos) {
            throw std::runtime_error("WriteSimpleBank InspectBank JSON mismatch");
        }

        // Load into Studio::System and render both single & multi-playlist events!
        OpenFmod::Studio::System system(48000, 42);
        system.SetMixBlock(0);
        const auto bankId = system.LoadBank(bankBytes);
        const auto publicEvents = system.GetEvents(bankId);
        if (publicEvents.size() != 2) throw std::runtime_error("WriteSimpleBank public event count mismatch");

        for (const char* path : {"event:/SFX/Laser", "event:/SFX/Footstep"}) {
            const auto evId = system.FindId(path);
            auto inst = system.CreateInstance(evId);
            inst->Start();
            std::vector<float> stereo(4800 * 2, 0.0f);
            system.Render(stereo.data(), 4800);
            double energy = 0.0;
            for (float v : stereo) energy += static_cast<double>(v) * static_cast<double>(v);
            if (energy < 1.0) {
                throw std::runtime_error(std::string("WriteSimpleBank rendered silent audio for ") + path);
            }
            inst->Stop(true);
        }

        // Verify looped multi-instrument keeps playing well past one sample duration (4800 frames).
        {
            const auto evId = system.FindId("event:/SFX/Footstep");
            auto inst = system.CreateInstance(evId);
            inst->Start();
            std::vector<float> block(4800 * 2, 0.0f);
            system.Render(block.data(), 4800);
            system.Render(block.data(), 4800);
            double tailEnergy = 0.0;
            for (float v : block) tailEnergy += static_cast<double>(v) * static_cast<double>(v);
            if (tailEnergy < 1.0 || !inst->IsPlaying()) {
                throw std::runtime_error("WriteSimpleBank looped event stopped prematurely");
            }
            inst->Stop(true);
        }
    }

    // Multi-bank WriteSimpleBank loading with shared MasterBusId.
    {
        const OpenFmod::Bank::Guid sharedMasterBus{
            0xA1, 0xA2, 0xA3, 0xA4, 0xB1, 0xB2, 0xC1, 0xC2,
            0xD1, 0xD2, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6
        };

        OpenFmod::Bank::SimpleEventSpec evA;
        evA.Path = "event:/SharedBus/BankA";
        evA.Samples.push_back(makeTone("tone_a", 440.0f, 4800, 1));

        OpenFmod::Bank::SimpleEventSpec evB;
        evB.Path = "event:/SharedBus/BankB";
        evB.Samples.push_back(makeTone("tone_b", 660.0f, 4800, 1));

        OpenFmod::Bank::SimpleBankOptions optsA;
        optsA.Codec = OpenFmod::Sound::CodecId::Pcm16;
        optsA.MasterBusId = sharedMasterBus;
        optsA.IncludeMasterBusPath = true;

        OpenFmod::Bank::SimpleBankOptions optsB;
        optsB.Codec = OpenFmod::Sound::CodecId::Pcm16;
        optsB.MasterBusId = sharedMasterBus;
        optsB.IncludeMasterBusPath = true;

        const auto bankA = OpenFmod::Bank::WriteSimpleBank({evA}, optsA);
        const auto bankB = OpenFmod::Bank::WriteSimpleBank({evB}, optsB);

        OpenFmod::Studio::System system(48000, 7);
        system.SetMixBlock(0);
        static_cast<void>(system.LoadBank(bankA));
        static_cast<void>(system.LoadBank(bankB));
        if (system.FindId("bus:/") != sharedMasterBus) {
            throw std::runtime_error("Shared MasterBusId catalog lookup mismatch");
        }

        for (const char* path : {"event:/SharedBus/BankA", "event:/SharedBus/BankB"}) {
            auto inst = system.CreateInstance(system.FindId(path));
            inst->Start();
            std::vector<float> stereo(4800 * 2, 0.0f);
            system.Render(stereo.data(), 4800);
            double energy = 0.0;
            for (float v : stereo) energy += static_cast<double>(v) * static_cast<double>(v);
            if (energy < 1.0) {
                throw std::runtime_error(std::string("Shared MasterBusId bank silent for ") + path);
            }
            inst->Stop(true);
        }

        // All-zero MasterBusId must be rejected.
        OpenFmod::Bank::SimpleBankOptions badOpts;
        badOpts.Codec = OpenFmod::Sound::CodecId::Pcm16;
        badOpts.MasterBusId = OpenFmod::Bank::Guid{};
        bool zeroRejected = false;
        try { static_cast<void>(OpenFmod::Bank::WriteSimpleBank({evA}, badOpts)); }
        catch (const OpenFmod::FormatError&) { zeroRejected = true; }
        if (!zeroRejected) throw std::runtime_error("WriteSimpleBank accepted all-zero MasterBusId");
    }

    // Multi-bank WriteSimpleBank loading with IncludeMasterBusPath = false alongside a primary bank.
    {
        OpenFmod::Bank::SimpleEventSpec evMain;
        evMain.Path = "event:/Multi/Primary";
        evMain.Samples.push_back(makeTone("primary_tone", 330.0f, 4800, 1));

        OpenFmod::Bank::SimpleEventSpec evAddon;
        evAddon.Path = "event:/Multi/Addon";
        evAddon.Samples.push_back(makeTone("addon_tone", 550.0f, 4800, 1));

        OpenFmod::Bank::SimpleBankOptions optsMain;
        optsMain.Codec = OpenFmod::Sound::CodecId::Pcm16;
        optsMain.IncludeMasterBusPath = true;

        OpenFmod::Bank::SimpleBankOptions optsAddon;
        optsAddon.Codec = OpenFmod::Sound::CodecId::Pcm16;
        optsAddon.IncludeMasterBusPath = false;

        const auto bankMain = OpenFmod::Bank::WriteSimpleBank({evMain}, optsMain);
        const auto bankAddon = OpenFmod::Bank::WriteSimpleBank({evAddon}, optsAddon);

        const auto addonProj = OpenFmod::Studio::ReadProject(bankAddon);
        for (const auto& entry : addonProj.Catalog) {
            if (entry.Path == "bus:/") {
                throw std::runtime_error("IncludeMasterBusPath = false still emitted bus:/ catalog entry");
            }
        }

        OpenFmod::Studio::System system(48000, 11);
        system.SetMixBlock(0);
        static_cast<void>(system.LoadBank(bankMain));
        static_cast<void>(system.LoadBank(bankAddon));

        for (const char* path : {"event:/Multi/Primary", "event:/Multi/Addon"}) {
            auto inst = system.CreateInstance(system.FindId(path));
            inst->Start();
            std::vector<float> stereo(4800 * 2, 0.0f);
            system.Render(stereo.data(), 4800);
            double energy = 0.0;
            for (float v : stereo) energy += static_cast<double>(v) * static_cast<double>(v);
            if (energy < 1.0) {
                throw std::runtime_error(std::string("IncludeMasterBusPath=false multi-bank silent for ") + path);
            }
            inst->Stop(true);
        }
    }
}
}

void CheckBankTools() {
    checkPcmCodecs();
    checkImaAdpcm();
    checkFadpcm();
    checkFsb5Writers();
    checkPatchBankAndStudioPlayback();
    checkVorbisFsb5WriterAndSeek();
    checkStringsBankPacker();
    checkSimpleBankBuilderAndRender();
}
