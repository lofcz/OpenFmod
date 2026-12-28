#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include "OpenFmod/Sound/Vorbis/DecoderSetup.hpp"
#include "OpenFmod/Sound/Vorbis/KnownSetups.hpp"
#include "OpenFmod/Sound/Vorbis/LowRate.hpp"
#include "OpenFmod/Sound/Vorbis/State.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include <string>
#include <vorbis/vorbisenc.h>
#include <limits>
namespace OpenFmod::Sound::Vorbis {
namespace {
std::shared_ptr<Headers> generate(std::uint32_t rate, std::uint32_t channels, int quality, int coupling) {
    State encoder;
    if (vorbis_encode_setup_vbr(&encoder.Info, static_cast<long>(channels), static_cast<long>(rate), quality / 100.0f)) {
        throw FormatError("Cannot configure Vorbis encoder");
    }
    if (vorbis_encode_ctl(&encoder.Info, OV_ECTL_COUPLING_SET, &coupling) || vorbis_encode_setup_init(&encoder.Info)) {
        throw FormatError("Cannot initialize Vorbis setup");
    }
    if (vorbis_analysis_init(&encoder.Dsp, &encoder.Info)) throw FormatError("Cannot initialize Vorbis headers");
    std::array<ogg_packet, 3> packets{};
    if (vorbis_analysis_headerout(&encoder.Dsp, &encoder.Comment, &packets[0], &packets[1], &packets[2])) {
        throw FormatError("Cannot generate Vorbis headers");
    }
    auto result = std::make_shared<Headers>();
    for (std::size_t index = 0; index < packets.size(); ++index) {
        result->Packets[index].assign(packets[index].packet, packets[index].packet + packets[index].bytes);
    }
    return result;
}
// FMOD's own setup for a rate below 26 kHz, at the quality its banks use.
std::shared_ptr<Headers> generateLowRate(std::uint32_t rate, std::uint32_t channels) {
    auto result = generate(rate, channels, 30, 1);
    const auto sizes = result->Packets[0].at(28);
    const BlockSizes from{1u << (sizes & 15), 1u << (sizes >> 4)};
    // One block size below 15 kHz. The 44.1 kHz setups of quality 0 and 30
    // start with the floors for 128 lines, coarse and fine.
    const bool single = from.Short == from.Long;
    const BlockSizes to{256, single ? 256u : 2048u};
    result->Packets[2] = CombineSetup(result->Packets[2], from, generate(44100, channels, single ? 0 : 30, 1)->Packets[2], to, channels);
    SetBlockSizes(result->Packets[0], to);
    return result;
}
// The setup for audio of one rate that was encoded as if it had another.
std::shared_ptr<Headers> generateAt(std::uint32_t encoderRate, std::uint32_t rate, std::uint32_t channels, int quality, int coupling) {
    auto result = generate(encoderRate, channels, quality, coupling);
    for (unsigned index = 0; index < 4; ++index) {
        result->Packets[0].at(12 + index) = static_cast<unsigned char>(rate >> (index * 8));
    }
    return result;
}
}
std::uint32_t EncoderRate(std::uint32_t rate) {
    return rate < 38000 ? 32000 : rate < 46000 ? 44100 : 48000;
}
void SetupRegistry::SetCache(std::shared_ptr<ISetupCache> cache) {
    const std::lock_guard lock(mutex);
    if (!headers.empty()) throw FormatError("Cannot change Vorbis cache after preparation");
    this->cache = std::move(cache);
}
std::shared_ptr<const Headers> SetupRegistry::publish(const std::array<std::uint32_t, 3>& key, std::shared_ptr<const Headers> value) {
    // Mark the entry only after the write, so that a failed one is retried.
    if (cache && !published.count(key)) {
        cache->Write(key[0], key[1], key[2], *value);
        published.insert(key);
    }
    return value;
}
std::shared_ptr<const Headers> SetupRegistry::Resolve(std::uint32_t rate, std::uint32_t channels, std::uint32_t expected) {
    if (!rate || rate > static_cast<std::uint32_t>(std::numeric_limits<long>::max()) || !channels || channels > 255) {
        throw FormatError("Invalid Vorbis sample rate or channel count");
    }
    const std::array<std::uint32_t, 3> key{rate, channels, expected};
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = headers.find(key);
    if (found != headers.end()) return publish(key, found->second);
    if (cache) {
        if (auto stored = cache->Read(rate, channels, expected)) {
            const auto& identification = stored->Packets[0];
            const auto& setup = stored->Packets[2];
            if (identification.size() < 16 || identification[11] != channels
                || (std::uint32_t(identification[12]) | (std::uint32_t(identification[13]) << 8)
                    | (std::uint32_t(identification[14]) << 16) | (std::uint32_t(identification[15]) << 24)) != rate
                || Binary::Crc32({reinterpret_cast<const char*>(setup.data()), setup.size()}) != expected) {
                throw FormatError("Incompatible cached Vorbis headers");
            }
            published.insert(key);
            return headers.emplace(key, std::move(stored)).first->second;
        }
    }
    if (rate < 26000 && channels <= 2) {
        auto candidate = generateLowRate(rate, channels);
        const auto& packet = candidate->Packets[2];
        if (Binary::Crc32({reinterpret_cast<const char*>(packet.data()), packet.size()}) == expected) {
            return publish(key, headers.emplace(key, std::move(candidate)).first->second);
        }
    }
    const auto encoderRate = EncoderRate(rate);
    if (encoderRate != rate) {
        auto candidate = generateAt(encoderRate, rate, channels, 30, channels == 2);
        const auto& packet = candidate->Packets[2];
        if (Binary::Crc32({reinterpret_cast<const char*>(packet.data()), packet.size()}) == expected) {
            return publish(key, headers.emplace(key, std::move(candidate)).first->second);
        }
    }
    if (auto known = FindKnownSetup(expected); !known.empty()) {
        auto candidate = generateAt(encoderRate, rate, channels, 30, channels == 2);
        candidate->Packets[2] = std::move(known);
        SetBlockSizes(candidate->Packets[0], {256, 2048});
        return publish(key, headers.emplace(key, std::move(candidate)).first->second);
    }
    auto& position = positions[{rate, channels}];
    const int modes = channels > 1 ? 2 : 1;
    const int count = 111 * modes;
    while (position < (encoderRate != rate ? 2 : 1) * count) {
        // Banks are made at quality 30 as a rule, with the channels coupled.
        // Asked first, it saves some eighty encoder setups; then -10 to 100.
        const int step = position % count / modes;
        const int quality = !step ? 30 : step <= 40 ? step - 11 : step - 10;
        const int coupling = modes == 2 ? 1 - position % modes : 0;
        auto candidate = position < count ? generate(rate, channels, quality, coupling)
            : generateAt(encoderRate, rate, channels, quality, coupling);
        const auto& packet = candidate->Packets[2];
        const auto actual = Binary::Crc32({reinterpret_cast<const char*>(packet.data()), packet.size()});
        const auto inserted = headers.emplace(std::array<std::uint32_t, 3>{rate, channels, actual}, std::move(candidate));
        ++position;
        if (actual == expected) return publish(key, inserted.first->second);
    }
    throw FormatError("Unknown Vorbis setup checksum: " + std::to_string(expected));
}
std::shared_ptr<const DecoderSetup> SetupRegistry::Prepare(std::uint32_t rate, std::uint32_t channels, std::uint32_t checksum) {
    const std::array<std::uint32_t, 3> key{rate, channels, checksum};
    {
        const std::lock_guard lock(decoderMutex);
        const auto found = decoders.find(key);
        if (found != decoders.end()) return found->second;
    }
    auto setup = std::make_shared<const DecoderSetup>(*Resolve(rate, channels, checksum));
    const std::lock_guard lock(decoderMutex);
    return decoders.emplace(key, std::move(setup)).first->second;
}

}
