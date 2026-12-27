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
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open file for reading: " + path.string());
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void writeFile(const fs::path& path, std::string_view bytes) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot open file for writing: " + path.string());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("Failed writing file: " + path.string());
}

std::string jsonEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (unsigned char ch : text) {
        switch (ch) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (ch < 0x20u) {
                std::ostringstream hex;
                hex << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(ch);
                out.append(hex.str());
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string sanitizeName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char ch : name) {
        if (std::isalnum(ch) || ch == '_' || ch == '-' || ch == '.') out.push_back(static_cast<char>(ch));
        else if (ch == ' ' || ch == '/' || ch == '\\') out.push_back('_');
    }
    if (out.empty()) out = "sample";
    return out;
}

void appendU16Le(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void appendU32Le(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<char>((v >> 16) & 0xFFu));
    out.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

std::vector<float> resampleLinear(const std::vector<float>& input, std::uint32_t channels,
                                  std::uint32_t srcRate, std::uint32_t dstRate) {
    if (srcRate == dstRate || input.empty()) return input;
    const std::size_t srcFrames = input.size() / channels;
    if (srcFrames == 0) return {};
    const std::size_t dstFrames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(static_cast<double>(srcFrames) * dstRate / srcRate)));
    std::vector<float> out(dstFrames * channels);
    const double step = static_cast<double>(srcRate) / static_cast<double>(dstRate);
    for (std::size_t frame = 0; frame < dstFrames; ++frame) {
        const double pos = frame * step;
        const std::size_t i0 = std::min(static_cast<std::size_t>(pos), srcFrames - 1);
        const std::size_t i1 = std::min(i0 + 1, srcFrames - 1);
        const float frac = static_cast<float>(pos - static_cast<double>(i0));
        for (std::size_t ch = 0; ch < channels; ++ch) {
            const float a = input[i0 * channels + ch];
            const float b = input[i1 * channels + ch];
            out[frame * channels + ch] = a + (b - a) * frac;
        }
    }
    return out;
}

std::string encodeWavPcm16(const std::vector<float>& samples, std::uint32_t rate, std::uint32_t channels) {
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * 2);
    const std::uint32_t byteRate = rate * channels * 2;
    const std::uint16_t blockAlign = static_cast<std::uint16_t>(channels * 2);
    std::string out;
    out.reserve(44 + dataBytes);
    out.append("RIFF", 4);
    appendU32Le(out, 36 + dataBytes);
    out.append("WAVE", 4);
    out.append("fmt ", 4);
    appendU32Le(out, 16);
    appendU16Le(out, 1); // PCM
    appendU16Le(out, static_cast<std::uint16_t>(channels));
    appendU32Le(out, rate);
    appendU32Le(out, byteRate);
    appendU16Le(out, blockAlign);
    appendU16Le(out, 16);
    out.append("data", 4);
    appendU32Le(out, dataBytes);
    for (float v : samples) {
        const float clamped = std::clamp(std::isfinite(v) ? v : 0.0f, -1.0f, 1.0f);
        const long rounded = std::lround(static_cast<double>(clamped) * 32767.0);
        const auto s16 = static_cast<std::int16_t>(std::clamp<long>(rounded, -32768L, 32767L));
        appendU16Le(out, static_cast<std::uint16_t>(s16));
    }
    return out;
}

std::string encodeWavFloat32(const std::vector<float>& samples, std::uint32_t rate, std::uint32_t channels) {
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * 4);
    const std::uint32_t byteRate = rate * channels * 4;
    const std::uint16_t blockAlign = static_cast<std::uint16_t>(channels * 4);
    std::string out;
    out.reserve(44 + dataBytes);
    out.append("RIFF", 4);
    appendU32Le(out, 36 + dataBytes);
    out.append("WAVE", 4);
    out.append("fmt ", 4);
    appendU32Le(out, 16);
    appendU16Le(out, 3); // IEEE float
    appendU16Le(out, static_cast<std::uint16_t>(channels));
    appendU32Le(out, rate);
    appendU32Le(out, byteRate);
    appendU16Le(out, blockAlign);
    appendU16Le(out, 32);
    out.append("data", 4);
    appendU32Le(out, dataBytes);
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
    if (reader.Read(4) != "RIFF") throw OpenFmod::FormatError("Expected RIFF WAV file: " + path.string());
    static_cast<void>(reader.Unsigned(4));
    if (reader.Read(4) != "WAVE") throw OpenFmod::FormatError("Expected WAVE header: " + path.string());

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
        if (size & 1u) {
            if (reader.Remaining()) static_cast<void>(reader.Read(1));
        }
        if (id == "fmt ") {
            OpenFmod::Binary::Reader fmt(payload);
            audioFormat = static_cast<std::uint16_t>(fmt.Unsigned(2));
            channels = static_cast<std::uint16_t>(fmt.Unsigned(2));
            sampleRate = static_cast<std::uint32_t>(fmt.Unsigned(4));
            static_cast<void>(fmt.Unsigned(4)); // byteRate
            static_cast<void>(fmt.Unsigned(2)); // blockAlign
            bitsPerSample = static_cast<std::uint16_t>(fmt.Unsigned(2));
            if (audioFormat == 0xFFFE && fmt.Remaining() >= 24) {
                static_cast<void>(fmt.Unsigned(2)); // cbSize
                static_cast<void>(fmt.Unsigned(2)); // validBitsPerSample
                static_cast<void>(fmt.Unsigned(4)); // channelMask
                audioFormat = static_cast<std::uint16_t>(fmt.Unsigned(2)); // subformat low 16 bits
            }
            haveFmt = true;
        } else if (id == "data") {
            dataChunk = payload;
            haveData = true;
        }
    }

    if (!haveFmt || !haveData || !channels || !sampleRate) {
        throw OpenFmod::FormatError("Incomplete WAV file: " + path.string());
    }

    OpenFmod::Sound::SampleInput result;
    result.Name = path.stem().string();
    result.Rate = sampleRate;
    result.Channels = channels;

    const auto* src = reinterpret_cast<const unsigned char*>(dataChunk.data());
    if (audioFormat == 1 && bitsPerSample == 8) {
        result.Samples.resize(dataChunk.size());
        for (std::size_t i = 0; i < dataChunk.size(); ++i) {
            result.Samples[i] = (static_cast<int>(src[i]) - 128) / 128.0f;
        }
    } else if (audioFormat == 1 && bitsPerSample == 16) {
        const std::size_t n = dataChunk.size() / 2;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto s = static_cast<std::int16_t>(
                static_cast<std::uint16_t>(src[i * 2]) | (static_cast<std::uint16_t>(src[i * 2 + 1]) << 8));
            result.Samples[i] = static_cast<float>(s) / 32768.0f;
        }
    } else if (audioFormat == 1 && bitsPerSample == 24) {
        const std::size_t n = dataChunk.size() / 3;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::uint32_t v = static_cast<std::uint32_t>(src[i * 3])
                | (static_cast<std::uint32_t>(src[i * 3 + 1]) << 8)
                | (static_cast<std::uint32_t>(src[i * 3 + 2]) << 16);
            if (v & 0x800000u) v |= 0xFF000000u;
            result.Samples[i] = static_cast<float>(static_cast<std::int32_t>(v)) / 8388608.0f;
        }
    } else if (audioFormat == 1 && bitsPerSample == 32) {
        const std::size_t n = dataChunk.size() / 4;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t u = static_cast<std::uint32_t>(src[i * 4])
                | (static_cast<std::uint32_t>(src[i * 4 + 1]) << 8)
                | (static_cast<std::uint32_t>(src[i * 4 + 2]) << 16)
                | (static_cast<std::uint32_t>(src[i * 4 + 3]) << 24);
            result.Samples[i] = static_cast<float>(static_cast<double>(static_cast<std::int32_t>(u)) / 2147483648.0);
        }
    } else if (audioFormat == 3 && bitsPerSample == 32) {
        const std::size_t n = dataChunk.size() / 4;
        result.Samples.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t u = static_cast<std::uint32_t>(src[i * 4])
                | (static_cast<std::uint32_t>(src[i * 4 + 1]) << 8)
                | (static_cast<std::uint32_t>(src[i * 4 + 2]) << 16)
                | (static_cast<std::uint32_t>(src[i * 4 + 3]) << 24);
            float f = 0.0f;
            std::memcpy(&f, &u, sizeof(f));
            result.Samples[i] = f;
        }
    } else {
        throw OpenFmod::FormatError("Unsupported WAV format=" + std::to_string(audioFormat)
            + " bits=" + std::to_string(bitsPerSample) + " in " + path.string());
    }

    const std::size_t frames = result.Samples.size() / channels;
    result.Samples.resize(frames * channels);
    float peak = 0.0f;
    for (float v : result.Samples) peak = std::max(peak, std::fabs(v));
    result.Peak = peak > 0.0f ? peak : 1.0f;
    return result;
}

void printUsage() {
    std::cerr
        << "Usage:\n"
        << "  openfmod-bank inspect <input.bank|input.strings.bank|input.fsb>\n"
        << "  openfmod-bank unpack <input.bank|input.fsb> <output_dir> [--rate 48000 | --native-rate] [--bank <idx>] [--limit <n>]\n"
        << "  openfmod-bank pack-fsb5 <output.fsb> [--format pcm16|float|vorbis] [--quality 30] <input1.wav> [input2.wav ...]\n"
        << "  openfmod-bank pack-strings <input.json> <output.strings.bank> [--version 140] [--bank-guid {guid}]\n"
        << "  openfmod-bank pack-bank <manifest.json> <output.bank> [--format vorbis|pcm16|float] [--quality 30] [--version 143] [--bank-guid {guid}]\n"
        << "  openfmod-bank patch-bank <input.bank> <bank_index> <replacement.fsb> <output.bank>\n"
        << "  openfmod-bank render --bank <b1.bank> [--bank <b2.bank> ...] --event <event:/...|{guid}> --out <out.wav> [--duration 3.0] [--param name=value ...] [--seed 1] [--mix-block 0] [--rate 48000] [--format pcm16|float]\n";
}

// Minimal strict JSON parser for `pack-strings` and `pack-bank` inputs.
class JsonParser {
public:
    explicit JsonParser(std::string_view src) : s(src) {}

    struct Value {
        enum class Kind { Null, Bool, Number, String, Array, Object } Type = Kind::Null;
        bool BoolVal = false;
        double NumVal = 0.0;
        std::string Str;
        std::vector<Value> Arr;
        std::vector<std::pair<std::string, Value>> Obj;
    };

    Value Parse() {
        skipWs();
        Value v = parseValue();
        skipWs();
        if (pos != s.size()) throw OpenFmod::FormatError("Unexpected trailing JSON data");
        return v;
    }

private:
    std::string_view s;
    std::size_t pos{};

    void skipWs() {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    }

    char peek() const {
        if (pos >= s.size()) throw OpenFmod::FormatError("Unexpected end of JSON");
        return s[pos];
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
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            const std::size_t start = pos;
            while (pos < s.size()) {
                const char ch = s[pos];
                if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '-' || ch == '+' || ch == '.'
                    || ch == 'e' || ch == 'E') {
                    ++pos;
                } else {
                    break;
                }
            }
            Value v;
            v.Type = Value::Kind::Number;
            v.NumVal = std::stod(std::string(s.substr(start, pos - start)));
            return v;
        }
        throw OpenFmod::FormatError(std::string("Unexpected JSON character: ") + c);
    }

    std::string parseString() {
        if (peek() != '"') throw OpenFmod::FormatError("Expected JSON string");
        ++pos;
        std::string out;
        while (pos < s.size()) {
            const char c = s[pos++];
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
                if (pos + 4 > s.size()) throw OpenFmod::FormatError("Invalid \\u escape");
                unsigned code = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = s[pos++];
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                    else throw OpenFmod::FormatError("Invalid hex in \\u escape");
                }
                if (code < 0x80u) {
                    out.push_back(static_cast<char>(code));
                } else if (code < 0x800u) {
                    out.push_back(static_cast<char>(0xC0u | (code >> 6)));
                    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                } else {
                    out.push_back(static_cast<char>(0xE0u | (code >> 12)));
                    out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                }
                break;
            }
            default:
                throw OpenFmod::FormatError(std::string("Invalid JSON escape: \\") + esc);
            }
        }
        throw OpenFmod::FormatError("Unterminated JSON string");
    }

    Value parseArray() {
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
            v.Obj.emplace_back(std::move(key), parseValue());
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

int cmdInspect(int argc, char** argv) {
    if (argc != 3) {
        printUsage();
        return 2;
    }
    const std::string bytes = readFile(argv[2]);
    std::cout << OpenFmod::Bank::InspectBank(bytes) << '\n';
    return 0;
}

int cmdUnpack(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path inputPath = argv[2];
    const fs::path outputDir = argv[3];
    std::uint32_t targetRate = 48000;
    bool nativeRate = false;
    std::optional<std::size_t> onlyBank;
    std::optional<std::size_t> limit;
    for (int i = 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--native-rate") {
            nativeRate = true;
        } else if (arg == "--rate" && i + 1 < argc) {
            targetRate = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            nativeRate = false;
        } else if (arg == "--bank" && i + 1 < argc) {
            onlyBank = std::stoull(argv[++i]);
        } else if (arg == "--limit" && i + 1 < argc) {
            limit = std::stoull(argv[++i]);
        } else {
            throw std::runtime_error("Unknown unpack option: " + arg);
        }
    }

    const std::string bytes = readFile(inputPath);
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
    out << "{\"input\":" << jsonEscape(inputPath.string())
        << ",\"output_dir\":" << jsonEscape(outputDir.string())
        << ",\"files\":[";
    bool first = true;
    std::size_t writtenCount = 0;
    for (std::size_t b = 0; b < banks.size(); ++b) {
        if (onlyBank && b != *onlyBank) continue;
        const auto& bank = banks[b];
        for (std::size_t s = 0; s < bank.Samples.size(); ++s) {
            if (limit && writtenCount >= *limit) break;
            const auto& sample = bank.Samples[s];
            auto pcm = OpenFmod::Sound::DecodeSample(bank, s, &vorbisRegistry);
            const std::uint32_t outRate = nativeRate ? sample.Rate : targetRate;
            if (!nativeRate && sample.Rate != targetRate) {
                pcm = resampleLinear(pcm, sample.Channels, sample.Rate, targetRate);
            }
            std::ostringstream filename;
            filename << "bank" << b << '_' << std::setw(3) << std::setfill('0') << s
                     << '_' << sanitizeName(sample.Name) << ".wav";
            const fs::path filePath = outputDir / filename.str();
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
                << ",\"frames\":" << (pcm.size() / sample.Channels)
                << ",\"path\":" << jsonEscape(filePath.string()) << '}';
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
    const fs::path outputPath = argv[2];
    std::string format = "pcm16";
    int quality = 30;
    std::vector<fs::path> inputs;
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--format" && i + 1 < argc) {
            format = argv[++i];
        } else if (arg == "--quality" && i + 1 < argc) {
            quality = std::stoi(argv[++i]);
        } else {
            inputs.emplace_back(arg);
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

    std::cout << "{\"output\":" << jsonEscape(outputPath.string())
              << ",\"bytes\":" << fsb.size()
              << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(verified.Codec))
              << ",\"samples\":" << verified.Samples.size() << "}\n";
    return 0;
}

int cmdPackStrings(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 2;
    }
    const fs::path inputJsonPath = argv[2];
    const fs::path outputBankPath = argv[3];
    std::uint32_t version = 140;
    OpenFmod::Bank::Guid bankId{};
    for (int i = 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--version" && i + 1 < argc) {
            version = static_cast<std::uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--bank-guid" && i + 1 < argc) {
            bankId = OpenFmod::Bank::ParseGuid(argv[++i]);
        } else {
            throw std::runtime_error("Unknown pack-strings option: " + arg);
        }
    }

    const std::string jsonText = readFile(inputJsonPath);
    const auto entries = parseCatalogJson(jsonText);
    const std::string bankBytes = OpenFmod::Bank::WriteStringsBank(entries, bankId, version);

    // Round-trip verify via ReadContainer + ReadCatalog.
    const auto container = OpenFmod::Bank::ReadContainer(bankBytes);
    const auto& proj = container.Require("LIST", "PROJ");
    const auto stdt = proj.Require("STDT").Data(bankBytes);
    const auto decoded = OpenFmod::Bank::ReadCatalog(stdt);
    if (decoded.size() != entries.size()) {
        throw std::runtime_error("Strings bank round-trip entry count mismatch");
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (decoded[i].Id != entries[i].Id || decoded[i].Path != entries[i].Path) {
            throw std::runtime_error("Strings bank round-trip entry mismatch at index " + std::to_string(i));
        }
    }

    writeFile(outputBankPath, bankBytes);
    std::cout << "{\"input\":" << jsonEscape(inputJsonPath.string())
              << ",\"output\":" << jsonEscape(outputBankPath.string())
              << ",\"bytes\":" << bankBytes.size()
              << ",\"version\":" << version
              << ",\"entries\":" << decoded.size() << "}\n";
    return 0;
}

int cmdPatchBank(int argc, char** argv) {
    if (argc != 6) {
        printUsage();
        return 2;
    }
    const fs::path inputBankPath = argv[2];
    const std::size_t bankIndex = std::stoull(argv[3]);
    const fs::path replacementFsbPath = argv[4];
    const fs::path outputBankPath = argv[5];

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
        const auto pcm = OpenFmod::Sound::DecodeSample(patchedSubBank, s, &vorbisRegistry);
        totalDecodedFrames += pcm.size() / patchedSubBank.Samples[s].Channels;
    }

    writeFile(outputBankPath, patched);
    std::cout << "{\"input_bank\":" << jsonEscape(inputBankPath.string())
              << ",\"output_bank\":" << jsonEscape(outputBankPath.string())
              << ",\"bank_index\":" << bankIndex
              << ",\"bytes\":" << patched.size()
              << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(patchedSubBank.Codec))
              << ",\"samples\":" << patchedSubBank.Samples.size()
              << ",\"verified_frames\":" << totalDecodedFrames << "}\n";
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
    const fs::path manifestPath = argv[2];
    const fs::path outputBankPath = argv[3];
    std::optional<std::string> cliFormat;
    std::optional<int> cliQuality;
    std::optional<std::uint32_t> cliVersion;
    std::optional<OpenFmod::Bank::Guid> cliBankGuid;

    for (int i = 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--format" && i + 1 < argc) cliFormat = argv[++i];
        else if (arg == "--quality" && i + 1 < argc) cliQuality = std::stoi(argv[++i]);
        else if (arg == "--version" && i + 1 < argc) cliVersion = static_cast<std::uint32_t>(std::stoul(argv[++i]));
        else if (arg == "--bank-guid" && i + 1 < argc) cliBankGuid = OpenFmod::Bank::ParseGuid(argv[++i]);
        else throw std::runtime_error("Unknown pack-bank option: " + arg);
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
        if (k == "events") eventsVal = &v;
        else if (k == "codec" && v.Type == JsonParser::Value::Kind::String) options.Codec = parseCodecArg(v.Str);
        else if (k == "quality" && v.Type == JsonParser::Value::Kind::Number) options.VorbisQuality = static_cast<int>(v.NumVal);
        else if (k == "version" && v.Type == JsonParser::Value::Kind::Number) options.Version = static_cast<std::uint32_t>(v.NumVal);
        else if (k == "bank_guid" && v.Type == JsonParser::Value::Kind::String) options.BankId = OpenFmod::Bank::ParseGuid(v.Str);
    }
    if (cliFormat) options.Codec = parseCodecArg(*cliFormat);
    if (cliQuality) options.VorbisQuality = *cliQuality;
    if (cliVersion) options.Version = *cliVersion;
    if (cliBankGuid) options.BankId = *cliBankGuid;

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
            if (k == "path" && v.Type == JsonParser::Value::Kind::String) spec.Path = v.Str;
            else if (k == "files") filesVal = &v;
            else if (k == "looped" && v.Type == JsonParser::Value::Kind::Bool) spec.Looped = v.BoolVal;
            else if (k == "volume_db" && v.Type == JsonParser::Value::Kind::Number) spec.VolumeDecibels = static_cast<float>(v.NumVal);
            else if (k == "pitch_semitones" && v.Type == JsonParser::Value::Kind::Number) spec.PitchSemitones = static_cast<float>(v.NumVal);
        }
        if (spec.Path.empty() || !filesVal || filesVal->Type != JsonParser::Value::Kind::Array || filesVal->Arr.empty()) {
            throw OpenFmod::FormatError("Each pack-bank event requires 'path' and non-empty 'files' array");
        }
        for (const auto& fval : filesVal->Arr) {
            if (fval.Type != JsonParser::Value::Kind::String) {
                throw OpenFmod::FormatError("Event 'files' entries must be string paths");
            }
            fs::path p(fval.Str);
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

    writeFile(outputBankPath, bankBytes);
    std::cout << "{\"output\":" << jsonEscape(outputBankPath.string())
              << ",\"bank_guid\":" << jsonEscape(OpenFmod::Bank::FormatGuid(loadedId))
              << ",\"bytes\":" << bankBytes.size()
              << ",\"version\":" << options.Version
              << ",\"codec\":" << jsonEscape(OpenFmod::Sound::CodecName(static_cast<std::uint32_t>(options.Codec)))
              << ",\"events\":" << events.size()
              << ",\"samples\":" << totalSamples << "}\n";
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
        const std::string arg = argv[i];
        if (arg == "--bank" && i + 1 < argc) bankPaths.emplace_back(argv[++i]);
        else if (arg == "--event" && i + 1 < argc) eventArg = argv[++i];
        else if (arg == "--out" && i + 1 < argc) outPath = argv[++i];
        else if (arg == "--duration" && i + 1 < argc) duration = std::stod(argv[++i]);
        else if (arg == "--seed" && i + 1 < argc) seed = static_cast<std::uint32_t>(std::stoul(argv[++i]));
        else if (arg == "--mix-block" && i + 1 < argc) mixBlock = static_cast<std::uint32_t>(std::stoul(argv[++i]));
        else if (arg == "--rate" && i + 1 < argc) sampleRate = static_cast<std::uint32_t>(std::stoul(argv[++i]));
        else if (arg == "--format" && i + 1 < argc) wavFormat = argv[++i];
        else if (arg == "--param" && i + 1 < argc) {
            const std::string kv = argv[++i];
            const auto eq = kv.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= kv.size()) {
                throw std::runtime_error("Expected --param name=value, got: " + kv);
            }
            params.emplace_back(kv.substr(0, eq), std::stof(kv.substr(eq + 1)));
        } else {
            throw std::runtime_error("Unknown render option: " + arg);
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

    const std::size_t totalFrames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(duration * static_cast<double>(sampleRate))));
    std::vector<float> stereo(totalFrames * 2, 0.0f);
    constexpr std::size_t kChunk = 512;
    std::size_t rendered = 0;
    while (rendered < totalFrames) {
        const std::size_t count = std::min(kChunk, totalFrames - rendered);
        system.Render(stereo.data() + rendered * 2, count);
        rendered += count;
    }
    instance->Stop(true);

    double peak = 0.0;
    double sumSq = 0.0;
    for (float s : stereo) {
        const double a = std::fabs(static_cast<double>(s));
        if (a > peak) peak = a;
        sumSq += a * a;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(stereo.size()));
    const double peakDbfs = peak > 1e-6 ? 20.0 * std::log10(peak) : -120.0;
    const double rmsDbfs = rms > 1e-6 ? 20.0 * std::log10(rms) : -120.0;
    const bool clipped = peak > 1.0;

    if (wavFormat == "float") {
        writeFile(outPath, encodeWavFloat32(stereo, sampleRate, 2));
    } else {
        writeFile(outPath, encodeWavPcm16(stereo, sampleRate, 2));
    }

    std::ostringstream out;
    out << std::setprecision(6)
        << "{\"event\":" << jsonEscape(eventArg)
        << ",\"event_guid\":" << jsonEscape(OpenFmod::Bank::FormatGuid(eventId))
        << ",\"out\":" << jsonEscape(outPath.string())
        << ",\"sample_rate\":" << sampleRate
        << ",\"channels\":2"
        << ",\"format\":" << jsonEscape(wavFormat)
        << ",\"frames\":" << totalFrames
        << ",\"duration_s\":" << (static_cast<double>(totalFrames) / static_cast<double>(sampleRate))
        << ",\"peak_dbfs\":" << peakDbfs
        << ",\"rms_dbfs\":" << rmsDbfs
        << ",\"clipped\":" << (clipped ? "true" : "false") << "}\n";
    std::cout << out.str();
    return 0;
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
        if (command == "pack-fsb5") return cmdPackFsb5(argc, argv);
        if (command == "pack-strings") return cmdPackStrings(argc, argv);
        if (command == "pack-bank") return cmdPackBank(argc, argv);
        if (command == "patch-bank") return cmdPatchBank(argc, argv);
        if (command == "render") return cmdRender(argc, argv);
        printUsage();
        return 2;
    } catch (const std::exception& err) {
        std::cerr << "openfmod-bank error: " << err.what() << '\n';
        return 1;
    }
}
