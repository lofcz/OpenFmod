#include "DocumentShape.hpp"
#include "DocumentRecord.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include <limits>
namespace OpenFmod::Bank::Detail {
namespace {
std::string chunk(std::string_view id, std::string_view payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) throw FormatError("RIFF chunk exceeds 4 GiB limit");
    std::string result(id);
    Append(result, payload.size(), 4);
    result += payload;
    if (payload.size() & 1) result += '\0';
    return result;
}
}
std::string EmptyBank(std::uint32_t version, const Guid& id, std::string_view strings, std::string_view sounds) {
    const Studio::Format format{version};
    if (!format.IsWritable()) throw FormatError("Unsupported project format version: " + std::to_string(version));
    std::string versions, info;
    Append(versions, version, 4);
    Append(versions, format.Compatible(), 4);
    AppendGuid(info, id);
    Append(info, 0, 8);
    Append(info, 0, 4); // Public events.
    Append(info, 7, 4); // What the bank contains, as in every bank of FMOD Studio.
    const auto build = [&](std::uint64_t offset) {
        std::string ranges;
        if (!sounds.empty()) {
            std::string range;
            Append(range, offset, 4);
            Append(range, sounds.size(), 4);
            ranges = FixedElements({range}, 8);
        }
        auto project = "PROJ" + chunk("BNKI", info);
        for (const auto form : CollectionOrder) if (form != "PRTS" || format.HasPorts()) project += chunk("LIST", form);
        project += chunk("SNDH", ranges) + chunk("STDT", strings) + chunk("STBL", {}) + chunk("HASH", FixedElements({}, 20));
        for (const auto* empty : {"DEL ", "MUTE", "REFI", "PLAT"}) project += chunk(empty, {});
        return "FEV " + chunk("FMT ", versions) + chunk("LIST", project);
    };
    auto body = build(0);
    if (!sounds.empty()) {
        const auto position = 8 + body.size() + 8;
        const auto lead = (32 - position % 32) % 32;
        body = build(position + lead) + chunk("SND ", std::string(lead, '\0') + std::string(sounds));
    }
    return chunk("RIFF", body);
}
Document::Node BusNode(Document& bank, std::string_view form, const Guid& id, const Guid& parent, std::uint32_t channelLayout, bool mixer) {
    const bool ports = Studio::Format{bank.GetVersion()}.HasPorts();
    std::string header, values;
    AppendGuid(header, id);
    Append(header, 24, 2);
    AppendGuid(header, parent);
    Append(header, channelLayout, 4);
    Append(header, 0xffffffffu, 4);
    Append(values, mixer ? 1 : 0, ports ? 4 : 1);
    Append(values, channelLayout, 4);
    values += GuidElements({}); // Effects before and after the fader.
    values += GuidElements({});
    Append(values, 8, 2);
    AppendFloat(values, 0);
    AppendFloat(values, 0);
    values += GuidElements({});
    Append(values, 0x7fffffff, 4);
    Append(values, form == "IBUS" || form == "RBUS" ? 0 : 2, 4);
    values += FixedElements({}, 4); // Their channel layouts.
    values += FixedElements({}, 4);
    Append(values, 0xffffffffu, 4);
    if (ports) Append(values, 0, 4);
    std::vector<Document::Node> parts;
    parts.push_back(bank.MakeLeaf(std::string(form.substr(0, 2)) + "SB", std::move(header)));
    parts.push_back(bank.MakeLeaf("BUS ", std::move(values)));
    parts.push_back(Document::MakeList("PRPS"));
    return Document::MakeList(std::string(form), std::move(parts));
}
}
