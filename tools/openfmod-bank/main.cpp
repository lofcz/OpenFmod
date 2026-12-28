#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/DocumentJson.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/SoundEditor.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Binary/Md5.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Sound/Decode.hpp"
#include "OpenFmod/Sound/Editor.hpp"
#include "OpenFmod/Sound/Vorbis/Setup.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Runtime/Context.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;

fs::path utf8Path(std::string_view text) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
#else
    return fs::u8path(text.begin(), text.end());
#endif
}

std::string pathToUtf8(const fs::path& path) {
#if defined(__cpp_char8_t)
    const auto encoded = path.u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
#else
    return path.u8string();
#endif
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open file for reading: " + pathToUtf8(path));
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void writeFile(const fs::path& path, std::string_view bytes) {
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        throw std::runtime_error("File exceeds maximum writable size: " + pathToUtf8(path));
    }
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot open file for writing: " + pathToUtf8(path));
    if (!bytes.empty()) {
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out) throw std::runtime_error("Failed writing file: " + pathToUtf8(path));
}

std::string jsonEscape(std::string_view text) {
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (static_cast<unsigned int>(ch) < 0x20u) {
                out.append("\\u00");
                out.push_back(kHexDigits[(static_cast<unsigned int>(ch) >> 4u) & 0x0Fu]);
                out.push_back(kHexDigits[static_cast<unsigned int>(ch) & 0x0Fu]);
            } else {
                out.push_back(raw);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

void appendJsonDouble(std::ostringstream& out, double value) {
    if (std::isfinite(value)) {
        out << value;
    } else {
        out << "null";
    }
}

std::string sanitizeName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (char raw : name) {
        const auto ch = static_cast<unsigned char>(raw);
        const bool isAsciiAlnum = (ch >= '0' && ch <= '9')
            || (ch >= 'A' && ch <= 'Z')
            || (ch >= 'a' && ch <= 'z');
        if (isAsciiAlnum || ch == '_' || ch == '-' || ch == '.') out.push_back(raw);
        else if (ch == ' ' || ch == '/' || ch == '\\') out.push_back('_');
    }
    if (out.empty()) out = "sample";
    return out;
}

std::string_view requireOptionValue(int argc, char** argv, int& i, std::string_view option) {
    if (i + 1 >= argc) {
        throw std::runtime_error("Missing value for option: " + std::string(option));
    }
    return argv[++i];
}

template <typename T>
T parseStrictUnsigned(std::string_view text, const char* label) {
    if (text.empty()) {
        throw std::runtime_error(std::string("Invalid ") + label + ": empty value");
    }
    T value = 0;
    constexpr T kMaxVal = std::numeric_limits<T>::max();
    for (char ch : text) {
        if (ch < '0' || ch > '9') {
            throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
        }
        const T digit = static_cast<T>(ch - '0');
        if (value > (kMaxVal - digit) / static_cast<T>(10)) {
            throw std::runtime_error(std::string("Out-of-range ") + label + ": " + std::string(text));
        }
        value = static_cast<T>(value * static_cast<T>(10) + digit);
    }
    return value;
}

int parseStrictInt(std::string_view text, const char* label) {
    if (text.empty()) {
        throw std::runtime_error(std::string("Invalid ") + label + ": empty value");
    }
    std::size_t idx = 0;
    bool negative = false;
    if (text[0] == '-') {
        negative = true;
        idx = 1;
    } else if (text[0] == '+') {
        idx = 1;
    }
    if (idx >= text.size()) {
        throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
    }
    const std::uint64_t limit = negative
        ? (static_cast<std::uint64_t>(std::numeric_limits<int>::max()) + 1u)
        : static_cast<std::uint64_t>(std::numeric_limits<int>::max());
    std::uint64_t acc = 0;
    for (; idx < text.size(); ++idx) {
        const char ch = text[idx];
        if (ch < '0' || ch > '9') {
            throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
        }
        const auto digit = static_cast<std::uint64_t>(ch - '0');
        if (acc > (limit - digit) / 10u) {
            throw std::runtime_error(std::string("Out-of-range ") + label + ": " + std::string(text));
        }
        acc = acc * 10u + digit;
    }
    if (negative) {
        if (acc == static_cast<std::uint64_t>(std::numeric_limits<int>::max()) + 1u) {
            return std::numeric_limits<int>::min();
        }
        return -static_cast<int>(acc);
    }
    return static_cast<int>(acc);
}

double parseStrictDouble(std::string_view text, const char* label) {
    if (text.empty()
        || std::isspace(static_cast<unsigned char>(text.front())) != 0
        || text.find_first_of("xX") != std::string_view::npos) {
        throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
    }
    std::istringstream iss{std::string(text)};
    iss.imbue(std::locale::classic());
    double value = 0.0;
    iss >> std::noskipws >> value;
    if (!iss || iss.peek() != std::char_traits<char>::eof() || !std::isfinite(value)) {
        throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
    }
    return value;
}

float parseStrictFloat(std::string_view text, const char* label) {
    const double d = parseStrictDouble(text, label);
    if (std::fabs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
        throw std::runtime_error(std::string("Out-of-range ") + label + ": " + std::string(text));
    }
    const auto f = static_cast<float>(d);
    if (!std::isfinite(f)) {
        throw std::runtime_error(std::string("Invalid ") + label + ": " + std::string(text));
    }
    return f;
}

int jsonNumberToInt(double v, const char* field) {
    if (!std::isfinite(v) || std::trunc(v) != v
        || v < static_cast<double>(std::numeric_limits<int>::min())
        || v > static_cast<double>(std::numeric_limits<int>::max())) {
        throw OpenFmod::FormatError(std::string("JSON field '") + field + "' must be a 32-bit signed integer");
    }
    return static_cast<int>(v);
}

std::uint32_t jsonNumberToU32(double v, const char* field) {
    if (!std::isfinite(v) || std::trunc(v) != v
        || v < 0.0
        || v > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        throw OpenFmod::FormatError(std::string("JSON field '") + field + "' must be a 32-bit unsigned integer");
    }
    return static_cast<std::uint32_t>(v);
}

float jsonNumberToFloat(double v, const char* field) {
    if (!std::isfinite(v) || std::fabs(v) > static_cast<double>(std::numeric_limits<float>::max())) {
        throw OpenFmod::FormatError(std::string("JSON field '") + field + "' is out of float range");
    }
    const auto f = static_cast<float>(v);
    if (!std::isfinite(f)) {
        throw OpenFmod::FormatError(std::string("JSON field '") + field + "' is not finite");
    }
    return f;
}

void appendU16Le(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8u) & 0xFFu));
}

void appendU32Le(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<char>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<char>((v >> 24u) & 0xFFu));
}

struct WavLayout {
    std::uint32_t DataBytes{};
    std::uint32_t ByteRate{};
    std::uint16_t BlockAlign{};
};

WavLayout validateWavLayout(std::size_t sampleCount, std::uint32_t rate,
                            std::uint32_t channels, std::uint32_t bytesPerSample) {
    if (channels == 0 || rate == 0) {
        throw std::runtime_error("WAV sample rate and channel count must be positive");
    }
    if (channels > static_cast<std::uint32_t>(std::numeric_limits<std::uint16_t>::max()) / bytesPerSample) {
        throw std::runtime_error("WAV channel count overflows block alignment");
    }
    const auto blockAlign = static_cast<std::uint16_t>(channels * bytesPerSample);
    if (rate > std::numeric_limits<std::uint32_t>::max() / static_cast<std::uint32_t>(blockAlign)) {
        throw std::runtime_error("WAV byte rate overflows 32-bit header field");
    }
    const std::uint32_t byteRate = rate * static_cast<std::uint32_t>(blockAlign);
    const std::size_t maxDataBytes = std::min<std::size_t>(
        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max() - 36u),
        std::numeric_limits<std::size_t>::max() - 44u);
    if (sampleCount > maxDataBytes / static_cast<std::size_t>(bytesPerSample)) {
        throw std::runtime_error("WAV data size exceeds 4 GiB RIFF limit");
    }
    const auto dataBytes = static_cast<std::uint32_t>(sampleCount * static_cast<std::size_t>(bytesPerSample));
    return WavLayout{dataBytes, byteRate, blockAlign};
}

std::vector<float> resampleLinear(const std::vector<float>& input, std::uint32_t channels,
                                  std::uint32_t srcRate, std::uint32_t dstRate) {
    if (channels == 0 || srcRate == 0 || dstRate == 0) {
        throw std::runtime_error("Resampler requires positive channel count, source rate, and target rate");
    }
    if (srcRate == dstRate || input.empty()) return input;
    const auto chCount = static_cast<std::size_t>(channels);
    const std::size_t srcFrames = input.size() / chCount;
    if (srcFrames == 0) return {};

    const double exactDst = (static_cast<double>(srcFrames) * static_cast<double>(dstRate))
        / static_cast<double>(srcRate);
    if (!std::isfinite(exactDst) || exactDst < 0.0) {
        throw std::runtime_error("Resampled output frame count is invalid");
    }
    const std::size_t maxTotalSamples = std::min<std::size_t>(
        std::numeric_limits<std::size_t>::max() / sizeof(float),
        std::vector<float>().max_size());
    const std::size_t maxDstFrames = maxTotalSamples / chCount;
    const double roundedDst = std::round(exactDst);
    if (!std::isfinite(roundedDst) || roundedDst < 0.0
        || roundedDst > static_cast<double>(maxDstFrames)) {
        throw std::runtime_error("Resampled output frame count exceeds maximum supported size");
    }
    const std::size_t dstFrames = std::max<std::size_t>(1u, static_cast<std::size_t>(roundedDst));
    if (dstFrames > maxDstFrames || dstFrames > std::numeric_limits<std::size_t>::max() / chCount) {
        throw std::runtime_error("Resampled output size overflows buffer capacity");
    }

    std::vector<float> out(dstFrames * chCount);
    const double step = static_cast<double>(srcRate) / static_cast<double>(dstRate);
    const double maxPos = static_cast<double>(srcFrames - 1u);
    for (std::size_t frame = 0; frame < dstFrames; ++frame) {
        const double pos = static_cast<double>(frame) * step;
        std::size_t i0 = 0;
        std::size_t i1 = 0;
        float frac = 0.0f;
        if (pos >= maxPos) {
            i0 = srcFrames - 1u;
            i1 = srcFrames - 1u;
            frac = 0.0f;
        } else {
            i0 = static_cast<std::size_t>(pos);
            i1 = std::min(i0 + 1u, srcFrames - 1u);
            frac = static_cast<float>(pos - static_cast<double>(i0));
        }
        for (std::size_t ch = 0; ch < chCount; ++ch) {
            const float a = input[i0 * chCount + ch];
            const float b = input[i1 * chCount + ch];
            out[frame * chCount + ch] = a + (b - a) * frac;
        }
    }
    return out;
}

std::string encodeWavPcm16(const std::vector<float>& samples, std::uint32_t rate, std::uint32_t channels) {
    const WavLayout layout = validateWavLayout(samples.size(), rate, channels, 2u);
    std::string out;
    out.reserve(44u + static_cast<std::size_t>(layout.DataBytes));
    out.append("RIFF", 4);
    appendU32Le(out, 36u + layout.DataBytes);
    out.append("WAVE", 4);
    out.append("fmt ", 4);
    appendU32Le(out, 16u);
    appendU16Le(out, 1u); // PCM
    appendU16Le(out, static_cast<std::uint16_t>(channels));
    appendU32Le(out, rate);
    appendU32Le(out, layout.ByteRate);
    appendU16Le(out, layout.BlockAlign);
    appendU16Le(out, 16u);
    out.append("data", 4);
    appendU32Le(out, layout.DataBytes);
    for (float v : samples) {
        const float clamped = std::clamp(std::isfinite(v) ? v : 0.0f, -1.0f, 1.0f);
        const long rounded = std::lround(static_cast<double>(clamped) * 32768.0);
        const auto s16 = static_cast<std::int16_t>(std::clamp<long>(rounded, -32768L, 32767L));
        std::uint16_t u16 = 0;
        std::memcpy(&u16, &s16, sizeof(u16));
        appendU16Le(out, u16);
    }
    return out;
}

std::string encodeWavFloat32(const std::vector<float>& samples, std::uint32_t rate, std::uint32_t channels) {
    const WavLayout layout = validateWavLayout(samples.size(), rate, channels, 4u);
    std::string out;
    out.reserve(44u + static_cast<std::size_t>(layout.DataBytes));
    out.append("RIFF", 4);
    appendU32Le(out, 36u + layout.DataBytes);
    out.append("WAVE", 4);
    out.append("fmt ", 4);
    appendU32Le(out, 16u);
    appendU16Le(out, 3u); // IEEE float
    appendU16Le(out, static_cast<std::uint16_t>(channels));
    appendU32Le(out, rate);
    appendU32Le(out, layout.ByteRate);
    appendU16Le(out, layout.BlockAlign);
    appendU16Le(out, 32u);
    out.append("data", 4);
    appendU32Le(out, layout.DataBytes);
    for (float v : samples) {
        const float safe = std::isfinite(v) ? v : 0.0f;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &safe, sizeof(bits));
        appendU32Le(out, bits);
    }
    return out;
}

OpenFmod::Sound::SampleInput readWav(const fs::path& path) {
    const std::string bytes = readFile(path);
    OpenFmod::Binary::Reader reader(bytes);
    if (reader.Read(4) != "RIFF") throw OpenFmod::FormatError("Expected RIFF WAV file: " + pathToUtf8(path));
    static_cast<void>(reader.Unsigned(4));
    if (reader.Read(4) != "WAVE") throw OpenFmod::FormatError("Expected WAVE header: " + pathToUtf8(path));

    std::uint16_t audioFormat = 0;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;
    bool haveFmt = false;
    std::string_view dataChunk;
    bool haveData = false;

    while (reader.Remaining() >= 8) {
        const auto id = reader.Read(4);
        const auto size = static_cast<std::size_t>(reader.Unsigned(4));
        const auto payload = reader.Read(size);
        if ((size & 1u) != 0u) {
            if (reader.Remaining() > 0) static_cast<void>(reader.Read(1));
        }
        if (id == "fmt ") {
            OpenFmod::Binary::Reader fmt(payload);
            audioFormat = static_cast<std::uint16_t>(fmt.Unsigned(2));
            channels = static_cast<std::uint16_t>(fmt.Unsigned(2));
            sampleRate = static_cast<std::uint32_t>(fmt.Unsigned(4));
            static_cast<void>(fmt.Unsigned(4)); // byteRate
            static_cast<void>(fmt.Unsigned(2)); // blockAlign
            bitsPerSample = static_cast<std::uint16_t>(fmt.Unsigned(2));
            if (audioFormat == 0xFFFEu) {
                if (fmt.Remaining() < 24) {
                    throw OpenFmod::FormatError("Truncated WAVE_FORMAT_EXTENSIBLE fmt chunk: " + pathToUtf8(path));
                }
                const auto cbSize = static_cast<std::uint16_t>(fmt.Unsigned(2));
                if (cbSize < 22u || fmt.Remaining() < 22) {
                    throw OpenFmod::FormatError("Invalid WAVE_FORMAT_EXTENSIBLE cbSize in " + pathToUtf8(path));
                }
                static_cast<void>(fmt.Unsigned(2)); // validBitsPerSample
                static_cast<void>(fmt.Unsigned(4)); // channelMask
                audioFormat = static_cast<std::uint16_t>(fmt.Unsigned(2)); // subformat low 16 bits
                const std::string_view guidTail = fmt.Read(14);
                static constexpr unsigned char kSubFormatGuidTail[14] = {
                    0x00u, 0x00u,
                    0x00u, 0x00u,
                    0x10u, 0x00u,
                    0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u
                };
                if (std::memcmp(guidTail.data(), kSubFormatGuidTail, sizeof(kSubFormatGuidTail)) != 0) {
                    throw OpenFmod::FormatError("Unsupported WAVE_FORMAT_EXTENSIBLE SubFormat GUID in " + pathToUtf8(path));
                }
            }
            haveFmt = true;
        } else if (id == "data") {
            dataChunk = payload;
            haveData = true;
        }
    }

    if (!haveFmt || !haveData || !channels || !sampleRate) {
        throw OpenFmod::FormatError("Incomplete WAV file: " + pathToUtf8(path));
    }

    OpenFmod::Sound::SampleInput result;
    result.Name = pathToUtf8(path.stem());
    result.Rate = sampleRate;
    result.Channels = channels;

    const auto* src = reinterpret_cast<const unsigned char*>(dataChunk.data());
    if (audioFormat == 1u && bitsPerSample == 8u) {
        result.Samples.resize(dataChunk.size());
        for (std::size_t i = 0; i < dataChunk.size(); ++i) {
            result.Samples[i] = static_cast<float>(static_cast<int>(src[i]) - 128) / 128.0f;
        }
    } else if (audioFormat == 1u && bitsPerSample == 16u) {
        const std::size_t n = dataChunk.size() / 2u;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto u = static_cast<std::uint16_t>(
                static_cast<std::uint32_t>(src[i * 2u])
                | (static_cast<std::uint32_t>(src[i * 2u + 1u]) << 8u));
            std::int16_t s = 0;
            std::memcpy(&s, &u, sizeof(s));
            result.Samples[i] = static_cast<float>(s) / 32768.0f;
        }
    } else if (audioFormat == 1u && bitsPerSample == 24u) {
        const std::size_t n = dataChunk.size() / 3u;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::uint32_t v = static_cast<std::uint32_t>(src[i * 3u])
                | (static_cast<std::uint32_t>(src[i * 3u + 1u]) << 8u)
                | (static_cast<std::uint32_t>(src[i * 3u + 2u]) << 16u);
            if ((v & 0x800000u) != 0u) v |= 0xFF000000u;
            std::int32_t s = 0;
            std::memcpy(&s, &v, sizeof(s));
            result.Samples[i] = static_cast<float>(s) / 8388608.0f;
        }
    } else if (audioFormat == 1u && bitsPerSample == 32u) {
        const std::size_t n = dataChunk.size() / 4u;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t u = static_cast<std::uint32_t>(src[i * 4u])
                | (static_cast<std::uint32_t>(src[i * 4u + 1u]) << 8u)
                | (static_cast<std::uint32_t>(src[i * 4u + 2u]) << 16u)
                | (static_cast<std::uint32_t>(src[i * 4u + 3u]) << 24u);
            std::int32_t s = 0;
            std::memcpy(&s, &u, sizeof(s));
            result.Samples[i] = static_cast<float>(static_cast<double>(s) / 2147483648.0);
        }
    } else if (audioFormat == 3u && bitsPerSample == 32u) {
        const std::size_t n = dataChunk.size() / 4u;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t u = static_cast<std::uint32_t>(src[i * 4u])
                | (static_cast<std::uint32_t>(src[i * 4u + 1u]) << 8u)
                | (static_cast<std::uint32_t>(src[i * 4u + 2u]) << 16u)
                | (static_cast<std::uint32_t>(src[i * 4u + 3u]) << 24u);
            float f = 0.0f;
            std::memcpy(&f, &u, sizeof(f));
            if (!std::isfinite(f)) {
                throw OpenFmod::FormatError("Non-finite float sample in WAV file: " + pathToUtf8(path));
            }
            result.Samples[i] = f;
        }
    } else {
        throw OpenFmod::FormatError("Unsupported WAV format=" + std::to_string(audioFormat)
            + " bits=" + std::to_string(bitsPerSample) + " in " + pathToUtf8(path));
    }

    const auto chCount = static_cast<std::size_t>(channels);
    const std::size_t frames = result.Samples.size() / chCount;
    result.Samples.resize(frames * chCount);
    float peak = 0.0f;
    for (float v : result.Samples) peak = std::max(peak, std::fabs(v));
    result.Peak = peak > 0.0f ? peak : 1.0f;
    return result;
}

void printUsage() {
    std::cerr
        << "Usage:\n"
        << "  openfmod-bank inspect <input.bank|input.strings.bank|input.fsb> [--key <key> | --key-file <file>]\n"
        << "  openfmod-bank unpack <input.bank|input.fsb> <output_dir> [--rate 48000 | --native-rate] [--bank <idx>] [--limit <n>] [--key <key> | --key-file <file>]\n"
        << "  openfmod-bank extract <input.bank|input.fsb> <folder> [--format pcm16|float] [--force] [--key <key> | --key-file <file>]\n"
        << "  openfmod-bank rebuild <original.bank|original.fsb> <folder> <output> [--format vorbis|pcm16|float|pcm8|pcm24|pcm32|fadpcm] [--quality 30] [--no-loops] [--no-cues] [--no-names] [--no-peaks] [--key <key> | --key-file <file>]\n"
        << "  openfmod-bank pack-fsb5 <output.fsb> [--format pcm16|float|vorbis] [--quality 30] <input1.wav> [input2.wav ...]\n"
        << "  openfmod-bank pack-strings <input.json> <output.strings.bank> [--version 140] [--bank-guid {guid}]\n"
        << "  openfmod-bank pack-bank <manifest.json> <output.bank> [--format vorbis|pcm16|float] [--quality 30] [--version 143] [--bank-guid {guid}] [--master-bus-guid {guid}] [--no-master-bus-path]\n"
        << "  openfmod-bank patch-bank <input.bank> <bank_index> <replacement.fsb> <output.bank>\n"
        << "  openfmod-bank export-project <input.bank> [--strings <input.strings.bank>]\n"
        << "  openfmod-bank edit-bank <input.bank> <operations.json> <output.bank> [--strings <input.strings.bank>] [--strings-out <output.strings.bank>] [--with <other.bank> ...]\n"
        << "  openfmod-bank add-event <input.bank> <output.bank> --path <event:/...> (--sample <name|index|bank:index> | --wav <file.wav> [--name <sample>] [--sound-bank <idx>] [--quality 30]) [--output <bus:/...|{guid}>] [--like <event:/...|{guid}>] [--looped] [--volume <dB>] [--strings ... --strings-out ...] [--with <other.bank> ...]\n"
        << "  openfmod-bank render --bank <b1.bank> [--bank <b2.bank> ...] --event <event:/...|{guid}> --out <out.wav> [--duration 3.0] [--param name=value ...] [--seed 1] [--mix-block 0] [--rate 48000] [--format pcm16|float]\n";
}

// Minimal strict RFC 8259 JSON parser for `pack-strings` and `pack-bank` inputs.
class JsonParser {
public:
    explicit JsonParser(std::string_view src) : s(src) {}

    struct Member;
    struct Value {
        enum class Kind { Null, Bool, Number, String, Array, Object } Type = Kind::Null;
        bool BoolVal = false;
        double NumVal = 0.0;
        std::string Str;
        std::vector<Value> Arr;
        std::vector<Member> Obj;
    };
    // C++20 needs a complete Value here, which a pair inside it would not have.
    struct Member {
        std::string Name;
        Value Content;
    };

    Value Parse() {
        skipWs();
        Value v = parseValue();
        skipWs();
        if (pos != s.size()) throw OpenFmod::FormatError("Unexpected trailing JSON data");
        return v;
    }

private:
    static constexpr std::size_t kMaxDepth = 128;

    struct DepthGuard {
        std::size_t& depthRef;
        explicit DepthGuard(std::size_t& d) : depthRef(d) {
            if (depthRef >= kMaxDepth) {
                throw OpenFmod::FormatError("JSON nesting depth exceeds maximum (128)");
            }
            ++depthRef;
        }
        ~DepthGuard() { --depthRef; }
    };

    std::string_view s;
    std::size_t pos{};
    std::size_t depth{};

    void skipWs() {
        while (pos < s.size()) {
            const char c = s[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos;
            else break;
        }
    }

    char peek() const {
        if (pos >= s.size()) throw OpenFmod::FormatError("Unexpected end of JSON");
        return s[pos];
    }

    std::uint32_t parseHex4() {
        if (pos + 4 > s.size()) throw OpenFmod::FormatError("Invalid \\u escape");
        std::uint32_t code = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = s[pos++];
            code <<= 4u;
            if (h >= '0' && h <= '9') code |= static_cast<std::uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') code |= static_cast<std::uint32_t>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= static_cast<std::uint32_t>(h - 'A' + 10);
            else throw OpenFmod::FormatError("Invalid hex in \\u escape");
        }
        return code;
    }

    static void appendUtf8(std::string& out, std::uint32_t code) {
        if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (code >> 6u)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
        } else if (code < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (code >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
        } else if (code <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (code >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((code >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
        } else {
            throw OpenFmod::FormatError("Invalid Unicode scalar value in JSON string");
        }
    }

    Value parseNumber() {
        const std::size_t start = pos;
        if (pos < s.size() && s[pos] == '-') ++pos;
        if (pos >= s.size()) throw OpenFmod::FormatError("Invalid JSON number");
        if (s[pos] == '0') {
            ++pos;
            if (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
                throw OpenFmod::FormatError("Leading zeros are not allowed in JSON numbers");
            }
        } else if (s[pos] >= '1' && s[pos] <= '9') {
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
        } else {
            throw OpenFmod::FormatError("Invalid JSON number");
        }
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
                throw OpenFmod::FormatError("Invalid fractional part in JSON number");
            }
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
        }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
            ++pos;
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
            if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
                throw OpenFmod::FormatError("Invalid exponent in JSON number");
            }
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
        }
        const std::string token(s.substr(start, pos - start));
        std::istringstream iss(token);
        iss.imbue(std::locale::classic());
        double num = 0.0;
        iss >> std::noskipws >> num;
        if (!iss || iss.peek() != std::char_traits<char>::eof() || !std::isfinite(num)) {
            throw OpenFmod::FormatError("Invalid or out-of-range JSON number: " + token);
        }
        Value v;
        v.Type = Value::Kind::Number;
        v.NumVal = num;
        return v;
    }

    Value parseValue() {
        skipWs();
        const char c = peek();
        if (c == '"') {
            Value v;
            v.Type = Value::Kind::String;
            v.Str = parseString();
            return v;
        }
        if (c == '[') return parseArray();
        if (c == '{') return parseObject();
        if (c == 't' && s.substr(pos, 4) == "true") {
            pos += 4;
            Value v;
            v.Type = Value::Kind::Bool;
            v.BoolVal = true;
            return v;
        }
        if (c == 'f' && s.substr(pos, 5) == "false") {
            pos += 5;
            Value v;
            v.Type = Value::Kind::Bool;
            v.BoolVal = false;
            return v;
        }
        if (c == 'n' && s.substr(pos, 4) == "null") {
            pos += 4;
            return Value{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber();
        }
        throw OpenFmod::FormatError(std::string("Unexpected JSON character: ") + c);
    }

    std::string parseString() {
        if (peek() != '"') throw OpenFmod::FormatError("Expected JSON string");
        ++pos;
        std::string out;
        while (pos < s.size()) {
            const char c = s[pos++];
            if (static_cast<unsigned int>(static_cast<unsigned char>(c)) < 0x20u) {
                throw OpenFmod::FormatError("Unescaped control character in JSON string");
            }
            if (c == '"') return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos >= s.size()) throw OpenFmod::FormatError("Unterminated JSON escape");
            const char esc = s[pos++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t code = parseHex4();
                if (code >= 0xDC00u && code <= 0xDFFFu) {
                    throw OpenFmod::FormatError("Unexpected lone low surrogate in JSON string");
                }
                if (code >= 0xD800u && code <= 0xDBFFu) {
                    if (pos + 6 > s.size() || s[pos] != '\\' || s[pos + 1] != 'u') {
                        throw OpenFmod::FormatError("Lone high surrogate in JSON string");
                    }
                    pos += 2;
                    const std::uint32_t low = parseHex4();
                    if (low < 0xDC00u || low > 0xDFFFu) {
                        throw OpenFmod::FormatError("Invalid low surrogate in JSON string");
                    }
                    code = 0x10000u + (((code - 0xD800u) << 10u) | (low - 0xDC00u));
                }
                appendUtf8(out, code);
                break;
            }
            default:
                throw OpenFmod::FormatError(std::string("Invalid JSON escape: \\") + esc);
            }
        }
        throw OpenFmod::FormatError("Unterminated JSON string");
    }

    Value parseArray() {
        DepthGuard guard(depth);
        ++pos; // '['
        Value v;
        v.Type = Value::Kind::Array;
        skipWs();
        if (peek() == ']') {
            ++pos;
            return v;
        }
        while (true) {
            v.Arr.push_back(parseValue());
            skipWs();
            const char c = peek();
            if (c == ']') {
                ++pos;
                return v;
            }
            if (c != ',') throw OpenFmod::FormatError("Expected ',' or ']' in JSON array");
            ++pos;
        }
    }

    Value parseObject() {
        DepthGuard guard(depth);
        ++pos; // '{'
        Value v;
        v.Type = Value::Kind::Object;
        skipWs();
        if (peek() == '}') {
            ++pos;
            return v;
        }
        while (true) {
            skipWs();
            std::string key = parseString();
            skipWs();
            if (peek() != ':') throw OpenFmod::FormatError("Expected ':' in JSON object");
            ++pos;
            v.Obj.push_back({std::move(key), parseValue()});
            skipWs();
            const char c = peek();
            if (c == '}') {
                ++pos;
                return v;
            }
            if (c != ',') throw OpenFmod::FormatError("Expected ',' or '}' in JSON object");
            ++pos;
        }
    }
};

std::optional<OpenFmod::Bank::Guid> tryParseGuid(std::string_view text) {
    try { return OpenFmod::Bank::ParseGuid(text); }
    catch (const OpenFmod::FormatError&) { return std::nullopt; }
}

std::vector<OpenFmod::Bank::CatalogEntry> parseCatalogJson(std::string_view jsonText) {
    JsonParser parser(jsonText);
    const auto root = parser.Parse();

    auto parseEntryArray = [](const std::vector<JsonParser::Value>& arr) {
        std::vector<OpenFmod::Bank::CatalogEntry> entries;
        entries.reserve(arr.size());
        for (const auto& item : arr) {
            if (item.Type != JsonParser::Value::Kind::Object) {
                throw OpenFmod::FormatError("Catalog JSON array items must be objects with guid and path");
            }
            std::optional<std::string> guidStr;
            std::optional<std::string> pathStr;
            for (const auto& [k, v] : item.Obj) {
                if (k == "guid" && v.Type == JsonParser::Value::Kind::String) guidStr = v.Str;
                else if (k == "path" && v.Type == JsonParser::Value::Kind::String) pathStr = v.Str;
            }
            if (!guidStr || !pathStr) {
                throw OpenFmod::FormatError("Catalog JSON entry missing string 'guid' or 'path'");
            }
            entries.push_back(OpenFmod::Bank::CatalogEntry{OpenFmod::Bank::ParseGuid(*guidStr), *pathStr});
        }
        return entries;
    };

    if (root.Type == JsonParser::Value::Kind::Array) {
        return parseEntryArray(root.Arr);
    }
    if (root.Type == JsonParser::Value::Kind::Object) {
        // Support direct `openfmod-bank inspect` output (`{"catalog": [...]}`).
        for (const auto& [k, v] : root.Obj) {
            if (k == "catalog" && v.Type == JsonParser::Value::Kind::Array) {
                return parseEntryArray(v.Arr);
            }
        }
        // Otherwise treat as flat map `{guid: path}` or `{path: guid}`.
        std::vector<OpenFmod::Bank::CatalogEntry> entries;
        entries.reserve(root.Obj.size());
        for (const auto& [k, v] : root.Obj) {
            if (v.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Catalog JSON map values must be strings");
            }
            if (const auto g = tryParseGuid(k)) {
                entries.push_back(OpenFmod::Bank::CatalogEntry{*g, v.Str});
            } else if (const auto g2 = tryParseGuid(v.Str)) {
                entries.push_back(OpenFmod::Bank::CatalogEntry{*g2, k});
            } else {
                throw OpenFmod::FormatError("Neither key nor value is a valid GUID for entry: " + k);
            }
        }
        return entries;
    }
    throw OpenFmod::FormatError("Catalog JSON root must be an array or object");
}

// Takes `--key` and `--key-file`. A key file holds nothing but the key; one final
// line break is ignored.
bool readKeyOption(int argc, char** argv, int& i, std::string& key) {
    const std::string_view arg = argv[i];
    if (arg == "--key") {
        key = std::string(requireOptionValue(argc, argv, i, arg));
    } else if (arg == "--key-file") {
        key = readFile(utf8Path(requireOptionValue(argc, argv, i, arg)));
        if (!key.empty() && key.back() == '\n') key.pop_back();
        if (!key.empty() && key.back() == '\r') key.pop_back();
    } else {
        return false;
    }
    if (key.empty()) throw std::runtime_error("The sound bank key is empty");
    return true;
}

int cmdInspect(int argc, char** argv) {
    if (argc < 3) {
        printUsage();
        return 2;
    }
    std::string key;
    for (int i = 3; i < argc; ++i) {
        if (!readKeyOption(argc, argv, i, key)) {
            throw std::runtime_error("Unknown inspect option: " + std::string(argv[i]));
        }
    }
    std::string bytes = readFile(utf8Path(argv[2]));
    const bool isBank = bytes.substr(0, 4) == "RIFF";
    if (!key.empty() || !isBank) bytes = OpenFmod::Bank::DecryptSounds(bytes, key);
    std::cout << OpenFmod::Bank::InspectBank(bytes) << '\n';
    // The rest of an encrypted bank is plain, so report the sounds after printing it.
    bool encrypted = false;
    try { encrypted = isBank && OpenFmod::Bank::HasEncryptedSounds(bytes); }
    catch (const OpenFmod::FormatError&) {} // Damaged: the output says so.
    if (encrypted) throw std::runtime_error("A sound bank is encrypted or damaged: its key is needed (--key or --key-file)");
    return 0;
}

int cmdUnpack(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path inputPath = utf8Path(argv[2]);
    const fs::path outputDir = utf8Path(argv[3]);
    std::uint32_t targetRate = 48000;
    bool nativeRate = false;
    std::optional<std::size_t> onlyBank;
    std::optional<std::size_t> limit;
    std::string key;
    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (readKeyOption(argc, argv, i, key)) {
            continue;
        } else if (arg == "--native-rate") {
            nativeRate = true;
        } else if (arg == "--rate") {
            targetRate = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--rate");
            if (targetRate == 0) throw std::runtime_error("Sample rate must be positive");
            nativeRate = false;
        } else if (arg == "--bank") {
            onlyBank = parseStrictUnsigned<std::size_t>(requireOptionValue(argc, argv, i, arg), "--bank");
        } else if (arg == "--limit") {
            limit = parseStrictUnsigned<std::size_t>(requireOptionValue(argc, argv, i, arg), "--limit");
        } else {
            throw std::runtime_error("Unknown unpack option: " + std::string(arg));
        }
    }

    const std::string bytes = OpenFmod::Bank::DecryptSounds(readFile(inputPath), key);
    std::vector<OpenFmod::Sound::Bank> banks;
    if (bytes.size() >= 4 && bytes.substr(0, 4) == "FSB5") {
        banks.push_back(OpenFmod::Sound::ReadBank(bytes));
    } else {
        const auto container = OpenFmod::Bank::ReadContainer(bytes);
        const auto sources = OpenFmod::Bank::ReadSources(bytes, container);
        banks = sources.Banks;
    }

    fs::create_directories(outputDir);
    OpenFmod::Sound::Vorbis::SetupRegistry vorbisRegistry;

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"input\":" << jsonEscape(pathToUtf8(inputPath))
        << ",\"output_dir\":" << jsonEscape(pathToUtf8(outputDir))
        << ",\"files\":[";
    bool first = true;
    std::size_t writtenCount = 0;
    for (std::size_t b = 0; b < banks.size(); ++b) {
        if (onlyBank && b != *onlyBank) continue;
        const auto& bank = banks[b];
        for (std::size_t s = 0; s < bank.Samples.size(); ++s) {
            if (limit && writtenCount >= *limit) break;
            const auto& sample = bank.Samples[s];
            if (sample.Channels == 0 || sample.Rate == 0) {
                throw OpenFmod::FormatError("Sample has invalid zero channel count or sample rate");
            }
            auto pcm = OpenFmod::Sound::DecodeSample(bank, s, &vorbisRegistry);
            const std::uint32_t outRate = nativeRate ? sample.Rate : targetRate;
            if (!nativeRate && sample.Rate != targetRate) {
                const WavLayout checkLayout = validateWavLayout(0u, outRate, sample.Channels, 2u);
                const auto chCount = static_cast<std::size_t>(sample.Channels);
                const std::size_t srcFrames = pcm.size() / chCount;
                const std::uint32_t maxWavFrames =
                    (std::numeric_limits<std::uint32_t>::max() - 36u) / static_cast<std::uint32_t>(checkLayout.BlockAlign);
                const double expectedFrames = (static_cast<double>(srcFrames) * static_cast<double>(targetRate))
                    / static_cast<double>(sample.Rate);
                if (!std::isfinite(expectedFrames) || expectedFrames > static_cast<double>(maxWavFrames)) {
                    throw std::runtime_error("Resampled WAV output exceeds 4 GiB RIFF limit");
                }
                pcm = resampleLinear(pcm, sample.Channels, sample.Rate, targetRate);
            }
            std::ostringstream filename;
            filename.imbue(std::locale::classic());
            filename << "bank" << b << '_' << std::setw(3) << std::setfill('0') << s
                     << '_' << sanitizeName(sample.Name) << ".wav";
            const fs::path filePath = outputDir / utf8Path(filename.str());
            writeFile(filePath, encodeWavPcm16(pcm, outRate, sample.Channels));
            ++writtenCount;
            if (!first) out << ',';
            first = false;
            out << "{\"bank_index\":" << b
                << ",\"sample_index\":" << s
                << ",\"name\":" << jsonEscape(sample.Name)
                << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(bank.Codec))
                << ",\"source_rate\":" << sample.Rate
                << ",\"output_rate\":" << outRate
                << ",\"channels\":" << sample.Channels
                << ",\"frames\":" << (pcm.size() / static_cast<std::size_t>(sample.Channels))
                << ",\"path\":" << jsonEscape(pathToUtf8(filePath)) << '}';
        }
    }
    out << "]}";
    std::cout << out.str() << '\n';
    return 0;
}

int cmdPackFsb5(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path outputPath = utf8Path(argv[2]);
    std::string format = "pcm16";
    int quality = 30;
    std::vector<fs::path> inputs;
    bool endOfOptions = false;
    for (int i = 3; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (!endOfOptions && arg == "--") {
            endOfOptions = true;
        } else if (!endOfOptions && arg == "--format") {
            format = std::string(requireOptionValue(argc, argv, i, arg));
        } else if (!endOfOptions && arg == "--quality") {
            quality = parseStrictInt(requireOptionValue(argc, argv, i, arg), "--quality");
        } else if (!endOfOptions && arg.size() >= 2 && arg[0] == '-' && arg[1] == '-') {
            throw std::runtime_error("Unknown pack-fsb5 option: " + std::string(arg));
        } else {
            inputs.push_back(utf8Path(arg));
        }
    }
    if (inputs.empty()) throw std::runtime_error("pack-fsb5 requires at least one input WAV file");

    std::vector<OpenFmod::Sound::SampleInput> samples;
    samples.reserve(inputs.size());
    for (const auto& path : inputs) samples.push_back(readWav(path));

    std::string fsb;
    if (format == "pcm16") fsb = OpenFmod::Sound::WriteFsb5Pcm16(samples);
    else if (format == "float" || format == "pcmfloat") fsb = OpenFmod::Sound::WriteFsb5Float(samples);
    else if (format == "vorbis") fsb = OpenFmod::Sound::WriteFsb5Vorbis(samples, quality);
    else throw std::runtime_error("Unsupported --format (expected pcm16, float, or vorbis): " + format);

    const auto verified = OpenFmod::Sound::ReadBank(fsb);
    if (verified.Codec == static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::Vorbis)) {
        OpenFmod::Sound::Vorbis::SetupRegistry registry;
        for (std::size_t i = 0; i < verified.Samples.size(); ++i) {
            static_cast<void>(OpenFmod::Sound::DecodeSample(verified, i, &registry));
        }
    }
    writeFile(outputPath, fsb);

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"output\":" << jsonEscape(pathToUtf8(outputPath))
        << ",\"bytes\":" << fsb.size()
        << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(verified.Codec))
        << ",\"samples\":" << verified.Samples.size() << "}\n";
    std::cout << out.str();
    return 0;
}

int cmdPackStrings(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path inputJsonPath = utf8Path(argv[2]);
    const fs::path outputBankPath = utf8Path(argv[3]);
    std::uint32_t version = 140;
    OpenFmod::Bank::Guid bankId{};
    bool explicitBankGuid = false;
    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--version") {
            version = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--version");
        } else if (arg == "--bank-guid") {
            bankId = OpenFmod::Bank::ParseGuid(requireOptionValue(argc, argv, i, arg));
            explicitBankGuid = true;
        } else {
            throw std::runtime_error("Unknown pack-strings option: " + std::string(arg));
        }
    }

    const std::string jsonText = readFile(inputJsonPath);
    const auto entries = parseCatalogJson(jsonText);
    const std::string bankBytes = OpenFmod::Bank::WriteStringsBank(entries, bankId, version);

    // Round-trip verify via Studio::ReadProject.
    const auto project = OpenFmod::Studio::ReadProject(bankBytes);
    if (project.Version != version) {
        throw std::runtime_error("Strings bank round-trip version mismatch");
    }
    if (explicitBankGuid) {
        const bool isZero = std::all_of(bankId.begin(), bankId.end(), [](std::uint8_t b) { return b == 0u; });
        if (!isZero && project.Id != bankId) {
            throw std::runtime_error("Strings bank round-trip GUID mismatch");
        }
    }
    const auto& decoded = project.Catalog;
    if (decoded.size() != entries.size()) {
        throw std::runtime_error("Strings bank round-trip entry count mismatch");
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (decoded[i].Id != entries[i].Id || decoded[i].Path != entries[i].Path) {
            throw std::runtime_error("Strings bank round-trip entry mismatch at index " + std::to_string(i));
        }
    }

    writeFile(outputBankPath, bankBytes);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"input\":" << jsonEscape(pathToUtf8(inputJsonPath))
        << ",\"output\":" << jsonEscape(pathToUtf8(outputBankPath))
        << ",\"bytes\":" << bankBytes.size()
        << ",\"version\":" << version
        << ",\"entries\":" << decoded.size() << "}\n";
    std::cout << out.str();
    return 0;
}

int cmdPatchBank(int argc, char** argv) {
    if (argc != 6) {
        printUsage();
        return 2;
    }
    const fs::path inputBankPath = utf8Path(argv[2]);
    const std::size_t bankIndex = parseStrictUnsigned<std::size_t>(argv[3], "bank_index");
    const fs::path replacementFsbPath = utf8Path(argv[4]);
    const fs::path outputBankPath = utf8Path(argv[5]);

    const std::string bankBytes = readFile(inputBankPath);
    const std::string fsbBytes = readFile(replacementFsbPath);
    const std::string patched = OpenFmod::Bank::PatchBankSnd(bankBytes, bankIndex, fsbBytes);

    // Round-trip verify container, sources, and full sample decode of patched sub-bank.
    const auto container = OpenFmod::Bank::ReadContainer(patched);
    const auto sources = OpenFmod::Bank::ReadSources(patched, container);
    OpenFmod::Sound::Vorbis::SetupRegistry vorbisRegistry;
    const auto& patchedSubBank = sources.Banks.at(bankIndex);
    std::size_t totalDecodedFrames = 0;
    for (std::size_t s = 0; s < patchedSubBank.Samples.size(); ++s) {
        if (patchedSubBank.Samples[s].Channels == 0) {
            throw OpenFmod::FormatError("Patched sample has zero channel count");
        }
        const auto pcm = OpenFmod::Sound::DecodeSample(patchedSubBank, s, &vorbisRegistry);
        totalDecodedFrames += pcm.size() / static_cast<std::size_t>(patchedSubBank.Samples[s].Channels);
    }

    writeFile(outputBankPath, patched);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"input_bank\":" << jsonEscape(pathToUtf8(inputBankPath))
        << ",\"output_bank\":" << jsonEscape(pathToUtf8(outputBankPath))
        << ",\"bank_index\":" << bankIndex
        << ",\"bytes\":" << patched.size()
        << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(patchedSubBank.Codec))
        << ",\"samples\":" << patchedSubBank.Samples.size()
        << ",\"verified_frames\":" << totalDecodedFrames << "}\n";
    std::cout << out.str();
    return 0;
}

// ---- extract and rebuild ----

constexpr const char* kManifestName = "manifest.json";

const JsonParser::Value* findField(const JsonParser::Value& object, std::string_view name) {
    for (const auto& [key, value] : object.Obj) {
        if (key == name) return &value;
    }
    return nullptr;
}

const JsonParser::Value& requireField(const JsonParser::Value& object, const char* name, JsonParser::Value::Kind kind) {
    const auto* value = findField(object, name);
    if (!value || value->Type != kind) {
        throw OpenFmod::FormatError(std::string("Manifest field '") + name + "' is missing or has the wrong type");
    }
    return *value;
}

std::string hashAudio(const OpenFmod::Sound::SampleInput& audio) {
    // Hash what the file sounds like, so that saving it again unchanged, even with
    // other WAV chunks or a wider sample format, does not count as a change.
    std::string content;
    content.reserve(8 + audio.Samples.size() * 4);
    appendU32Le(content, audio.Rate);
    appendU32Le(content, audio.Channels);
    for (const float value : audio.Samples) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        appendU32Le(content, bits);
    }
    return OpenFmod::Binary::FormatHex(OpenFmod::Binary::Md5(content));
}

// A file name for the sample that is safe on every system and not in `used` yet.
std::string chooseFileName(const std::string& name, std::size_t index, std::set<std::string>& used) {
    std::string base = name.empty() ? "sound_" + std::to_string(index) : sanitizeName(name);
    constexpr std::size_t kMaxLength = 120;
    if (base.size() > kMaxLength) base.resize(kMaxLength);
    const auto lower = [](std::string text) {
        for (char& ch : text) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        return text;
    };
    static const std::set<std::string> kReserved{"con", "prn", "aux", "nul"};
    const std::string device = lower(base.substr(0, base.find('.')));
    const bool isPort = device.size() == 4 && (device.substr(0, 3) == "com" || device.substr(0, 3) == "lpt");
    if (base.front() == '.' || kReserved.count(device) || isPort) base.insert(base.begin(), '_');
    std::string result = base;
    for (std::size_t suffix = 2; !used.insert(lower(result)).second; ++suffix) {
        result = base + '_' + std::to_string(suffix);
    }
    return result + ".wav";
}

// The folder's file that a manifest names. Rejects anything outside the folder.
fs::path resolveInside(const fs::path& folder, const std::string& name) {
    const fs::path relative = utf8Path(name);
    bool inside = !relative.empty() && !relative.has_root_path()
        && std::find(relative.begin(), relative.end(), fs::path("..")) == relative.end();
    fs::path result;
    if (inside) {
        const fs::path root = fs::canonical(folder);
        result = fs::weakly_canonical(root / relative); // Follows links.
        inside = std::mismatch(root.begin(), root.end(), result.begin(), result.end()).first == root.end();
    }
    if (!inside) throw OpenFmod::FormatError("The manifest names a file outside its folder: " + name);
    return result;
}

void appendFloatJson(std::ostringstream& out, float value) {
    out << std::setprecision(std::numeric_limits<float>::max_digits10) << value;
}

int cmdExtract(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path inputPath = utf8Path(argv[2]);
    const fs::path folder = utf8Path(argv[3]);
    bool isFloat = false;
    bool force = false;
    std::string key;
    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (readKeyOption(argc, argv, i, key)) {
            continue;
        } else if (arg == "--format") {
            const auto format = requireOptionValue(argc, argv, i, arg);
            if (format != "pcm16" && format != "float") {
                throw std::runtime_error("Unsupported --format (expected pcm16 or float): " + std::string(format));
            }
            isFloat = format == "float";
        } else if (arg == "--force") {
            force = true;
        } else {
            throw std::runtime_error("Unknown extract option: " + std::string(arg));
        }
    }
    const fs::path manifestPath = folder / kManifestName;
    if (!force && fs::exists(manifestPath)) {
        throw std::runtime_error("The folder already holds an extracted bank; --force overwrites it: " + pathToUtf8(folder));
    }

    std::string bytes = readFile(inputPath);
    const std::string hash = OpenFmod::Binary::FormatHex(OpenFmod::Binary::Md5(bytes));
    const OpenFmod::Bank::SoundEditor editor(std::move(bytes), key);
    OpenFmod::Sound::Vorbis::SetupRegistry registry;
    std::size_t total = 0;

    std::ostringstream manifest;
    manifest.imbue(std::locale::classic());
    manifest << "{\n  \"format\": \"openfmod-bank-folder\",\n  \"version\": 1,\n  \"input\": "
        << jsonEscape(pathToUtf8(inputPath.filename()))
        << ",\n  \"input_md5\": " << jsonEscape(hash) << ",\n  \"banks\": [";
    for (std::size_t b = 0; b < editor.Count(); ++b) {
        const auto& bank = editor.Get(b);
        const std::string directory = "bank" + std::to_string(b);
        std::set<std::string> used;
        manifest << (b ? "," : "") << "\n    {\"index\": " << b << ", \"codec\": "
            << jsonEscape(OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(bank.GetCodec())))
            << ", \"samples\": [";
        for (std::size_t s = 0; s < bank.Count(); ++s) {
            const auto& sample = bank.Get(s);
            const std::string name = directory + '/' + chooseFileName(sample.Name, s, used);
            const auto pcm = OpenFmod::Sound::DecodeSample(sample, &registry);
            const fs::path path = folder / utf8Path(name);
            writeFile(path, isFloat ? encodeWavFloat32(pcm, sample.Rate, sample.Channels)
                                    : encodeWavPcm16(pcm, sample.Rate, sample.Channels));
            manifest << (s ? "," : "") << "\n      {\"index\": " << s
                << ", \"name\": " << jsonEscape(sample.Name)
                << ", \"file\": " << jsonEscape(name)
                << ", \"rate\": " << sample.Rate
                << ", \"channels\": " << sample.Channels
                << ", \"frames\": " << sample.Frames
                << ", \"peak\": ";
            if (const auto peak = bank.GetPeak(s)) appendFloatJson(manifest, *peak);
            else manifest << "null";
            manifest << ", \"loop\": ";
            if (sample.Repeat) {
                manifest << "{\"begin\": " << sample.Repeat->Begin << ", \"end\": " << sample.Repeat->End << '}';
            } else {
                manifest << "null";
            }
            manifest << ", \"cues\": [";
            for (std::size_t c = 0; c < sample.Cues.size(); ++c) {
                manifest << (c ? ", " : "") << "{\"frame\": " << sample.Cues[c].Frame
                    << ", \"name\": " << jsonEscape(sample.Cues[c].Name) << '}';
            }
            manifest << "], \"audio_md5\": " << jsonEscape(hashAudio(readWav(path))) << '}';
            ++total;
        }
        manifest << "\n    ]}";
    }
    manifest << "\n  ]\n}\n";
    // Written last: a folder with a manifest is complete.
    writeFile(manifestPath, manifest.str());

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"input\":" << jsonEscape(pathToUtf8(inputPath))
        << ",\"output_dir\":" << jsonEscape(pathToUtf8(folder))
        << ",\"manifest\":" << jsonEscape(pathToUtf8(manifestPath))
        << ",\"banks\":" << editor.Count()
        << ",\"samples\":" << total << "}\n";
    std::cout << out.str();
    return 0;
}

OpenFmod::Sound::CodecId parseSoundCodec(const std::string& name) {
    for (std::uint32_t codec = 1; codec <= static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::Opus); ++codec) {
        const auto id = static_cast<OpenFmod::Sound::CodecId>(codec);
        if (name != OpenFmod::Sound::CodecName(codec) && !(name == "float" && id == OpenFmod::Sound::CodecId::PcmFloat)) continue;
        if (OpenFmod::Sound::CanEncode(id)) return id;
        break;
    }
    throw std::runtime_error("Cannot encode codec (expected vorbis, pcm16, float, pcm8, pcm24, pcm32, or fadpcm): " + name);
}

struct RebuildOptions {
    std::optional<OpenFmod::Sound::CodecId> Codec;
    int Quality = 30;
    bool NoLoops = false;
    bool NoCues = false;
    bool NoNames = false;
    bool NoPeaks = false;
};

struct RebuildReport {
    std::size_t Kept = 0;
    std::size_t Edited = 0; // Metadata only.
    std::size_t Replaced = 0;
    std::size_t Added = 0;
    std::size_t Removed = 0;
    std::size_t Converted = 0;
    std::vector<std::string> Warnings;
};

// Bring one sample's name, loop, cues and peak to what the manifest says. A field
// that is not there, or equals `before`, leaves the sample alone.
bool applyMetadata(OpenFmod::Sound::BankEditor& bank, std::size_t index, const JsonParser::Value& entry,
                   const OpenFmod::Sound::Sample& before, std::optional<float> peakBefore, const RebuildOptions& options) {
    using Kind = JsonParser::Value::Kind;
    bool changed = false;
    std::string name = before.Name;
    if (const auto* field = findField(entry, "name")) {
        if (field->Type != Kind::String) throw OpenFmod::FormatError("Manifest field 'name' must be a string");
        name = field->Str;
    }
    if (options.NoNames) name.clear();
    if (name != before.Name) {
        bank.SetName(index, name);
        changed = true;
    }

    auto loop = before.Repeat;
    if (const auto* field = findField(entry, "loop")) {
        loop.reset();
        if (field->Type == Kind::Object) {
            loop = OpenFmod::Sound::Loop{jsonNumberToU32(requireField(*field, "begin", Kind::Number).NumVal, "begin"),
                jsonNumberToU32(requireField(*field, "end", Kind::Number).NumVal, "end")};
        } else if (field->Type != Kind::Null) {
            throw OpenFmod::FormatError("Manifest field 'loop' must be null or an object with 'begin' and 'end'");
        }
    }
    if (options.NoLoops) loop.reset();
    if (loop.has_value() != before.Repeat.has_value()
        || (loop && (loop->Begin != before.Repeat->Begin || loop->End != before.Repeat->End))) {
        bank.SetLoop(index, loop);
        changed = true;
    }

    auto cues = before.Cues;
    if (findField(entry, "cues")) {
        cues.clear();
        for (const auto& cue : requireField(entry, "cues", Kind::Array).Arr) {
            cues.push_back({jsonNumberToU32(requireField(cue, "frame", Kind::Number).NumVal, "frame"),
                requireField(cue, "name", Kind::String).Str});
        }
    }
    if (options.NoCues) cues.clear();
    if (!std::equal(cues.begin(), cues.end(), before.Cues.begin(), before.Cues.end(),
            [](const auto& a, const auto& b) { return a.Frame == b.Frame && a.Name == b.Name; })) {
        bank.SetCues(index, std::move(cues));
        changed = true;
    }

    auto peak = peakBefore;
    if (const auto* field = findField(entry, "peak")) {
        if (field->Type == Kind::Null) peak.reset();
        else peak = jsonNumberToFloat(requireField(entry, "peak", Kind::Number).NumVal, "peak");
    }
    if (options.NoPeaks) peak.reset();
    if (peak != peakBefore) {
        bank.SetPeak(index, peak);
        changed = true;
    }
    return changed;
}

// FMOD 2.1.7 and 2.2.33 both refuse to open such banks.
void warnAboutCodec(OpenFmod::Sound::CodecId codec, std::vector<std::string>& warnings) {
    using OpenFmod::Sound::CodecId;
    if (codec == CodecId::Vorbis || codec == CodecId::Pcm16 || codec == CodecId::Fadpcm) return;
    warnings.push_back(std::string("FMOD's own runtime does not open ")
        + OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(codec)) + " sound banks; use vorbis, fadpcm or pcm16 for a game that has it");
}

// Apply one manifest bank to `bank`, whose original state is `before` (null for a new bank).
void rebuildBank(OpenFmod::Sound::BankEditor& bank, const OpenFmod::Sound::BankEditor* before,
                 const JsonParser::Value& value, const fs::path& folder, const RebuildOptions& options, RebuildReport& report) {
    using Kind = JsonParser::Value::Kind;
    const auto& entries = requireField(value, "samples", Kind::Array).Arr;
    const std::size_t originalCount = before ? before->Count() : 0;
    std::vector<bool> present(originalCount, false);
    std::size_t next = 0;
    std::size_t existing = 0;
    for (const auto& entry : entries) {
        if (entry.Type != Kind::Object) throw OpenFmod::FormatError("Manifest samples must be objects");
        const auto* field = findField(entry, "index");
        if (!field || field->Type == Kind::Null) continue;
        const auto index = static_cast<std::size_t>(jsonNumberToU32(requireField(entry, "index", Kind::Number).NumVal, "index"));
        if (&entry - entries.data() != static_cast<std::ptrdiff_t>(existing) || index < next || index >= originalCount) {
            throw OpenFmod::FormatError("Manifest samples with an 'index' must keep their order and come before new ones, which have none");
        }
        present[index] = true;
        next = index + 1;
        ++existing;
    }

    std::size_t position = 0;
    for (std::size_t index = 0; index < originalCount; ++index) {
        if (!present[index]) continue;
        const auto& entry = entries[position++];
        const auto& original = before->Get(index);
        const auto audio = readWav(resolveInside(folder, requireField(entry, "file", Kind::String).Str));
        const auto* hash = findField(entry, "audio_md5");
        const bool replaced = !hash || hash->Type != Kind::String || hash->Str != hashAudio(audio);
        if (replaced) {
            bank.Replace(index, {audio.Rate, audio.Channels, audio.Samples});
            const auto& sample = bank.Get(index);
            if (std::uint64_t{sample.Frames} * original.Rate != std::uint64_t{original.Frames} * sample.Rate) {
                report.Warnings.push_back("Sample " + std::to_string(index) + " (" + original.Name + ") had "
                    + std::to_string(original.Frames) + " frames at " + std::to_string(original.Rate) + " Hz and has "
                    + std::to_string(sample.Frames) + " at " + std::to_string(sample.Rate)
                    + " Hz. Event timelines are not changed, so an event can cut it short or run on in silence");
            }
        }
        const bool edited = applyMetadata(bank, index, entry, original, before->GetPeak(index), options);
        if (replaced) ++report.Replaced;
        else if (bank.GetCodec() != before->GetCodec()) ++report.Converted;
        else if (edited) ++report.Edited;
        else ++report.Kept;
    }
    for (std::size_t index = originalCount; index-- > 0;) {
        if (present[index]) continue;
        bank.Remove(index);
        ++report.Removed;
    }
    for (; position < entries.size(); ++position) {
        const auto& entry = entries[position];
        auto audio = readWav(resolveInside(folder, requireField(entry, "file", Kind::String).Str));
        // The reader gives silence a peak of 1.
        if (std::all_of(audio.Samples.begin(), audio.Samples.end(), [](float v) { return v == 0.0f; })) audio.Peak = 0.0f;
        const auto index = bank.Add(audio);
        const auto added = bank.Get(index);
        applyMetadata(bank, index, entry, added, bank.GetPeak(index), options);
        ++report.Added;
    }
}

int cmdRebuild(int argc, char** argv) {
    if (argc < 5) {
        printUsage();
        return 2;
    }
    using Kind = JsonParser::Value::Kind;
    const fs::path inputPath = utf8Path(argv[2]);
    const fs::path folder = utf8Path(argv[3]);
    const fs::path outputPath = utf8Path(argv[4]);
    RebuildOptions options;
    std::string key;
    for (int i = 5; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (readKeyOption(argc, argv, i, key)) continue;
        else if (arg == "--format") options.Codec = parseSoundCodec(std::string(requireOptionValue(argc, argv, i, arg)));
        else if (arg == "--quality") options.Quality = parseStrictInt(requireOptionValue(argc, argv, i, arg), "--quality");
        else if (arg == "--no-loops") options.NoLoops = true;
        else if (arg == "--no-cues") options.NoCues = true;
        else if (arg == "--no-names") options.NoNames = true;
        else if (arg == "--no-peaks") options.NoPeaks = true;
        else throw std::runtime_error("Unknown rebuild option: " + std::string(arg));
    }
    if (fs::exists(outputPath) && fs::equivalent(inputPath, outputPath)) {
        throw std::runtime_error("The output would overwrite the original bank: " + pathToUtf8(outputPath));
    }

    const std::string manifestText = readFile(folder / kManifestName);
    const auto manifest = JsonParser(manifestText).Parse();
    if (requireField(manifest, "format", Kind::String).Str != "openfmod-bank-folder"
        || requireField(manifest, "version", Kind::Number).NumVal != 1.0) {
        throw OpenFmod::FormatError("Not a manifest of openfmod-bank extract");
    }
    const std::string bytes = readFile(inputPath);
    if (requireField(manifest, "input_md5", Kind::String).Str != OpenFmod::Binary::FormatHex(OpenFmod::Binary::Md5(bytes))) {
        throw OpenFmod::FormatError("The folder was extracted from another bank than " + pathToUtf8(inputPath));
    }

    const OpenFmod::Bank::SoundEditor before(bytes, key);
    auto editor = before;
    const auto& banks = requireField(manifest, "banks", Kind::Array).Arr;
    if (banks.size() < before.Count()) throw OpenFmod::FormatError("The manifest lacks a sound bank of the original");
    RebuildReport report;
    for (std::size_t b = 0; b < banks.size(); ++b) {
        const auto* index = findField(banks[b], "index");
        const bool isNew = !index || index->Type == Kind::Null;
        if (isNew != (b >= before.Count()) || (!isNew && (index->Type != Kind::Number || index->NumVal != static_cast<double>(b)))) {
            throw OpenFmod::FormatError("Manifest sound banks with an 'index' must keep their order and come before new ones, which have none");
        }
        const auto& codec = requireField(banks[b], "codec", Kind::String).Str;
        if (isNew) editor.Add(options.Codec ? *options.Codec : parseSoundCodec(codec));
        auto& bank = editor.Get(b);
        bank.Quality = options.Quality;
        if (options.Codec) bank.Convert(*options.Codec);
        else if (codec != OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(bank.GetCodec()))) bank.Convert(parseSoundCodec(codec));
        if (isNew || bank.GetCodec() != before.Get(b).GetCodec()) warnAboutCodec(bank.GetCodec(), report.Warnings);
        rebuildBank(bank, isNew ? nullptr : &before.Get(b), banks[b], folder, options, report);
    }

    const std::string output = editor.Write();

    // Verify the result: kept samples hold their original bytes, and the others decode.
    const OpenFmod::Bank::SoundEditor verified(output, key);
    OpenFmod::Sound::Vorbis::SetupRegistry registry;
    for (std::size_t b = 0; b < verified.Count(); ++b) {
        for (std::size_t s = 0; s < verified.Get(b).Count(); ++s) {
            const auto& sample = verified.Get(b).Get(s);
            const auto origin = editor.Get(b).GetOrigin(s);
            if (origin && before.Get(b).GetCodec() == editor.Get(b).GetCodec()
                && before.Get(b).Get(*origin).Data == sample.Data) continue;
            if (OpenFmod::Sound::DecodeSample(sample, &registry).size() != std::size_t{sample.Frames} * sample.Channels) {
                throw OpenFmod::FormatError("A rebuilt sample does not decode to its full length");
            }
        }
    }
    writeFile(outputPath, output);

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"input\":" << jsonEscape(pathToUtf8(inputPath))
        << ",\"output\":" << jsonEscape(pathToUtf8(outputPath))
        << ",\"bytes\":" << output.size()
        << ",\"identical\":" << (output == bytes ? "true" : "false")
        << ",\"banks\":" << verified.Count()
        << ",\"kept\":" << report.Kept
        << ",\"edited\":" << report.Edited
        << ",\"replaced\":" << report.Replaced
        << ",\"converted\":" << report.Converted
        << ",\"added\":" << report.Added
        << ",\"removed\":" << report.Removed
        << ",\"warnings\":[";
    for (std::size_t i = 0; i < report.Warnings.size(); ++i) {
        if (i) out << ',';
        out << jsonEscape(report.Warnings[i]);
        std::cerr << "openfmod-bank warning: " << report.Warnings[i] << '\n';
    }
    out << "]}\n";
    std::cout << out.str();
    return 0;
}

OpenFmod::Sound::CodecId parseCodecArg(const std::string& name) {
    if (name == "vorbis") return OpenFmod::Sound::CodecId::Vorbis;
    if (name == "pcm16") return OpenFmod::Sound::CodecId::Pcm16;
    if (name == "float" || name == "pcmfloat") return OpenFmod::Sound::CodecId::PcmFloat;
    throw std::runtime_error("Unsupported codec format (expected vorbis, pcm16, or float): " + name);
}

int cmdPackBank(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path manifestPath = utf8Path(argv[2]);
    const fs::path outputBankPath = utf8Path(argv[3]);
    std::optional<std::string> cliFormat;
    std::optional<int> cliQuality;
    std::optional<std::uint32_t> cliVersion;
    std::optional<OpenFmod::Bank::Guid> cliBankGuid;
    std::optional<OpenFmod::Bank::Guid> cliMasterBusGuid;
    bool cliNoMasterBusPath = false;

    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--format") {
            cliFormat = std::string(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--quality") {
            cliQuality = parseStrictInt(requireOptionValue(argc, argv, i, arg), "--quality");
        } else if (arg == "--version") {
            cliVersion = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--version");
        } else if (arg == "--bank-guid") {
            cliBankGuid = OpenFmod::Bank::ParseGuid(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--master-bus-guid") {
            cliMasterBusGuid = OpenFmod::Bank::ParseGuid(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--no-master-bus-path") {
            cliNoMasterBusPath = true;
        } else {
            throw std::runtime_error("Unknown pack-bank option: " + std::string(arg));
        }
    }

    const std::string jsonText = readFile(manifestPath);
    JsonParser parser(jsonText);
    const auto root = parser.Parse();
    if (root.Type != JsonParser::Value::Kind::Object) {
        throw OpenFmod::FormatError("pack-bank manifest root must be a JSON object");
    }

    OpenFmod::Bank::SimpleBankOptions options;
    const JsonParser::Value* eventsVal = nullptr;
    for (const auto& [k, v] : root.Obj) {
        if (k == "events") {
            eventsVal = &v;
        } else if (k == "codec") {
            if (v.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Manifest field 'codec' must be a string");
            }
            options.Codec = parseCodecArg(v.Str);
        } else if (k == "quality") {
            if (v.Type != JsonParser::Value::Kind::Number) {
                throw OpenFmod::FormatError("Manifest field 'quality' must be an integer");
            }
            options.VorbisQuality = jsonNumberToInt(v.NumVal, "quality");
        } else if (k == "version") {
            if (v.Type != JsonParser::Value::Kind::Number) {
                throw OpenFmod::FormatError("Manifest field 'version' must be an integer");
            }
            options.Version = jsonNumberToU32(v.NumVal, "version");
        } else if (k == "bank_guid") {
            if (v.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Manifest field 'bank_guid' must be a string");
            }
            options.BankId = OpenFmod::Bank::ParseGuid(v.Str);
        } else if (k == "master_bus_guid") {
            if (v.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Manifest field 'master_bus_guid' must be a string");
            }
            options.MasterBusId = OpenFmod::Bank::ParseGuid(v.Str);
        } else if (k == "include_master_bus_path") {
            if (v.Type != JsonParser::Value::Kind::Bool) {
                throw OpenFmod::FormatError("Manifest field 'include_master_bus_path' must be a boolean");
            }
            options.IncludeMasterBusPath = v.BoolVal;
        }
    }
    if (cliFormat) options.Codec = parseCodecArg(*cliFormat);
    if (cliQuality) options.VorbisQuality = *cliQuality;
    if (cliVersion) options.Version = *cliVersion;
    if (cliBankGuid) options.BankId = *cliBankGuid;
    if (cliMasterBusGuid) options.MasterBusId = cliMasterBusGuid;
    if (cliNoMasterBusPath) options.IncludeMasterBusPath = false;

    if (!eventsVal || eventsVal->Type != JsonParser::Value::Kind::Array || eventsVal->Arr.empty()) {
        throw OpenFmod::FormatError("pack-bank manifest requires non-empty 'events' array");
    }

    const fs::path baseDir = manifestPath.has_parent_path() ? manifestPath.parent_path() : fs::current_path();
    std::vector<OpenFmod::Bank::SimpleEventSpec> events;
    events.reserve(eventsVal->Arr.size());
    std::size_t totalSamples = 0;

    for (const auto& item : eventsVal->Arr) {
        if (item.Type != JsonParser::Value::Kind::Object) {
            throw OpenFmod::FormatError("pack-bank event entry must be an object");
        }
        OpenFmod::Bank::SimpleEventSpec spec;
        const JsonParser::Value* filesVal = nullptr;
        for (const auto& [k, v] : item.Obj) {
            if (k == "path") {
                if (v.Type != JsonParser::Value::Kind::String) {
                    throw OpenFmod::FormatError("Event field 'path' must be a string");
                }
                spec.Path = v.Str;
            } else if (k == "files") {
                filesVal = &v;
            } else if (k == "looped") {
                if (v.Type != JsonParser::Value::Kind::Bool) {
                    throw OpenFmod::FormatError("Event field 'looped' must be a boolean");
                }
                spec.Looped = v.BoolVal;
            } else if (k == "volume_db") {
                if (v.Type != JsonParser::Value::Kind::Number) {
                    throw OpenFmod::FormatError("Event field 'volume_db' must be a number");
                }
                spec.VolumeDecibels = jsonNumberToFloat(v.NumVal, "volume_db");
            } else if (k == "pitch_semitones") {
                if (v.Type != JsonParser::Value::Kind::Number) {
                    throw OpenFmod::FormatError("Event field 'pitch_semitones' must be a number");
                }
                spec.PitchSemitones = jsonNumberToFloat(v.NumVal, "pitch_semitones");
            }
        }
        if (spec.Path.empty() || !filesVal || filesVal->Type != JsonParser::Value::Kind::Array || filesVal->Arr.empty()) {
            throw OpenFmod::FormatError("Each pack-bank event requires 'path' and non-empty 'files' array");
        }
        for (const auto& fval : filesVal->Arr) {
            if (fval.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Event 'files' entries must be string paths");
            }
            fs::path p = utf8Path(fval.Str);
            if (!p.is_absolute() && !fs::exists(p) && fs::exists(baseDir / p)) {
                p = baseDir / p;
            }
            spec.Samples.push_back(readWav(p));
            ++totalSamples;
        }
        events.push_back(std::move(spec));
    }

    const std::string bankBytes = OpenFmod::Bank::WriteSimpleBank(events, options);

    // Round-trip verify by loading & rendering through Studio::System.
    OpenFmod::Studio::System system(48000, 1);
    system.SetMixBlock(0);
    const auto loadedId = system.LoadBank(bankBytes);
    for (const auto& ev : events) {
        const auto evId = system.FindId(ev.Path);
        auto inst = system.CreateInstance(evId);
        inst->Start();
        std::vector<float> probe(256 * 2);
        system.Render(probe.data(), 256);
        inst->Stop(true);
    }

    // A second bank takes this identity to load beside the first.
    std::optional<OpenFmod::Bank::Guid> masterBus = options.MasterBusId;
    if (!masterBus && options.IncludeMasterBusPath) masterBus = system.FindId("bus:/");

    writeFile(outputBankPath, bankBytes);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"output\":" << jsonEscape(pathToUtf8(outputBankPath))
        << ",\"bank_guid\":" << jsonEscape(OpenFmod::Bank::FormatGuid(loadedId));
    if (masterBus) out << ",\"master_bus_guid\":" << jsonEscape(OpenFmod::Bank::FormatGuid(*masterBus));
    out
        << ",\"bytes\":" << bankBytes.size()
        << ",\"version\":" << options.Version
        << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(options.Codec)))
        << ",\"events\":" << events.size()
        << ",\"samples\":" << totalSamples << "}\n";
    std::cout << out.str();
    return 0;
}

int cmdRender(int argc, char** argv) {
    std::vector<fs::path> bankPaths;
    std::string eventArg;
    fs::path outPath;
    double duration = 3.0;
    std::uint32_t seed = 1;
    std::uint32_t mixBlock = 0;
    std::uint32_t sampleRate = 48000;
    std::string wavFormat = "pcm16";
    std::vector<std::pair<std::string, float>> params;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--bank") {
            bankPaths.push_back(utf8Path(requireOptionValue(argc, argv, i, arg)));
        } else if (arg == "--event") {
            eventArg = std::string(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--out") {
            outPath = utf8Path(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--duration") {
            duration = parseStrictDouble(requireOptionValue(argc, argv, i, arg), "--duration");
        } else if (arg == "--seed") {
            seed = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--seed");
        } else if (arg == "--mix-block") {
            mixBlock = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--mix-block");
        } else if (arg == "--rate") {
            sampleRate = parseStrictUnsigned<std::uint32_t>(requireOptionValue(argc, argv, i, arg), "--rate");
        } else if (arg == "--format") {
            wavFormat = std::string(requireOptionValue(argc, argv, i, arg));
        } else if (arg == "--param") {
            const std::string_view kv = requireOptionValue(argc, argv, i, arg);
            const auto eq = kv.find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 >= kv.size()) {
                throw std::runtime_error("Expected --param name=value, got: " + std::string(kv));
            }
            params.emplace_back(std::string(kv.substr(0, eq)),
                                parseStrictFloat(kv.substr(eq + 1), "--param value"));
        } else {
            throw std::runtime_error("Unknown render option: " + std::string(arg));
        }
    }

    if (bankPaths.empty() || eventArg.empty() || outPath.empty()) {
        printUsage();
        return 2;
    }
    if (!std::isfinite(duration) || duration <= 0.0) throw std::runtime_error("Duration must be positive");
    if (!sampleRate) throw std::runtime_error("Sample rate must be positive");
    if (wavFormat != "pcm16" && wavFormat != "float") {
        throw std::runtime_error("Unsupported --format (expected pcm16 or float): " + wavFormat);
    }

    const std::uint32_t bytesPerSample = (wavFormat == "float") ? 4u : 2u;
    const std::uint32_t maxWavFrames = (std::numeric_limits<std::uint32_t>::max() - 36u) / (2u * bytesPerSample);
    const double maxSizeFrames = static_cast<double>(std::numeric_limits<std::size_t>::max() / 2u);
    const double exactFrames = duration * static_cast<double>(sampleRate);
    if (!std::isfinite(exactFrames) || exactFrames < 1.0
        || exactFrames > maxSizeFrames
        || exactFrames > static_cast<double>(maxWavFrames)) {
        throw std::runtime_error("Requested render duration exceeds supported frame/WAV limits");
    }
    const double roundedFrames = std::round(exactFrames);
    if (!std::isfinite(roundedFrames) || roundedFrames < 1.0
        || roundedFrames > static_cast<double>(maxWavFrames)) {
        throw std::runtime_error("Requested render duration exceeds supported frame/WAV limits");
    }
    const auto totalFrames = static_cast<std::size_t>(roundedFrames);
    if (totalFrames > std::numeric_limits<std::size_t>::max() / 2u) {
        throw std::runtime_error("Requested render frame count overflows buffer size");
    }
    static_cast<void>(validateWavLayout(totalFrames * 2u, sampleRate, 2u, bytesPerSample));

    OpenFmod::Studio::System system(sampleRate, seed);
    system.SetMixBlock(mixBlock);
    for (const auto& path : bankPaths) {
        system.LoadBank(readFile(path));
    }

    OpenFmod::Bank::Guid eventId{};
    if (const auto parsed = tryParseGuid(eventArg)) {
        eventId = *parsed;
    } else {
        eventId = system.FindId(eventArg);
    }

    auto instance = system.CreateInstance(eventId);

    for (const auto& [name, value] : params) {
        OpenFmod::Bank::Guid paramId{};
        bool found = false;
        if (const auto parsed = tryParseGuid(name)) {
            paramId = *parsed;
            found = true;
        } else {
            try {
                paramId = system.FindParameter(name);
                found = true;
            } catch (const OpenFmod::FormatError&) {
                for (const auto& p : system.GetContext().Resources.GetAll<OpenFmod::Studio::Parameter>()) {
                    if (p->Name == name) {
                        paramId = p->Id;
                        found = true;
                        break;
                    }
                }
            }
        }
        if (!found) throw OpenFmod::FormatError("Unknown parameter: " + name);
        bool applied = false;
        try {
            system.SetParameter(paramId, value, true);
            applied = true;
        } catch (const OpenFmod::FormatError&) {}
        try {
            instance->SetParameter(paramId, value);
            applied = true;
        } catch (const OpenFmod::FormatError&) {}
        if (!applied) throw OpenFmod::FormatError("Could not apply parameter: " + name);
    }

    instance->Start();

    std::vector<float> stereo(totalFrames * 2u, 0.0f);
    constexpr std::size_t kChunk = 512;
    std::size_t rendered = 0;
    while (rendered < totalFrames) {
        const std::size_t count = std::min(kChunk, totalFrames - rendered);
        system.Render(stereo.data() + rendered * 2u, count);
        rendered += count;
    }
    instance->Stop(true);

    double peak = 0.0;
    double sumSq = 0.0;
    bool allFinite = true;
    for (float s : stereo) {
        const double ds = static_cast<double>(s);
        if (!std::isfinite(ds)) {
            allFinite = false;
            continue;
        }
        const double a = std::fabs(ds);
        if (a > peak) peak = a;
        sumSq += a * a;
    }
    const double rms = allFinite
        ? std::sqrt(sumSq / static_cast<double>(stereo.size()))
        : std::numeric_limits<double>::quiet_NaN();
    const double peakDbfs = !allFinite
        ? std::numeric_limits<double>::quiet_NaN()
        : (peak > 1e-6 ? 20.0 * std::log10(peak) : -120.0);
    const double rmsDbfs = !std::isfinite(rms)
        ? std::numeric_limits<double>::quiet_NaN()
        : (rms > 1e-6 ? 20.0 * std::log10(rms) : -120.0);
    const bool clipped = !allFinite || peak > 1.0;

    if (wavFormat == "float") {
        writeFile(outPath, encodeWavFloat32(stereo, sampleRate, 2u));
    } else {
        writeFile(outPath, encodeWavPcm16(stereo, sampleRate, 2u));
    }

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(6)
        << "{\"event\":" << jsonEscape(eventArg)
        << ",\"event_guid\":" << jsonEscape(OpenFmod::Bank::FormatGuid(eventId))
        << ",\"out\":" << jsonEscape(pathToUtf8(outPath))
        << ",\"sample_rate\":" << sampleRate
        << ",\"channels\":2"
        << ",\"format\":" << jsonEscape(wavFormat)
        << ",\"frames\":" << totalFrames
        << ",\"duration_s\":";
    appendJsonDouble(out, static_cast<double>(totalFrames) / static_cast<double>(sampleRate));
    out << ",\"peak_dbfs\":";
    appendJsonDouble(out, peakDbfs);
    out << ",\"rms_dbfs\":";
    appendJsonDouble(out, rmsDbfs);
    out << ",\"clipped\":" << (clipped ? "true" : "false") << "}\n";
    std::cout << out.str();
    return 0;
}

// The files around a bank edit, shared by edit-bank and add-event.
struct BankEditFiles {
    fs::path Input;
    fs::path Output;
    fs::path Strings;
    fs::path StringsOutput;
    std::vector<fs::path> Others;

    bool Accept(std::string_view arg, int argc, char** argv, int& i) {
        if (arg == "--strings") Strings = utf8Path(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--strings-out") StringsOutput = utf8Path(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--with") Others.push_back(utf8Path(requireOptionValue(argc, argv, i, arg)));
        else return false;
        return true;
    }
};

int applyBankEdit(const BankEditFiles& files, std::string input, std::string_view operations) {
    if (files.Strings.empty() && !files.StringsOutput.empty()) {
        throw std::runtime_error("--strings-out needs --strings");
    }
    std::optional<OpenFmod::Bank::Document> strings;
    if (!files.Strings.empty()) strings.emplace(readFile(files.Strings));
    OpenFmod::Bank::DocumentEditor editor(OpenFmod::Bank::Document(std::move(input)), std::move(strings));
    const std::string results = OpenFmod::Bank::ApplyOperations(editor, operations);

    std::vector<std::string> others;
    for (const auto& path : files.Others) others.push_back(readFile(path));
    const std::string bank = editor.Save(std::vector<std::string_view>(others.begin(), others.end()));
    if (editor.HasStrings() && editor.HasChangedPaths() && files.StringsOutput.empty()) {
        throw std::runtime_error("The edit changes paths: give --strings-out");
    }
    const std::string names = files.StringsOutput.empty() ? std::string{} : editor.SaveStrings();
    writeFile(files.Output, bank);
    if (!files.StringsOutput.empty()) writeFile(files.StringsOutput, names);
    std::cout << "{\"output\":" << jsonEscape(pathToUtf8(files.Output))
        << ",\"bytes\":" << bank.size()
        << ",\"results\":" << results << "}\n";
    return 0;
}

int cmdExportProject(int argc, char** argv) {
    fs::path input;
    fs::path strings;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--strings") strings = utf8Path(requireOptionValue(argc, argv, i, arg));
        else if (input.empty()) input = utf8Path(arg);
        else throw std::runtime_error("Unknown export-project option: " + std::string(arg));
    }
    if (input.empty()) {
        printUsage();
        return 2;
    }
    const std::string bank = readFile(input);
    const std::string names = strings.empty() ? std::string{} : readFile(strings);
    std::cout << OpenFmod::Bank::ExportProject(bank, names) << '\n';
    return 0;
}

int cmdEditBank(int argc, char** argv) {
    BankEditFiles files;
    std::vector<fs::path> paths;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (files.Accept(arg, argc, argv, i)) continue;
        if (arg.substr(0, 2) == "--") throw std::runtime_error("Unknown edit-bank option: " + std::string(arg));
        paths.push_back(utf8Path(arg));
    }
    if (paths.size() != 3) {
        printUsage();
        return 2;
    }
    files.Input = paths[0];
    files.Output = paths[2];
    return applyBankEdit(files, readFile(files.Input), readFile(paths[1]));
}

// Adds a WAV to the bank as a new sample and returns its "bank:sample" index.
std::string addSample(std::string& bank, const fs::path& wav, const std::string& name, std::optional<std::size_t> soundBank, int quality) {
    OpenFmod::Bank::SoundEditor sounds(std::move(bank));
    std::size_t index = 0;
    if (soundBank) {
        index = *soundBank;
    } else {
        while (index < sounds.Count() && !OpenFmod::Sound::CanEncode(sounds.Get(index).GetCodec())) ++index;
        if (index == sounds.Count()) sounds.Add(OpenFmod::Sound::CodecId::Vorbis);
    }
    auto& target = sounds.Get(index);
    target.Quality = quality;
    auto audio = readWav(wav);
    if (!name.empty()) audio.Name = name;
    const auto sample = target.Add(audio);
    bank = sounds.Write();
    return std::to_string(index) + ':' + std::to_string(sample);
}

int cmdAddEvent(int argc, char** argv) {
    BankEditFiles files;
    std::vector<fs::path> paths;
    std::string eventPath;
    std::string sample;
    fs::path wav;
    std::string sampleName;
    std::optional<std::size_t> soundBank;
    int quality = 30;
    std::string output;
    std::string like;
    std::optional<double> volume;
    bool looped = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (files.Accept(arg, argc, argv, i)) continue;
        if (arg == "--path") eventPath = std::string(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--sample") sample = std::string(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--wav") wav = utf8Path(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--name") sampleName = std::string(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--sound-bank") soundBank = parseStrictUnsigned<std::size_t>(requireOptionValue(argc, argv, i, arg), "--sound-bank");
        else if (arg == "--quality") quality = parseStrictInt(requireOptionValue(argc, argv, i, arg), "--quality");
        else if (arg == "--output") output = std::string(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--like") like = std::string(requireOptionValue(argc, argv, i, arg));
        else if (arg == "--volume") volume = parseStrictDouble(requireOptionValue(argc, argv, i, arg), "--volume");
        else if (arg == "--looped") looped = true;
        else if (arg.substr(0, 2) == "--") throw std::runtime_error("Unknown add-event option: " + std::string(arg));
        else paths.push_back(utf8Path(arg));
    }
    if (paths.size() != 2 || eventPath.empty() || sample.empty() == wav.empty()) {
        printUsage();
        return 2;
    }
    files.Input = paths[0];
    files.Output = paths[1];
    std::string input = readFile(files.Input);
    if (!wav.empty()) sample = addSample(input, wav, sampleName, soundBank, quality);

    // A number, two of them with a colon, or a name.
    std::string wave;
    if (sample.find_first_not_of("0123456789:") == std::string::npos) {
        const auto colon = sample.find(':');
        const auto bankIndex = colon == std::string::npos ? 0u : parseStrictUnsigned<std::uint32_t>(sample.substr(0, colon), "--sample");
        const auto sampleIndex = parseStrictUnsigned<std::uint32_t>(colon == std::string::npos ? sample : sample.substr(colon + 1), "--sample");
        wave = "{\"bank\":" + std::to_string(bankIndex) + ",\"sample\":" + std::to_string(sampleIndex) + '}';
    } else {
        wave = "{\"sample\":" + jsonEscape(sample) + '}';
    }
    std::ostringstream instrument;
    instrument.imbue(std::locale::classic());
    instrument << "\"wave\":" << wave;
    if (volume) instrument << ",\"volume_db\":" << *volume;

    std::string operations;
    if (like.empty()) {
        operations = "[{\"op\":\"add-event\",\"path\":" + jsonEscape(eventPath)
            + (output.empty() ? std::string{} : ",\"output\":" + jsonEscape(output))
            + ",\"looped\":" + (looped ? "true" : "false")
            + ",\"instrument\":{" + instrument.str() + "}}]";
    } else {
        // Keep the template's mix, limits and distances; only its sound goes.
        operations = "[{\"op\":\"clone-event\",\"as\":\"event\",\"event\":" + jsonEscape(like) + ",\"path\":" + jsonEscape(eventPath) + "},"
            "{\"op\":\"clear-timeline\",\"event\":\"$event\"},"
            "{\"op\":\"add-instrument\",\"as\":\"instrument\",\"event\":\"$event\"," + instrument.str() + (looped ? ",\"loop_count\":-1}" : "}");
        if (looped) operations += ",{\"op\":\"loop-instrument\",\"event\":\"$event\",\"instrument\":\"$instrument\"}";
        if (!output.empty()) operations += ",{\"op\":\"set-event\",\"event\":\"$event\",\"output\":" + jsonEscape(output) + '}';
        operations += ']';
    }
    return applyBankEdit(files, std::move(input), operations);
}
}

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            printUsage();
            return 2;
        }
        const std::string command = argv[1];
        if (command == "inspect") return cmdInspect(argc, argv);
        if (command == "unpack") return cmdUnpack(argc, argv);
        if (command == "extract") return cmdExtract(argc, argv);
        if (command == "rebuild") return cmdRebuild(argc, argv);
        if (command == "pack-fsb5") return cmdPackFsb5(argc, argv);
        if (command == "pack-strings") return cmdPackStrings(argc, argv);
        if (command == "pack-bank") return cmdPackBank(argc, argv);
        if (command == "patch-bank") return cmdPatchBank(argc, argv);
        if (command == "render") return cmdRender(argc, argv);
        if (command == "export-project") return cmdExportProject(argc, argv);
        if (command == "edit-bank") return cmdEditBank(argc, argv);
        if (command == "add-event") return cmdAddEvent(argc, argv);
        printUsage();
        return 2;
    } catch (const std::exception& err) {
        std::cerr << "openfmod-bank error: " << err.what() << '\n';
        return 1;
    }
}
