// Run the openfmod-bank program: OpenFmodBankCliChecks PROGRAM EMPTY_DIRECTORY.
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "Data/Writer.hpp"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
namespace fs = std::filesystem;
std::string program;
fs::path directory;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    require(static_cast<bool>(file), "Cannot read " + path.string());
    return std::string(std::istreambuf_iterator<char>(file), {});
}
void write(const fs::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    require(static_cast<bool>(file.flush()), "Cannot write " + path.string());
}
std::string quote(const std::string& text) { return '"' + text + '"'; }
std::string at(const std::string& name) { return quote((directory / name).string()); }

// Returns what the program printed, its errors included.
std::string run(const std::string& arguments, bool succeeds = true) {
    const auto log = directory / "log.txt";
    auto command = quote(program) + ' ' + arguments + " > " + quote(log.string()) + " 2>&1";
#ifdef _WIN32
    command = quote(command);
#endif
    const bool success = std::system(command.c_str()) == 0;
    const auto output = read(log);
    require(success == succeeds, arguments + (success ? " succeeded: " : " failed: ") + output);
    return output;
}
void replace(const fs::path& path, const std::string& from, const std::string& to) {
    auto text = read(path);
    const auto position = text.find(from);
    require(position != std::string::npos, "No " + from + " in " + path.string());
    write(path, text.replace(position, from.size(), to));
}
void writeWav(const std::string& name, std::size_t frames, double step, bool extra = false) {
    std::string format;
    TestData::Append(format, 1, 2);
    TestData::Append(format, 1, 2);
    TestData::Append(format, 48000, 4);
    TestData::Append(format, 96000, 4);
    TestData::Append(format, 2, 2);
    TestData::Append(format, 16, 2);
    std::string data;
    for (std::size_t i = 0; i < frames; ++i) {
        TestData::Append(data, static_cast<std::uint16_t>(std::lround(12000 * std::sin(static_cast<double>(i) * step))), 2);
    }
    const auto body = "WAVE" + TestData::Chunk("fmt ", format) + (extra ? TestData::Chunk("LIST", "INFO") : "")
        + TestData::Chunk("data", data);
    std::string size;
    TestData::Append(size, body.size(), 4);
    write(directory / name, "RIFF" + size + body);
}
std::string field(const std::string& json, const std::string& name) {
    const auto start = json.find('"' + name + "\":\"");
    require(start != std::string::npos, "No " + name + " in " + json);
    const auto begin = start + name.size() + 4;
    return json.substr(begin, json.find('"', begin) - begin);
}
void checkMasterBus() {
    writeWav("one.wav", 9600, 0.05);
    writeWav("two.wav", 4800, 0.09);
    write(directory / "one.json", "{\"events\":[{\"path\":\"event:/One\",\"files\":[\"one.wav\", \"two.wav\"]}]}");
    write(directory / "two.json", "{\"events\":[{\"path\":\"event:/Two\",\"files\":[\"two.wav\"]}]}");
    const auto id = field(run("pack-bank " + at("one.json") + ' ' + at("one.bank") + " --format pcm16"), "master_bus_guid");
    run("pack-bank " + at("two.json") + ' ' + at("two.bank") + " --format pcm16");
    run("pack-bank " + at("two.json") + ' ' + at("shared.bank") + " --format pcm16 --master-bus-guid " + quote(id));
    run("pack-bank " + at("two.json") + ' ' + at("addon.bank") + " --format pcm16 --no-master-bus-path");
    replace(directory / "two.json", "{\"events\"", "{\"master_bus_guid\":\"" + id + "\",\"include_master_bus_path\":false,\"events\"");
    run("pack-bank " + at("two.json") + ' ' + at("manifest.bank") + " --format pcm16");
    run("pack-bank " + at("two.json") + ' ' + at("bad.bank") + " --master-bus-guid nonsense", false);

    const auto load = [](const char* second) {
        OpenFmod::Studio::System system(48000, 1);
        system.LoadBank(read(directory / "one.bank"));
        system.LoadBank(read(directory / second));
        for (const char* path : {"event:/One", "event:/Two"}) {
            const auto event = system.CreateInstance(system.FindId(path));
            event->Start();
            std::vector<float> output(4800 * 2);
            system.Render(output.data(), 4800);
            double energy = 0;
            for (const auto value : output) energy += std::abs(value);
            require(energy > 1, std::string("Silent beside another bank: ") + path + " of " + second);
            event->Stop(true);
        }
    };
    bool conflict = false;
    try { load("two.bank"); }
    catch (const std::exception&) { conflict = true; }
    require(conflict, "Two banks with their own bus:/ loaded together: the option has no purpose");
    for (const char* second : {"shared.bank", "addon.bank", "manifest.bank"}) load(second);
}
}
int main(int count, char** arguments) {
    if (count != 3) return 2;
    program = arguments[1];
    directory = arguments[2];
    try {
        fs::remove_all(directory);
        fs::create_directories(directory);
        checkMasterBus();
        fs::remove_all(directory);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
