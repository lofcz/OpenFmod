#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include <cmath>
#include <exception>
#include <iomanip>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
namespace OpenFmod::Bank {
namespace {
std::string jsonEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char raw : text) {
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
            if (ch < 0x20u) {
                std::ostringstream hex;
                hex.imbue(std::locale::classic());
                hex << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(ch);
                out.append(hex.str());
            } else {
                out.push_back(raw);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string jsonDouble(double value) {
    if (!std::isfinite(value)) return "null";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << value;
    return out.str();
}

const char* busKindName(Studio::BusKind kind) {
    switch (kind) {
    case Studio::BusKind::Input: return "input";
    case Studio::BusKind::Group: return "group";
    case Studio::BusKind::Master: return "master";
    case Studio::BusKind::Return: return "return";
    case Studio::BusKind::Port: return "port";
    }
    return "unknown";
}

const char* stealingModeName(Studio::StealingMode mode) {
    switch (mode) {
    case Studio::StealingMode::Reject: return "reject";
    case Studio::StealingMode::Virtualize: return "virtualize";
    case Studio::StealingMode::Oldest: return "oldest";
    case Studio::StealingMode::Quietest: return "quietest";
    case Studio::StealingMode::Furthest: return "furthest";
    }
    return "unknown";
}

const char* loadingModeName(LoadingMode mode) {
    switch (mode) {
    case LoadingMode::Compressed: return "compressed";
    case LoadingMode::Decoded: return "decoded";
    case LoadingMode::Streaming: return "streaming";
    }
    return "unknown";
}

void writeChunkJson(std::ostringstream& out, const Chunk& chunk) {
    out << "{\"id\":" << jsonEscape(chunk.Id);
    if (!chunk.Form.empty()) out << ",\"form\":" << jsonEscape(chunk.Form);
    out << ",\"offset\":" << chunk.Offset << ",\"size\":" << chunk.Size;
    if (!chunk.Children.empty()) {
        out << ",\"children\":[";
        for (std::size_t i = 0; i < chunk.Children.size(); ++i) {
            if (i) out << ',';
            writeChunkJson(out, chunk.Children[i]);
        }
        out << ']';
    }
    out << '}';
}

void writeSampleJson(std::ostringstream& out, std::size_t index, const Sound::Sample& sample) {
    const double duration = sample.Rate ? (static_cast<double>(sample.Frames) / static_cast<double>(sample.Rate)) : 0.0;
    out << "{\"index\":" << index
        << ",\"name\":" << jsonEscape(sample.Name)
        << ",\"codec\":" << sample.Codec
        << ",\"codec_name\":" << jsonEscape(Sound::CodecName(sample.Codec))
        << ",\"rate\":" << sample.Rate
        << ",\"channels\":" << sample.Channels
        << ",\"frames\":" << sample.Frames
        << ",\"duration_seconds\":" << jsonDouble(duration)
        << ",\"data_bytes\":" << sample.Data.size()
        << ",\"peak\":" << jsonDouble(sample.Peak);
    if (sample.Repeat) {
        out << ",\"loop\":{\"begin\":" << sample.Repeat->Begin << ",\"end\":" << sample.Repeat->End << '}';
    }
    if (sample.VorbisSetup) {
        out << ",\"vorbis_setup\":" << *sample.VorbisSetup;
    }
    out << ",\"seek_points\":" << sample.SeekPoints.size();
    out << ",\"cues\":[";
    for (std::size_t i = 0; i < sample.Cues.size(); ++i) {
        if (i) out << ',';
        out << "{\"frame\":" << sample.Cues[i].Frame << ",\"name\":" << jsonEscape(sample.Cues[i].Name) << '}';
    }
    out << "]}";
}

void writeFsb5BankJson(std::ostringstream& out, const Sound::Bank& bank) {
    out << "\"codec\":" << bank.Codec
        << ",\"codec_name\":" << jsonEscape(Sound::CodecName(bank.Codec))
        << ",\"data_version\":" << bank.DataVersion
        << ",\"flags\":" << bank.Flags
        << ",\"samples\":[";
    for (std::size_t i = 0; i < bank.Samples.size(); ++i) {
        if (i) out << ',';
        writeSampleJson(out, i, bank.Samples[i]);
    }
    out << ']';
}

const Chunk* findChild(const Chunk& parent, std::string_view id, std::string_view form = {}) {
    for (const auto& child : parent.Children) {
        if (child.Id == id && child.Form == form) return &child;
    }
    return nullptr;
}
}

std::string FormatGuid(const Guid& id) {
    std::ostringstream result;
    result.imbue(std::locale::classic());
    result << '{' << std::hex << std::setfill('0');
    for (const int index : {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15}) {
        if (index < 0) result << '-';
        else result << std::setw(2) << static_cast<int>(id[static_cast<std::size_t>(index)]);
    }
    result << '}';
    return result.str();
}

Guid ParseGuid(std::string_view text) {
    if (text.size() >= 2 && text.front() == '{' && text.back() == '}') {
        text = text.substr(1, text.size() - 2);
    }
    if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
        throw FormatError("Invalid GUID format: " + std::string(text));
    }
    auto hexVal = [&](char ch) -> std::uint8_t {
        if (ch >= '0' && ch <= '9') return static_cast<std::uint8_t>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<std::uint8_t>(ch - 'a' + 10);
        if (ch >= 'A' && ch <= 'F') return static_cast<std::uint8_t>(ch - 'A' + 10);
        throw FormatError("Invalid hex digit in GUID: " + std::string(text));
    };
    Guid id{};
    constexpr int order[16]{3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    std::size_t pos = 0;
    for (int byteIdx : order) {
        if (pos == 8 || pos == 13 || pos == 18 || pos == 23) ++pos;
        const std::uint8_t hi = hexVal(text[pos++]);
        const std::uint8_t lo = hexVal(text[pos++]);
        id[static_cast<std::size_t>(byteIdx)] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return id;
}

std::string InspectBank(std::string_view bytes) {
    if (bytes.size() >= 4 && bytes.substr(0, 4) == "FSB5") {
        const auto bank = Sound::ReadBank(bytes);
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "{\"format\":\"fsb5\",\"size\":" << bytes.size() << ',';
        writeFsb5BankJson(out, bank);
        out << '}';
        return out.str();
    }

    const auto container = ReadContainer(bytes);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"format\":\"fev_bank\",\"size\":" << bytes.size() << ",\"riff_size\":" << container.Size;

    // Optional FMT version and BNKI project GUID even if ReadProject fails.
    if (const auto* fmt = findChild(container, "FMT ")) {
        try {
            Binary::Reader vr(fmt->Data(bytes));
            out << ",\"version\":" << vr.Unsigned(4);
        } catch (const FormatError&) {}
    }

    const Chunk* proj = findChild(container, "LIST", "PROJ");
    if (proj) {
        if (const auto* bnki = findChild(*proj, "BNKI")) {
            try {
                Binary::Reader ir(bnki->Data(bytes));
                out << ",\"project_id\":" << jsonEscape(FormatGuid(ReadGuid(ir)));
            } catch (const FormatError&) {}
        }
    }

    out << ",\"chunks\":";
    writeChunkJson(out, container);

    // Attempt full Studio::ReadProject; if unsupported version or partial bank, fall back cleanly.
    std::optional<Studio::Project> parsedProject;
    std::string projectError;
    try {
        parsedProject = Studio::ReadProject(std::string(bytes));
    } catch (const std::exception& err) {
        projectError = err.what();
    }

    if (!projectError.empty()) {
        out << ",\"project_error\":" << jsonEscape(projectError);
    }

    // Catalog (from parsed project or directly from STDT).
    std::vector<CatalogEntry> catalog;
    if (parsedProject) {
        catalog = parsedProject->Catalog;
    } else if (proj) {
        if (const auto* stdt = findChild(*proj, "STDT")) {
            const auto strings = stdt->Data(bytes);
            if (!strings.empty()) {
                try { catalog = ReadCatalog(strings); } catch (const FormatError&) {}
            }
        }
    }

    std::map<Guid, std::string> pathById;
    out << ",\"catalog\":[";
    for (std::size_t i = 0; i < catalog.size(); ++i) {
        if (i) out << ',';
        pathById.emplace(catalog[i].Id, catalog[i].Path);
        out << "{\"guid\":" << jsonEscape(FormatGuid(catalog[i].Id))
            << ",\"path\":" << jsonEscape(catalog[i].Path) << '}';
    }
    out << ']';

    if (parsedProject) {
        const auto& project = *parsedProject;

        // Events
        out << ",\"events\":[";
        bool first = true;
        for (const auto& [id, model] : project.Events) {
            if (!first) out << ',';
            first = false;
            const auto& ev = model.Definition;
            out << "{\"guid\":" << jsonEscape(FormatGuid(id));
            if (const auto it = pathById.find(id); it != pathById.end()) {
                out << ",\"path\":" << jsonEscape(it->second);
            }
            out << ",\"master_bus\":" << jsonEscape(FormatGuid(ev.MasterBus))
                << ",\"input_bus\":" << jsonEscape(FormatGuid(ev.InputBus))
                << ",\"timeline\":" << jsonEscape(FormatGuid(ev.Timeline))
                << ",\"snapshot\":" << jsonEscape(FormatGuid(ev.Snapshot))
                << ",\"max_instances\":" << ev.MaximumInstances
                << ",\"priority\":" << ev.Priority
                << ",\"stealing\":" << jsonEscape(stealingModeName(ev.Stealing))
                << ",\"min_distance\":" << jsonDouble(ev.MinimumDistance)
                << ",\"max_distance\":" << jsonDouble(ev.MaximumDistance)
                << ",\"instruments\":[";
            for (std::size_t i = 0; i < ev.Instruments.size(); ++i) {
                if (i) out << ',';
                out << jsonEscape(FormatGuid(ev.Instruments[i]));
            }
            out << "],\"parameter_layouts\":[";
            for (std::size_t i = 0; i < ev.ParameterLayouts.size(); ++i) {
                if (i) out << ',';
                out << jsonEscape(FormatGuid(ev.ParameterLayouts[i]));
            }
            out << "]}";
        }
        out << ']';

        // Buses
        out << ",\"buses\":[";
        first = true;
        for (const auto& [id, bus] : project.Buses) {
            if (!first) out << ',';
            first = false;
            out << "{\"guid\":" << jsonEscape(FormatGuid(id));
            if (const auto it = pathById.find(id); it != pathById.end()) {
                out << ",\"path\":" << jsonEscape(it->second);
            }
            out << ",\"kind\":" << jsonEscape(busKindName(bus.Kind))
                << ",\"parent\":" << jsonEscape(FormatGuid(bus.Routing.Bus))
                << ",\"pre_effects\":" << bus.PreEffects.size()
                << ",\"post_effects\":" << bus.PostEffects.size() << '}';
        }
        out << ']';

        // Parameters
        out << ",\"parameters\":[";
        first = true;
        for (const auto& [id, param] : project.Parameters) {
            if (!first) out << ',';
            first = false;
            out << "{\"guid\":" << jsonEscape(FormatGuid(id));
            if (const auto it = pathById.find(id); it != pathById.end()) {
                out << ",\"path\":" << jsonEscape(it->second);
            }
            out << ",\"name\":" << jsonEscape(param.Name)
                << ",\"type\":" << param.Type
                << ",\"flags\":" << param.Flags
                << ",\"min\":" << jsonDouble(param.Minimum)
                << ",\"max\":" << jsonDouble(param.Maximum)
                << ",\"default\":" << jsonDouble(param.Default)
                << ",\"seek_speed\":" << jsonDouble(param.SeekSpeed)
                << ",\"labels\":[";
            for (std::size_t i = 0; i < param.Labels.size(); ++i) {
                if (i) out << ',';
                out << jsonEscape(param.Labels[i]);
            }
            out << "]}";
        }
        out << ']';

        // Waves
        out << ",\"waves\":[";
        first = true;
        for (const auto& [id, wave] : project.Sources.Waves) {
            if (!first) out << ',';
            first = false;
            out << "{\"guid\":" << jsonEscape(FormatGuid(id))
                << ",\"bank_index\":" << wave.BankIndex
                << ",\"sample_index\":" << wave.SampleIndex
                << ",\"loading_mode\":" << jsonEscape(loadingModeName(wave.Mode)) << '}';
        }
        out << ']';

        // Sound banks
        out << ",\"sound_banks\":[";
        for (std::size_t i = 0; i < project.Sources.Banks.size(); ++i) {
            if (i) out << ',';
            out << "{\"index\":" << i << ',';
            writeFsb5BankJson(out, project.Sources.Banks[i]);
            out << '}';
        }
        out << ']';
    } else if (proj) {
        // Fallback: dump SNDH/SND sub-banks even if ReadProject failed.
        out << ",\"events\":[],\"buses\":[],\"parameters\":[],\"waves\":[],\"sound_banks\":[";
        if (const auto* sndh = findChild(*proj, "SNDH")) {
            if (findChild(container, "SND ")) {
                try {
                    Binary::Reader ranges(sndh->Data(bytes));
                    std::size_t idx = 0;
                    for (const auto element : ranges.Elements(8)) {
                        if (idx) out << ',';
                        Binary::Reader r(element);
                        const auto off = static_cast<std::size_t>(r.Unsigned(4));
                        const auto sz = static_cast<std::size_t>(r.Unsigned(4));
                        out << "{\"index\":" << idx << ",\"offset\":" << off << ",\"size\":" << sz;
                        if (off <= bytes.size() && sz <= bytes.size() - off) {
                            try {
                                const auto bank = Sound::ReadBank(bytes.substr(off, sz));
                                out << ',';
                                writeFsb5BankJson(out, bank);
                            } catch (const std::exception& err) {
                                out << ",\"error\":" << jsonEscape(err.what());
                            }
                        }
                        out << '}';
                        ++idx;
                    }
                } catch (const FormatError&) {}
            }
        }
        out << ']';
    } else {
        out << ",\"events\":[],\"buses\":[],\"parameters\":[],\"waves\":[],\"sound_banks\":[]";
    }

    out << '}';
    return out.str();
}
}
