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
}
