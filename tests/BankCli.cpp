// Run the openfmod-bank program: OpenFmodBankCliChecks PROGRAM EMPTY_DIRECTORY.
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Sound/Encryption.hpp"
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
void expect(const std::string& output, const std::string& text) {
    require(output.find(text) != std::string::npos, "Expected " + text + " in: " + output);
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
OpenFmod::Bank::Sources sources(const std::string& bytes) {
    return OpenFmod::Bank::ReadSources(bytes, OpenFmod::Bank::ReadContainer(bytes));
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

void checkRoundTrip() {
    const auto original = read(directory / "one.bank");
    const auto rebuild = "rebuild " + at("one.bank") + ' ' + at("folder") + ' ' + at("out.bank");
    const auto manifest = directory / "folder" / "manifest.json";
    run("extract " + at("one.bank") + ' ' + at("folder"));
    run("extract " + at("one.bank") + ' ' + at("folder"), false); // Would lose edits.
    const auto untouched = read(manifest);
    expect(run(rebuild), "\"identical\":true");
    require(read(directory / "out.bank") == original, "Rebuild without edits changed the bank");
    run("rebuild " + at("one.bank") + ' ' + at("folder") + ' ' + at("one.bank"), false);
    run("rebuild " + at("two.bank") + ' ' + at("folder") + ' ' + at("out.bank"), false);

    // The same audio saved by another program is no change.
    writeWav("folder/bank0/one.wav", 9600, 0.05, true);
    expect(run(rebuild), "\"identical\":true");

    writeWav("folder/bank0/one.wav", 6000, 0.07);
    auto output = run(rebuild);
    expect(output, "\"kept\":1,\"edited\":0,\"replaced\":1");
    expect(output, "timelines are not changed");
    const auto bytes = read(directory / "out.bank");
    const auto before = sources(original);
    const auto after = sources(bytes);
    require(after.Banks[0].Samples[0].Frames == 6000 && after.Banks[0].Samples[0].Name == "one", "Sample not replaced");
    require(after.Banks[0].Samples[1].Data == before.Banks[0].Samples[1].Data, "Kept sample encoded again");

    replace(manifest, "\"loop\": null, \"cues\": []", "\"loop\": {\"begin\": 5, \"end\": 6000}, \"cues\": [{\"frame\": 9, \"name\": \"hit\"}]");
    expect(run(rebuild, false), "does not fit its 6000 frames");
    replace(manifest, "\"end\": 6000", "\"end\": 5999");
    replace(manifest, "\"name\": \"two\"", "\"name\": \"second\"");
    // Add a sample and a sound bank of another codec.
    const auto text = read(manifest);
    const auto end = text.rfind("\n    ]}");
    write(manifest, text.substr(0, end) + ",{\"file\": \"bank0/one.wav\", \"name\": \"third\"}]},"
        "{\"codec\": \"fadpcm\", \"samples\": [{\"file\": \"bank0/two.wav\", \"loop\": {\"begin\": 0, \"end\": 7}}]" + text.substr(end + 6));
    expect(run(rebuild), "\"edited\":1,\"replaced\":1,\"converted\":0,\"added\":2");
    const auto extended = read(directory / "out.bank");
    const auto edited = sources(extended);
    const auto& samples = edited.Banks.at(0).Samples;
    require(samples.size() == 3 && samples[0].Repeat->End == 5999 && samples[0].Cues.at(0).Name == "hit"
        && samples[1].Name == "second" && samples[2].Name == "third" && edited.Banks.at(1).Samples.at(0).Repeat->End == 7
        && edited.Banks[1].Codec == static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::Fadpcm), "Manifest edits misapplied");
    expect(run(rebuild + " --format float --no-loops --no-cues --no-names --no-peaks"), "\"converted\":1");
    const auto plainBytes = read(directory / "out.bank");
    const auto plain = sources(plainBytes).Banks.at(0);
    require(plain.Codec == static_cast<std::uint32_t>(OpenFmod::Sound::CodecId::PcmFloat) && !plain.Samples[0].Repeat
        && plain.Samples[0].Cues.empty() && plain.Samples[0].Name.empty(), "Rebuild options ignored");

    // A sample that a wave uses cannot go.
    const auto line = untouched.find("\n      {\"index\": 0");
    write(manifest, untouched.substr(0, line) + untouched.substr(untouched.find(",\n      {\"index\": 1") + 1));
    expect(run(rebuild, false), "uses it");
    // The manifest cannot read outside its folder.
    for (const char* path : {"../one.wav", "bank0/../../one.wav", "/etc/passwd"}) {
        write(manifest, untouched);
        replace(manifest, "bank0/one.wav", path);
        expect(run(rebuild, false), "outside its folder");
    }
    std::error_code error;
    fs::create_symlink(directory / "one.wav", directory / "folder" / "link.wav", error);
    if (!error) {
        write(manifest, untouched);
        replace(manifest, "bank0/one.wav", "link.wav");
        expect(run(rebuild, false), "outside its folder");
    }
}

void checkNewSound() {
    writeWav("horn.wav", 9000, 0.11);
    const auto add = "add-event " + at("one.bank") + ' ' + at("horn.bank") + " --path event:/Horn";
    run(add, false);
    run(add + " --sample one --wav " + at("horn.wav"), false);
    run(add + " --wav " + at("horn.wav") + " --name blast --like event:/One");
    const auto bytes = read(directory / "horn.bank");
    const auto after = sources(bytes);
    const auto before = read(directory / "one.bank");
    require(after.Banks.at(0).Samples.size() == 3 && after.Banks[0].Samples[2].Name == "blast"
        && after.Banks[0].Samples[0].Data == sources(before).Banks[0].Samples[0].Data, "Sample not added");
    OpenFmod::Studio::System system(48000, 1);
    system.LoadBank(bytes);
    const auto event = system.CreateInstance(system.FindId("event:/Horn"));
    event->Start();
    std::vector<float> output(4800 * 2);
    system.Render(output.data(), 4800);
    double energy = 0;
    for (const auto value : output) energy += std::abs(value);
    require(energy > 1, "The event of a new sample is silent");
}

void checkKeys() {
    auto bank = read(directory / "one.bank");
    const auto range = OpenFmod::Bank::ReadSoundRanges(bank, OpenFmod::Bank::ReadContainer(bank)).at(0);
    bank.replace(range.Offset, range.Size, OpenFmod::Sound::EncryptFsb5(bank.substr(range.Offset, range.Size), "secret"));
    write(directory / "locked.bank", bank);
    write(directory / "key.txt", "secret\n");
    const auto input = at("locked.bank");
    for (const auto& command : std::vector<std::string>{"inspect " + input, "unpack " + input + ' ' + at("unpacked"), "extract " + input + ' ' + at("locked")}) {
        expect(run(command, false), "key is needed");
        expect(run(command + " --key wrong", false), "key does not decrypt");
        expect(run(command + " --key-file " + at("key.txt")), "\"");
    }
    const auto rebuild = "rebuild " + input + ' ' + at("locked") + ' ' + at("out.bank");
    expect(run(rebuild, false), "key is needed");
    expect(run(rebuild + " --key secret"), "\"identical\":true");
    writeWav("locked/bank0/one.wav", 6000, 0.07);
    run(rebuild + " --key secret");
    require(read(directory / "out.bank").find("FSB5") == std::string::npos, "Rebuilt sounds are not encrypted");
    expect(run("inspect " + at("out.bank") + " --key secret"), "\"frames\":6000");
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
        checkRoundTrip();
        checkNewSound();
        checkKeys();
        fs::remove_all(directory);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
