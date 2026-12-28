#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "Data/Writer.hpp"
#include <stdexcept>
#include <string>
void CheckSound() {
    std::string bytes = "FSB5";
    TestData::Append(bytes, 1, 4);
    TestData::Append(bytes, 1, 4);
    TestData::Append(bytes, 20, 4);
    TestData::Append(bytes, 0, 4);
    TestData::Append(bytes, 4, 4);
    TestData::Append(bytes, 15, 4);
    TestData::Append(bytes, 1, 4);
    TestData::Append(bytes, 0, 4);
    bytes.append(24, '\0');
    TestData::Append(bytes, (std::uint64_t{64} << 34) | (9 << 1) | 1, 8);
    TestData::Append(bytes, (11 << 25) | (8 << 1), 4);
    TestData::Append(bytes, 0x12345678, 4);
    TestData::Append(bytes, 0, 4);
    bytes.append(4, '\0');
    const auto bank = OpenFmod::Sound::ReadBank(bytes);
    if (bank.Samples.size() != 1) throw std::runtime_error("Wrong sample count");
    const auto& sample = bank.Samples.front();
    if (sample.Rate != 48000 || sample.Channels != 1 || sample.Frames != 64 || sample.Data.size() != 4) {
        throw std::runtime_error("Wrong sample parameters");
    }
    if (sample.VorbisSetup != 0x12345678) throw std::runtime_error("Wrong sample setup identity");
    for (std::size_t length = 0; length < bytes.size(); ++length) {
        bool rejected = false;
        try { OpenFmod::Sound::ReadBank(std::string_view(bytes).substr(0, length)); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Truncated sound bank accepted");
    }
    {
        std::string lowRate = "FSB5";
        TestData::Append(lowRate, 1, 4);
        TestData::Append(lowRate, 1, 4);
        TestData::Append(lowRate, 20, 4);
        TestData::Append(lowRate, 0, 4);
        TestData::Append(lowRate, 4, 4);
        TestData::Append(lowRate, 15, 4);
        TestData::Append(lowRate, 1, 4);
        TestData::Append(lowRate, 0, 4);
        lowRate.append(24, '\0');
        TestData::Append(lowRate, (std::uint64_t{64} << 34) | (3 << 1) | 1, 8);
        TestData::Append(lowRate, (11 << 25) | (8 << 1), 4);
        TestData::Append(lowRate, 0x12345678, 4);
        TestData::Append(lowRate, 0, 4);
        lowRate.append(4, '\0');
        const auto parsed = OpenFmod::Sound::ReadBank(lowRate);
        if (parsed.Samples.size() != 1 || parsed.Samples.front().Rate != 12000) {
            throw std::runtime_error("Wrong FSB5 sample rate for index 3");
        }
    }
    {
        // A Unity clip: no name table, and padded headers. Then unnamed sync points,
        // metadata of an unknown type and two layers of stereo.
        const auto build = [](const std::string& padding) {
            std::string headers;
            TestData::Append(headers, (std::uint64_t{2} << 34) | (1 << 5) | (8 << 1) | 1, 8);
            TestData::Append(headers, (5u << 25) | (8 << 1) | 1, 4);
            TestData::Append(headers, 1, 4);
            TestData::Append(headers, 2, 4);
            TestData::Append(headers, (99u << 25) | (3 << 1) | 1, 4);
            headers += "???";
            TestData::Append(headers, (14u << 25) | (4 << 1), 4);
            TestData::Append(headers, 2, 4);
            headers += padding;
            std::string clip = "FSB5";
            for (const auto value : {std::size_t{1}, std::size_t{1}, headers.size(), std::size_t{0}, std::size_t{32}, std::size_t{2}}) {
                TestData::Append(clip, value, 4);
            }
            return clip + std::string(32, '\0') + headers + std::string(32, '\1');
        };
        const auto clip = build(std::string(29, '\0'));
        const auto parsed = OpenFmod::Sound::ReadBank(clip);
        const auto& layered = parsed.Samples.at(0);
        if (layered.Channels != 4 || layered.Rate != 44100 || layered.Cues.size() != 2 || layered.Cues[1].Frame != 2
            || !layered.Cues[1].Name.empty() || layered.Data != std::string(32, '\1')) {
            throw std::runtime_error("Unity sound bank misread");
        }
        for (const auto& padding : {std::string(32, '\0'), std::string("\0\1", 2)}) {
            bool rejected = false;
            try { OpenFmod::Sound::ReadBank(build(padding)); }
            catch (const OpenFmod::FormatError&) { rejected = true; }
            if (!rejected) throw std::runtime_error("Data after the sample headers accepted");
        }
    }
}
