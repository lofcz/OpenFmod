#include "OpenFmod/Sound/Vorbis/Decoder.hpp"
#include "OpenFmod/Sound/Vorbis/LowRate.hpp"
#include "OpenFmod/Sound/Vorbis/State.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include <array>
#include <vorbis/vorbisenc.h>
#include <chrono>
#include <cmath>
#include <future>
#include <stdexcept>
#include <vector>
namespace {
class HeaderCache final : public OpenFmod::Sound::Vorbis::ISetupCache {
public:
    std::shared_ptr<const OpenFmod::Sound::Vorbis::Headers> Value;
    unsigned Reads = 0;
    unsigned Writes = 0;
    std::shared_ptr<const OpenFmod::Sound::Vorbis::Headers> Read(std::uint32_t, std::uint32_t, std::uint32_t) override { ++Reads; return Value; }
    void Write(std::uint32_t, std::uint32_t, std::uint32_t, const OpenFmod::Sound::Vorbis::Headers& headers) override {
        ++Writes;
        Value = std::make_shared<OpenFmod::Sound::Vorbis::Headers>(headers);
    }
};
void checkSignal(int channels, float quality) {
    using namespace OpenFmod;
    Sound::Vorbis::State encoder;
    if (vorbis_encode_init_vbr(&encoder.Info, channels, 48000, quality)) throw std::runtime_error("Cannot encode test signal");
    if (vorbis_analysis_init(&encoder.Dsp, &encoder.Info) || vorbis_block_init(&encoder.Dsp, &encoder.Block)) {
        throw std::runtime_error("Cannot initialize test encoder");
    }
    ogg_packet identification{}, comment{}, setup{};
    if (vorbis_analysis_headerout(&encoder.Dsp, &encoder.Comment, &identification, &comment, &setup)) {
        throw std::runtime_error("Cannot generate test headers");
    }
    Sound::Sample sample;
    sample.Rate = 48000;
    sample.Channels = static_cast<std::uint32_t>(channels);
    sample.Frames = 4800;
    sample.VorbisSetup = Binary::Crc32({reinterpret_cast<char*>(setup.packet), static_cast<std::size_t>(setup.bytes)});
    auto pcm = vorbis_analysis_buffer(&encoder.Dsp, static_cast<int>(sample.Frames));
    if (!pcm) throw std::runtime_error("Cannot allocate test signal");
    const auto signal = [](std::size_t frame, int channel) {
        return 0.25f * std::sin(static_cast<float>(frame) * (0.057595865f + channel * 0.012f));
    };
    for (int channel = 0; channel < channels; ++channel) {
        for (std::size_t frame = 0; frame < sample.Frames; ++frame) pcm[channel][frame] = signal(frame, channel);
    }
    if (vorbis_analysis_wrote(&encoder.Dsp, static_cast<int>(sample.Frames)) || vorbis_analysis_wrote(&encoder.Dsp, 0)) {
        throw std::runtime_error("Cannot finalize test signal");
    }
    std::string bytes;
    while (vorbis_analysis_blockout(&encoder.Dsp, &encoder.Block) == 1) {
        if (vorbis_analysis(&encoder.Block, nullptr) || vorbis_bitrate_addblock(&encoder.Block)) {
            throw std::runtime_error("Cannot encode test block");
        }
        ogg_packet packet{};
        while (vorbis_bitrate_flushpacket(&encoder.Dsp, &packet)) {
            if (packet.bytes > 65535) throw std::runtime_error("Test packet too large");
            bytes.push_back(static_cast<char>(packet.bytes & 255));
            bytes.push_back(static_cast<char>((packet.bytes >> 8) & 255));
            bytes.append(reinterpret_cast<const char*>(packet.packet), static_cast<std::size_t>(packet.bytes));
        }
    }
    sample.Data = bytes;
    Sound::Vorbis::SetupRegistry registry;
    auto cache = std::make_shared<HeaderCache>();
    registry.SetCache(cache);
    const auto decoded = Sound::Vorbis::Decode(sample, registry);
    if (cache->Reads != 1 || cache->Writes != 1) throw std::runtime_error("Vorbis headers were not cached");
    Sound::Vorbis::SetupRegistry restored;
    restored.SetCache(cache);
    if (Sound::Vorbis::Decode(sample, restored) != decoded || cache->Reads != 2 || cache->Writes != 1) {
        throw std::runtime_error("Cached Vorbis headers changed decoding");
    }
    {
        struct FailingCache final : Sound::Vorbis::ISetupCache {
            unsigned Writes = 0;
            std::shared_ptr<const Sound::Vorbis::Headers> Read(std::uint32_t, std::uint32_t, std::uint32_t) override { return {}; }
            void Write(std::uint32_t, std::uint32_t, std::uint32_t, const Sound::Vorbis::Headers&) override {
                if (!Writes++) throw std::runtime_error("Transient cache failure");
            }
        };
        auto failing = std::make_shared<FailingCache>();
        Sound::Vorbis::SetupRegistry retried;
        retried.SetCache(failing);
        bool failed = false;
        try { retried.Resolve(sample.Rate, sample.Channels, *sample.VorbisSetup); }
        catch (const std::runtime_error&) { failed = true; }
        for (int attempt = 0; attempt < 2; ++attempt) retried.Resolve(sample.Rate, sample.Channels, *sample.VorbisSetup);
        if (!failed || failing->Writes != 2) throw std::runtime_error("Failed Vorbis cache write was not retried once");
    }
    auto invalid = std::make_shared<Sound::Vorbis::Headers>(*cache->Value);
    invalid->Packets[2].back() ^= 1;
    cache->Value = invalid;
    Sound::Vorbis::SetupRegistry corrupted;
    corrupted.SetCache(cache);
    bool cacheRejected = false;
    try { corrupted.Prepare(sample.Rate, sample.Channels, *sample.VorbisSetup); }
    catch (const FormatError&) { cacheRejected = true; }
    if (!cacheRejected) throw std::runtime_error("Corrupted Vorbis cache accepted");

    if (decoded.size() != sample.Frames * sample.Channels) throw std::runtime_error("Wrong decoded signal length");
    double error = 0;
    for (std::size_t frame = 0; frame < decoded.size(); ++frame) {
        const auto difference = decoded[frame] - signal(frame / sample.Channels, static_cast<int>(frame % sample.Channels));
        error += difference * difference;
    }
    if (std::sqrt(error / decoded.size()) > 0.01) throw std::runtime_error("Decoded signal does not match input");
    Sound::Vorbis::Decoder stream(sample, registry);
    std::vector<float> streamed(decoded.size());
    std::size_t position = 0;
    while (position < sample.Frames) {
        const auto count = stream.Read(streamed.data() + position * sample.Channels, 127);
        if (!count || count > 127) throw std::runtime_error("Invalid streaming decoder progress");
        position += count;
        if (stream.Position() != position) throw std::runtime_error("Incorrect streaming decoder position");
    }
    float tail = 42;
    if (stream.Read(&tail, 1) || tail != 42 || stream.Read(nullptr, 0)) throw std::runtime_error("Decoder read beyond end");
    if (streamed != decoded) throw std::runtime_error("Streaming changed decoded signal");
    const auto prepared = registry.Prepare(sample.Rate, sample.Channels, *sample.VorbisSetup);
    if (prepared != registry.Prepare(sample.Rate, sample.Channels, *sample.VorbisSetup)) throw std::runtime_error("Vorbis decoder setup was not reused");
    auto parallel = std::async(std::launch::async, [&] { return Sound::Vorbis::Decode(sample, registry); });
    const auto concurrent = Sound::Vorbis::Decode(sample, registry);
    if (parallel.get() != decoded || concurrent != decoded) throw std::runtime_error("Shared Vorbis setup changed concurrent decoding");
    std::unique_ptr<Sound::Vorbis::Decoder> retained;
    {
        Sound::Vorbis::SetupRegistry temporary;
        retained = std::make_unique<Sound::Vorbis::Decoder>(sample, temporary);
    }
    std::vector<float> retainedSamples(decoded.size());
    if (retained->Read(retainedSamples.data(), sample.Frames) != sample.Frames || retainedSamples != decoded) {
        throw std::runtime_error("Decoder did not retain its shared setup");
    }
    auto pcmData = std::make_shared<Audio::PcmData>();
    pcmData->Layout = {sample.Rate, sample.Channels, sample.Frames};
    pcmData->Samples = decoded;
    Audio::PcmSource first(pcmData), second(pcmData);
    pcmData.reset();
    first.Seek(100);
    std::vector<float> fragment(sample.Channels * 12);
    if (first.Read(fragment.data(), 12) != 12
        || !std::equal(fragment.begin(), fragment.end(), decoded.begin() + sample.Channels * 100)) {
        throw std::runtime_error("PCM seek changed sample data");
    }
    if (second.Read(fragment.data(), 12) != 12 || !std::equal(fragment.begin(), fragment.end(), decoded.begin())) {
        throw std::runtime_error("Shared PCM sources did not retain independent cursors");
    }
    sample.Data = std::string_view(bytes).substr(0, 1);
    bool rejected = false;
    try { Sound::Vorbis::Decode(sample, registry); }
    catch (const FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Truncated audio accepted");
}
}
void CheckVorbis() {
    checkSignal(1, 0.4f);
    checkSignal(2, 0.24f);
    // Checksums that FMOD's banks name for low rates. They cover every bit of
    // the assembled setup.
    struct { std::uint32_t Channels, Checksum; std::vector<std::uint32_t> Rates; long Short, Long; } expected[] = {
        {1, 971305882, {8000, 11000, 11025}, 256, 256}, {2, 1498003603, {8000, 11000, 11025}, 256, 256},
        {1, 1783903935, {16000, 22050, 24000}, 256, 2048}, {2, 3616616713, {16000, 22050, 24000}, 256, 2048}};
    for (const auto& setup : expected) for (const auto rate : setup.Rates) {
        OpenFmod::Sound::Vorbis::SetupRegistry registry;
        const auto headers = registry.Resolve(rate, setup.Channels, setup.Checksum);
        registry.Prepare(rate, setup.Channels, setup.Checksum);
        OpenFmod::Sound::Vorbis::State state;
        ogg_packet packet{};
        packet.b_o_s = 1;
        for (auto bytes : headers->Packets) {
            packet.packet = bytes.data();
            packet.bytes = static_cast<long>(bytes.size());
            if (vorbis_synthesis_headerin(&state.Info, &state.Comment, &packet)) throw std::runtime_error("Low-rate headers are not valid");
            packet.b_o_s = 0;
        }
        if (vorbis_info_blocksize(&state.Info, 0) != setup.Short || vorbis_info_blocksize(&state.Info, 1) != setup.Long) {
            throw std::runtime_error("Low-rate setup has other block sizes");
        }
    }
    // A thread that searches a setup must not keep others from ready ones.
    {
        struct WaitingCache final : OpenFmod::Sound::Vorbis::ISetupCache {
            std::promise<void> Entered;
            std::promise<void> Released;
            bool Waited = true;
            std::shared_ptr<const OpenFmod::Sound::Vorbis::Headers> Read(std::uint32_t rate, std::uint32_t, std::uint32_t) override {
                if (rate == 8000) {
                    Entered.set_value();
                    Waited = Released.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
                }
                return {};
            }
            void Write(std::uint32_t, std::uint32_t, std::uint32_t, const OpenFmod::Sound::Vorbis::Headers&) override {}
        };
        auto cache = std::make_shared<WaitingCache>();
        OpenFmod::Sound::Vorbis::SetupRegistry registry;
        registry.SetCache(cache);
        const auto ready = registry.Prepare(11025, 1, 971305882);
        auto searching = std::async(std::launch::async, [&] { return registry.Prepare(8000, 1, 971305882); });
        cache->Entered.get_future().wait();
        const auto same = registry.Prepare(11025, 1, 971305882) == ready;
        cache->Released.set_value();
        if (!searching.get() || !same || !cache->Waited) throw std::runtime_error("Searching a Vorbis setup blocked a ready one");
    }
    // Setups that libvorbis does not produce: two that Unity uses, and one of FMOD's largest.
    for (const auto& [rate, channels, checksum] : std::vector<std::array<std::uint32_t, 3>>{
        {22050, 1, 0x8d00698d}, {8000, 1, 0x9f62e5dd}, {48000, 2, 0x7244a8d0}}) {
        OpenFmod::Sound::Vorbis::SetupRegistry registry;
        registry.Prepare(rate, channels, checksum);
    }
    {
        OpenFmod::Sound::Sample emptyChannels;
        emptyChannels.Rate = 48000;
        emptyChannels.Channels = 0;
        emptyChannels.Frames = 1;
        emptyChannels.VorbisSetup = 1;
        OpenFmod::Sound::Vorbis::SetupRegistry registry;
        bool rejected = false;
        try { OpenFmod::Sound::Vorbis::Decode(emptyChannels, registry); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Zero-channel Vorbis sample accepted");
    }
    // Low-rate bit-stream safety regression tests.
    {
        using namespace OpenFmod::Sound::Vorbis;
        const auto expectFormatError = [](auto&& fn, const char* message) {
            bool rejected = false;
            try { fn(); }
            catch (const OpenFmod::FormatError&) { rejected = true; }
            if (!rejected) throw std::runtime_error(message);
        };
        struct BitPacker {
            std::vector<unsigned char> Bytes;
            std::size_t Position{};
            void Write(std::uint32_t value, unsigned count) {
                for (unsigned bit = 0; bit < count; ++bit, ++Position) {
                    if (Position % 8 == 0) Bytes.push_back(0);
                    if ((value >> bit) & 1u) Bytes.back() = static_cast<unsigned char>(Bytes.back() | (1u << (Position % 8)));
                }
            }
        };
        const auto makeSyntheticSetup = [](std::uint32_t numBooks, std::uint32_t floorMasterBook,
            std::uint32_t residueEnd, std::uint32_t residueGroupBook, std::uint32_t residueBook,
            std::uint32_t modeMapping = 0) {
            BitPacker packer;
            packer.Write(5, 8);
            for (const char ch : std::string_view("vorbis")) packer.Write(static_cast<unsigned char>(ch), 8);
            packer.Write(numBooks - 1, 8);
            for (std::uint32_t book = 0; book < numBooks; ++book) {
                packer.Write(0x564342, 24);
                packer.Write(1, 16);
                packer.Write(1, 24);
                packer.Write(0, 1);
                packer.Write(0, 1);
                packer.Write(0, 5);
                packer.Write(0, 4);
            }
            packer.Write(0, 6);
            packer.Write(0, 16);
            packer.Write(0, 6);
            packer.Write(1, 16);
            packer.Write(1, 5);
            packer.Write(0, 4);
            packer.Write(0, 3);
            packer.Write(1, 2);
            packer.Write(floorMasterBook, 8);
            packer.Write(0, 8);
            packer.Write(0, 8);
            packer.Write(0, 2);
            packer.Write(0, 4);
            packer.Write(0, 6);
            packer.Write(0, 16);
            packer.Write(0, 24);
            packer.Write(residueEnd, 24);
            packer.Write(16, 24);
            packer.Write(0, 6);
            packer.Write(residueGroupBook, 8);
            packer.Write(1, 3);
            packer.Write(0, 1);
            packer.Write(residueBook, 8);
            packer.Write(0, 6);
            packer.Write(0, 16);
            packer.Write(0, 1);
            packer.Write(0, 1);
            packer.Write(0, 2);
            packer.Write(0, 16);
            packer.Write(0, 8);
            packer.Write(0, 6);
            packer.Write(1, 1);
            packer.Write(0, 32);
            packer.Write(modeMapping, 8);
            packer.Write(1, 1);
            return packer.Bytes;
        };

        const auto validRate = makeSyntheticSetup(3, 0, 128, 1, 2);
        const auto validFloors = makeSyntheticSetup(2, 0, 128, 1, 1);
        const auto combined = CombineSetup(validRate, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1);
        if (combined.empty()) throw std::runtime_error("Valid synthetic setup failed to combine");

        expectFormatError([&] { CombineSetup(validRate, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 0); },
            "CombineSetup accepted zero channels");
        expectFormatError([&] { CombineSetup(validRate, BlockSizes{0, 256}, validFloors, BlockSizes{256, 2048}, 1); },
            "CombineSetup accepted zero source block size");
        expectFormatError([&] { CombineSetup(validRate, BlockSizes{256, 256}, validFloors, BlockSizes{2048, 256}, 1); },
            "CombineSetup accepted inverted target block sizes");

        std::vector<unsigned char> identification(30, 0);
        for (const BlockSizes bad : {BlockSizes{0, 256}, BlockSizes{256, 0}, BlockSizes{300, 2048},
            BlockSizes{32, 256}, BlockSizes{256, 16384}, BlockSizes{2048, 256}}) {
            expectFormatError([&] { SetBlockSizes(identification, bad); }, "SetBlockSizes accepted invalid block sizes");
        }
        std::vector<unsigned char> shortId(29, 0);
        expectFormatError([&] { SetBlockSizes(shortId, BlockSizes{256, 2048}); }, "SetBlockSizes accepted truncated header");

        const auto underflowGroup = makeSyntheticSetup(3, 1, 128, 0, 2);
        expectFormatError([&] { CombineSetup(underflowGroup, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
            "CombineSetup accepted underflowing residue group book");
        const auto underflowBook = makeSyntheticSetup(3, 1, 128, 2, 0);
        expectFormatError([&] { CombineSetup(underflowBook, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
            "CombineSetup accepted underflowing residue book");

        const auto manyRateBooks = makeSyntheticSetup(200, 0, 128, 1, 2);
        const auto manyFloorBooks = makeSyntheticSetup(100, 99, 128, 99, 99);
        expectFormatError([&] { CombineSetup(manyRateBooks, BlockSizes{256, 256}, manyFloorBooks, BlockSizes{256, 2048}, 1); },
            "CombineSetup silently truncated >256 combined codebooks");

        const auto largeEnd = makeSyntheticSetup(3, 0, 0xFFFFFFu, 1, 2);
        expectFormatError([&] { CombineSetup(largeEnd, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
            "CombineSetup silently truncated >24-bit scaled residue end");

        const auto badMapping = makeSyntheticSetup(3, 0, 128, 1, 2, 5);
        expectFormatError([&] { CombineSetup(badMapping, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
            "CombineSetup did not throw FormatError for out-of-range mode mapping");

        {
            BitPacker truncated;
            truncated.Write(5, 8);
            for (const char ch : std::string_view("vorbis")) truncated.Write(static_cast<unsigned char>(ch), 8);
            truncated.Write(0, 8);
            truncated.Write(0x564342, 24);
            truncated.Write(16, 16);
            truncated.Write(1000, 24);
            truncated.Write(1, 1);
            truncated.Write(0, 5);
            truncated.Write(1000, 10);
            truncated.Write(2, 4);
            truncated.Write(0, 32);
            truncated.Write(0, 32);
            truncated.Write(15, 4);
            truncated.Write(0, 1);
            expectFormatError([&] { CombineSetup(truncated.Bytes, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
                "CombineSetup accepted truncated codebook lookup table");
        }
        {
            BitPacker badCount;
            badCount.Write(5, 8);
            for (const char ch : std::string_view("vorbis")) badCount.Write(static_cast<unsigned char>(ch), 8);
            badCount.Write(0, 8);
            badCount.Write(0x564342, 24);
            badCount.Write(1, 16);
            badCount.Write(5, 24);
            badCount.Write(1, 1);
            badCount.Write(0, 5);
            badCount.Write(7, 3);
            expectFormatError([&] { CombineSetup(badCount.Bytes, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
                "CombineSetup accepted ordered codebook count exceeding entries");

            BitPacker badLength;
            badLength.Write(5, 8);
            for (const char ch : std::string_view("vorbis")) badLength.Write(static_cast<unsigned char>(ch), 8);
            badLength.Write(0, 8);
            badLength.Write(0x564342, 24);
            badLength.Write(1, 16);
            badLength.Write(4, 24);
            badLength.Write(1, 1);
            badLength.Write(31, 5);
            badLength.Write(0, 3);
            badLength.Write(4, 3);
            expectFormatError([&] { CombineSetup(badLength.Bytes, BlockSizes{256, 256}, validFloors, BlockSizes{256, 2048}, 1); },
                "CombineSetup accepted ordered codebook codeword length > 32");
        }
    }
}
