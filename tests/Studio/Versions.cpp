#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "../Data/Bank.hpp"
#include <stdexcept>
namespace {
using namespace TestData;
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
std::string identity(unsigned char value) {
    std::string bytes(16, '\0');
    bytes[0] = static_cast<char>(value);
    return bytes;
}
std::string collection(const std::string& name, const std::string& bytes, unsigned size = 1) {
    std::string count;
    Append(count, size, 4);
    return Chunk("LIST", name + Chunk("LCNT", count) + bytes);
}
const std::string& noProperties() {
    static const auto value = collection("PRPS", {}, 0);
    return value;
}
void appendInteger(std::string& bytes, std::uint32_t value) { Append(bytes, 1, 4); Append(bytes, value, 4); }
void appendReal(std::string& bytes, float value) { Append(bytes, 0, 4); AppendFloat(bytes, value); }
void appendData(std::string& bytes) { Append(bytes, 3, 4); Append(bytes, 0, 2); }
std::string levels(std::uint32_t flags) {
    std::string bytes;
    Append(bytes, flags, 4);
    for (float value : {100.f, 0.f, -80.f, 0.f}) AppendFloat(bytes, value);
    return Chunk("EFFB", bytes);
}
std::string panner(unsigned count, float minimum, float maximum, bool separate) {
    auto header = identity(3);
    Append(header, 27, 4);
    if (!separate) Append(header, 0, 1);
    std::string values;
    Append(values, count, 4);
    appendInteger(values, 0);
    for (int index = 1; index < 6; ++index) appendReal(values, 0);
    appendInteger(values, 0);
    appendReal(values, 60);
    appendReal(values, 0);
    appendInteger(values, 0xfff);
    appendData(values);
    appendInteger(values, 0);
    appendReal(values, minimum);
    appendReal(values, maximum);
    appendInteger(values, 0);
    for (int index = 15; index < 18; ++index) appendReal(values, 0);
    appendInteger(values, 0);
    appendData(values);
    appendInteger(values, 0);
    appendReal(values, 0);
    if (count == 24) {
        appendData(values);
        Append(values, 2, 4);
        Append(values, 1, 1);
    }
    Append(values, 0, 1);
    return Chunk("LIST", "BEFF" + Chunk("BEFB", header) + Chunk("PMEF", values) + (separate ? levels(0) : "") + noProperties());
}
std::string event(bool legacy) {
    std::string bytes = identity(4) + std::string(48, '\0') + identity(1);
    Append(bytes, 1, 4);
    Append(bytes, 128, 4);
    Append(bytes, 0, 1);
    Append(bytes, 0, 4);
    for (int index = 0; index < 3; ++index) Append(bytes, 0, 2);
    AppendFloat(bytes, 0);
    Append(bytes, 0, 4);
    AppendFloat(bytes, 0);
    Append(bytes, 0, 4);
    for (int index = 0; index < 3; ++index) Append(bytes, 0, 2);
    if (!legacy) { AppendFloat(bytes, 5); AppendFloat(bytes, 6); }
    return Chunk("LIST", "EVNT" + Chunk("EVTB", bytes) + noProperties());
}
std::string sidechain(bool legacy, bool separate) {
    auto bytes = identity(2);
    Append(bytes, 1, 1);
    Append(bytes, 0, 2);
    Append(bytes, 0, 2);
    if (legacy) return Chunk("SCEF", bytes);
    AppendFloat(bytes, -3);
    return Chunk("LIST", "SCFF" + Chunk("SCEF", bytes) + (separate ? levels(0) : "") + noProperties());
}
std::string parameter(std::uint32_t version) {
    auto bytes = identity(6);
    Append(bytes, 0, 8);
    Append(bytes, 4, 2);
    bytes += "wind";
    for (float value : {0.f, 1.f, 0.5f, 0.f}) AppendFloat(bytes, value);
    if (version < 143) for (float value : {2.f, 3.f}) AppendFloat(bytes, value);
    if (version >= 139) Append(bytes, 0, 2);
    return Chunk("LIST", "PARM" + Chunk("PRMB", bytes) + noProperties());
}
std::string scatter() {
    std::string settings = identity(1);
    for (float value : {0.f, 0.f}) AppendFloat(settings, value);
    Append(settings, 0, 8);
    for (float value : {0.f, 100.f, 0.f, 0.f}) AppendFloat(settings, value);
    Append(settings, 0, 8);
    settings.append(16, '\0');
    for (float value : {0.f, 0.f}) AppendFloat(settings, value);
    Append(settings, 1, 4);
    Append(settings, 24, 2);
    settings += identity(1);
    Append(settings, 0, 8);
    Append(settings, 0, 8);
    for (float value : {0.f, 0.f}) AppendFloat(settings, value);
    Append(settings, 0, 4);
    auto body = identity(7);
    Append(body, 4, 4);
    Append(body, 33, 4);
    AppendFloat(body, 0.5f);
    AppendFloat(body, 2.5f);
    Append(body, 2, 4);
    AppendFloat(body, 200);
    Append(body, 2, 4);
    Append(body, 0xfffffffd, 4);
    std::string playlist;
    Append(playlist, 0, 4);
    Append(playlist, 1, 4);
    Append(playlist, 0, 2);
    return Chunk("LIST", "SPIT" + Chunk("INST", settings) + Chunk("SPIB", body) + noProperties() + Chunk("PLST", playlist));
}
// What no bank at hand contains: a plugin effect, a port, a sound beside the
// bank and, from FEV 143 on, the seek speeds of a parameter.
std::string rare(std::uint32_t layout) {
    auto plugin = identity(8);
    for (const std::string name : {"Vendor Reverb", "Reverb"}) {
        Append(plugin, name.size(), 2);
        plugin += name;
    }
    if (layout < 146) Append(plugin, 1, 1);
    std::string values;
    Append(values, 1, 4);
    appendReal(values, 0.25f);
    Append(values, 0, 1);
    auto result = collection("PEFX", Chunk("LIST", "PEFF" + Chunk("PEFB", plugin) + Chunk("PMEF", values) + (layout >= 146 ? levels(1) : "") + noProperties()));
    auto loose = identity(9);
    Append(loose, 2 + 5 + 8, 2);
    Append(loose, 5, 2);
    loose += "a.wav";
    Append(loose, 2, 4);
    Append(loose, 7, 4);
    result += collection("LWVS", Chunk("LWAV", loose));
    if (layout >= 140) {
        auto port = Bus(10, 0, "PO", {}, false);
        port.replace(port.find("POUS"), 4, "PORT");
        port.replace(port.find("POSB"), 4, "PRTB");
        port[port.find("BUS ") + 8 + 4 + 4 + 2 + 2 + 10 + 2 + 8 + 2 + 2 + 4] = 3;
        result += collection("PRTS", port);
    }
    if (layout >= 143) {
        auto header = identity(11) + identity(6);
        for (std::uint32_t value : {2, 4, 0}) Append(header, value, 4);
        if (layout >= 144) Append(header, 0, 4);
        std::string body;
        Append(body, header.size(), 2);
        body += header;
        Append(body, 1, 4);
        for (float speed : {4.f, 5.f}) AppendFloat(body, speed);
        result += collection("MODS", Chunk("LIST", "MODU" + Chunk("MODB", body) + noProperties()));
    }
    if (layout >= 145) result += Chunk("LIST", "SSFX");
    return result;
}
// The versions at which each record changed; `layout` may differ from what the bank says.
std::string bank(std::uint32_t version, std::uint32_t layout) {
    std::string format;
    Append(format, version, 4);
    auto project = std::string("PROJ") + Chunk("BNKI", identity(5)) + Chunk("SNDH", {}) + Chunk("STDT", {}) + Chunk("LIST", "WAVS");
    project += collection("MBSS", Bus(1, 0, "MB", {3}, layout < 140));
    project += collection("EVTS", event(layout < 137));
    project += collection("BEFX", panner(layout < 137 ? 22 : 24, 7, 8, layout >= 146));
    project += collection("SCFX", sidechain(layout < 136, layout >= 146));
    project += collection("PRMS", parameter(layout));
    project += collection("SPIS", scatter());
    project += rare(layout);
    return Chunk("RIFF", "FEV " + Chunk("FMT ", format) + Chunk("LIST", project));
}
bool accepts(std::uint32_t version, std::uint32_t layout) {
    try { OpenFmod::Studio::ReadProject(bank(version, layout)); }
    catch (const OpenFmod::FormatError&) { return false; }
    return true;
}
}
void CheckVersions() {
    using namespace OpenFmod::Studio;
    for (std::uint32_t version = 134; version <= 146; ++version) {
        const bool legacy = version < 137;
        const auto project = ReadProject(bank(version, version));
        require(project.Version == version, "Wrong project version");
        // 135, 138, 141, 142 and 145 change none of these records.
        const bool changed = version != 135 && version != 138 && version != 141 && version != 142 && version != 145;
        require(version == 134 || accepts(version, version - 1) != changed, "Bank layout of another version accepted");
        const auto& bus = project.Buses.at({1});
        require(bus.ChannelLayout == 3 && bus.PostEffects.empty() && bus.PreEffects.size() == 1, "Incorrect versioned bus");
        // Older panners own the attenuation range; later events carry it.
        const auto& event = project.Events.at({4}).Definition;
        require(event.MinimumDistance == (legacy ? 7 : 5) && event.MaximumDistance == (legacy ? 8 : 6), "Incorrect versioned event distances");
        require(project.Effects.at({3}).Parameters.size() == 24, "Incorrect versioned panner");
        const auto& sidechain = project.Sidechains.at({2});
        require(sidechain.LegacyFlag && sidechain.GainDecibels == (version < 136 ? 0 : -3), "Incorrect versioned sidechain");
        const auto& parameter = project.Parameters.at({6});
        require(parameter.Default == 0.5f && parameter.SeekSpeed == (version < 143 ? 2 : 4), "Incorrect versioned parameter");
        require(version < 143 || (parameter.DescendingSeekSpeed == 5 && parameter.Flags == 4), "Seek speeds of a modulator lost");
        const auto& plugin = project.Effects.at({8});
        require(plugin.Plugin == "Vendor Reverb" && plugin.LegacyBypass && plugin.Parameters.size() == 1, "Incorrect plugin effect");
        EffectProcessor processor(plugin, 48000);
        processor.SetBypassed(false);
        float signal[]{0.5f, -0.25f};
        processor.Process(signal, 1);
        require(signal[0] == 0.5f && signal[1] == -0.25f, "Unknown plugin changes the signal");
        require(project.LooseWaves.at({9}).Path == "a.wav" && project.LooseWaves.at({9}).Mode == 2, "Incorrect loose wave");
        require(version < 140 || (project.Buses.at({10}).Kind == BusKind::Port && project.Buses.at({10}).PortType == 3), "Incorrect port");
        const auto& scatter = std::get<MultiInstrument>(project.Instruments.at({7}).Definition.Source).Scatter;
        require(scatter && scatter->MaxVoices == 4 && scatter->SpawnTotal == 33 && !scatter->HasSpawnLimit() && scatter->MinimumIntervalSeconds == 0.5f
            && scatter->MaximumIntervalSeconds == 2.5f && scatter->Mode == 2 && scatter->SpawnRate == 200
            && scatter->QuantizationUnit == 2 && scatter->QuantizationMultiplier == -3, "Incorrect scatter record");
    }
    for (std::uint32_t version : {133, 147})
        require(!accepts(version, 134) && !accepts(version, 146), "Unsupported project version accepted");
}
