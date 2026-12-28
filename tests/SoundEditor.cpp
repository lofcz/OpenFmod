#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/SoundEditor.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Binary/Md5.hpp"
#include "OpenFmod/Sound/Decode.hpp"
#include "OpenFmod/Sound/Editor.hpp"
#include "OpenFmod/Sound/Encryption.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include "Data/Writer.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace {
using namespace OpenFmod;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
// The message of the FormatError that `run` must throw.
template<class TRun>
std::string rejection(TRun run, const char* message) {
    try { run(); }
    catch (const FormatError& error) { return error.what(); }
    throw std::runtime_error(message);
}

Sound::SampleInput tone(const std::string& name, std::size_t frames, std::uint32_t channels = 1, float level = 0.5f) {
    Sound::SampleInput result;
    result.Name = name;
    result.Channels = channels;
    result.Samples.resize(frames * channels);
    for (std::size_t i = 0; i < result.Samples.size(); ++i) {
        result.Samples[i] = level * std::sin(static_cast<float>(i / channels) * 0.05f);
    }
    result.Peak = level;
    return result;
}

using Waves = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

// A bank whose sounds are in one "SND " chunk each, or together in one. It also
// has an odd MUTE, a HASH, and an unknown chunk after the sounds.
std::string makeBank(const std::vector<std::string>& sounds, const Waves& waves, bool separate) {
    std::string wavs;
    TestData::Append(wavs, waves.size(), 4);
    wavs = "WAVS" + TestData::Chunk("LCNT", wavs);
    for (std::size_t i = 0; i < waves.size(); ++i) {
        std::string body(16, '\0');
        body[0] = static_cast<char>(i + 1);
        TestData::Append(body, 12, 2);
        TestData::Append(body, waves[i].first, 4);
        TestData::Append(body, waves[i].second, 4);
        TestData::Append(body, 0, 4);
        wavs += TestData::Chunk("WAV ", body);
    }
    const auto build = [&](const std::string& table) {
        std::string version;
        TestData::Append(version, 140, 4);
        return "FEV " + TestData::Chunk("FMT ", version) + TestData::Chunk("LIST", "PROJ"
            + TestData::Chunk("BNKI", std::string(16, '\1')) + TestData::Chunk("SNDH", table)
            + TestData::Chunk("STDT", "") + TestData::Chunk("STBL", "") + TestData::Chunk("MUTE", "odd") + TestData::Chunk("HASH", "hash")
            + TestData::Chunk("LIST", wavs));
    };
    std::string table;
    if (!sounds.empty()) {
        TestData::Append(table, sounds.size() * 2 + 1, 2);
        TestData::Append(table, 8, 2);
    }
    auto offset = 8 + build(table + std::string(sounds.size() * 8, '\0')).size();
    std::string chunks;
    std::string payload;
    offset += 8;
    for (const auto& sound : sounds) {
        const auto gap = (32 - (offset + payload.size()) % 32) % 32;
        payload.append(gap, '\0');
        TestData::Append(table, offset + payload.size(), 4);
        TestData::Append(table, sound.size(), 4);
        payload += sound;
        if (separate) {
            const auto chunk = TestData::Chunk("SND ", payload);
            offset += chunk.size();
            chunks += chunk;
            payload.clear();
        }
    }
    if (!separate && !sounds.empty()) chunks = TestData::Chunk("SND ", payload);
    const auto body = build(table) + chunks + TestData::Chunk("XTRA", "extra");
    std::string result = "RIFF";
    TestData::Append(result, body.size(), 4);
    return result + body;
}

Bank::Sources readSources(const std::string& bytes) { return Bank::ReadSources(bytes, Bank::ReadContainer(bytes)); }

// Everything but the sounds and their table, with padding.
std::string otherChunks(const std::string& bytes) {
    std::string result;
    const auto add = [&](const std::vector<Bank::Chunk>& chunks, const auto& self) -> void {
        for (const auto& chunk : chunks) {
            if (chunk.Id == "SND " || chunk.Id == "SNDH") continue;
            result += chunk.Id + chunk.Form;
            if (chunk.Form == "PROJ") self(chunk.Children, self);
            else result += bytes.substr(chunk.Offset - 4, 4 + chunk.Size + (chunk.Size & 1));
        }
    };
    add(Bank::ReadContainer(bytes).Children, add);
    return result;
}

void checkSoundChunks() {
    const std::vector<std::string> sounds{Sound::WriteFsb5Pcm16(std::vector{tone("a", 100), tone("b", 50)}),
        Sound::WriteFsb5Pcm16(std::vector{tone("c", 70)}), Sound::WriteFsb5Float({tone("d", 30)})};
    const auto larger = Sound::WriteFsb5Pcm16(std::vector{tone("e", 5000), tone("f", 7)});
    const Waves waves{{0, 0}, {0, 1}, {1, 0}, {2, 0}};
    for (const bool separate : {false, true}) {
        const auto bank = makeBank(sounds, waves, separate);
        const auto sources = readSources(bank);
        require(sources.Banks.size() == 3 && sources.Banks[1].Samples[0].Name == "c"
            && sources.Banks[2].Samples[0].Name == "d", "Sound banks of several SND chunks misread");
        require(Bank::PatchSounds(bank, {}) == bank, "Empty sound patch changed the bank");
        require(Bank::PatchBankSnd(bank, 1, sounds[1]) == bank, "Patching in the same sounds changed the bank");

        const auto patched = Bank::PatchBankSnd(bank, 0, larger);
        const auto container = Bank::ReadContainer(patched);
        const auto ranges = Bank::ReadSoundRanges(patched, container);
        require(ranges.size() == 3 && patched.substr(ranges[0].Offset, ranges[0].Size) == larger
            && patched.substr(ranges[1].Offset, ranges[1].Size) == sounds[1]
            && patched.substr(ranges[2].Offset, ranges[2].Size) == sounds[2], "Patched sound banks differ");
        for (const auto& range : ranges) require(range.Offset % 32 == 0, "Patched sound bank is not aligned");
        require((ranges[0].Chunk != ranges[1].Chunk) == separate, "Patching merged or split SND chunks");
        require(otherChunks(patched) == otherChunks(bank), "Patching sounds changed another chunk");
        require(Bank::PatchBankSnd(patched, 0, sounds[0]) == bank, "Undoing a sound patch did not restore the bank");
        rejection([&] { Bank::PatchBankSnd(bank, 0, sounds[1]); }, "Patch without a used sample accepted");

        Bank::SoundPatch patch;
        patch.Added = {larger, sounds[1]};
        const auto extended = Bank::PatchSounds(bank, patch);
        const auto result = readSources(extended);
        require(result.Banks.size() == 5 && result.Banks[3].Samples[0].Name == "e"
            && result.Banks[4].Samples[0].Name == "c", "Added sound banks misread");
        require(otherChunks(extended) == otherChunks(bank), "Adding sounds changed another chunk");
    }
    // The first sound bank of a bank without any.
    Bank::SoundPatch patch;
    patch.Added = {sounds[0]};
    const auto silent = makeBank({}, {}, false);
    const auto result = Bank::PatchSounds(silent, patch);
    require(readSources(result).Banks.size() == 1 && otherChunks(result) == otherChunks(silent), "First sound bank not added");
    // Banks that grew by hand can have right ranges and old chunk sizes.
    const auto intact = makeBank({sounds[0]}, {{0, 0}}, true);
    auto grown = intact.substr(0, intact.rfind("XTRA"));
    std::string size;
    TestData::Append(size, 40, 4);
    const auto sound = grown.rfind("SND ");
    grown.replace(sound + 4, 4, size);
    size.clear();
    TestData::Append(size, sound + 40, 4); // The RIFF size counts from byte 8.
    grown.replace(4, 4, size);
    require(readSources(grown).Banks.size() == 1, "Bank with an old SND size rejected");
    rejection([&] { readSources(grown.substr(0, grown.size() - 1)); }, "Truncated bank accepted");
    rejection([&] { readSources(grown + "more"); }, "Data after a bank accepted");
    const auto repaired = Bank::ReadContainer(Bank::PatchBankSnd(grown, 0, larger)).Children.back();
    require(repaired.Size > larger.size(), "Patching kept an old SND size");
    // A range between two chunks belongs to neither.
    auto broken = makeBank(sounds, waves, true);
    const auto table = broken.find("SNDH") + 12;
    broken[table + 8] = static_cast<char>(broken[table + 8] - 32);
    rejection([&] { readSources(broken); }, "Sound bank outside its SND chunk accepted");
}

double difference(const std::vector<float>& a, const std::vector<float>& b) {
    require(a.size() == b.size(), "Encoded sample length differs");
    double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += std::pow(static_cast<double>(a[i]) - b[i], 2);
    return std::sqrt(sum / static_cast<double>(a.size()));
}

void checkLayout() {
    require(Binary::FormatHex(Binary::Md5("")) == "d41d8cd98f00b204e9800998ecf8427e"
        && Binary::FormatHex(Binary::Md5("abc")) == "900150983cd24fb0d6963f7d28e17f72"
        && Binary::FormatHex(Binary::Md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890"))
            == "57edf4a22be3c955ac49da2e2107b67a", "Wrong MD5");
    // The rate of code 3 is stored in full, and more than the usual channels as layers.
    for (const std::uint32_t rate : {11025u, 12000u, 12345u}) {
        auto sample = tone("rate", 20, 3);
        sample.Rate = rate;
        const auto bytes = Sound::WriteFsb5Pcm16(std::vector{sample});
        std::string chunk;
        TestData::Append(chunk, rate, 4);
        const auto bank = Sound::ReadBank(bytes);
        require(bytes[60] == 1 && bytes.substr(72, 4) == chunk && bank.Samples[0].Rate == rate
            && bank.Samples[0].Channels == 3, "Unusual rate or channel count stored wrongly");
        // 20 frames and FMOD's tail of 16, padded.
        require(bank.Samples[0].Data.size() == 224, "PCM16 audio lacks its silent tail");
    }
    // The data starts at a multiple of 32, named or not, as FMOD's own banks have it.
    for (const char* name : {"", "a", "longer"}) {
        const auto bytes = Sound::WriteFsb5Float({tone(name, 40, 6), tone(name, 9)});
        const auto bank = Sound::ReadBank(bytes);
        require((bank.Samples[0].Data.data() - bytes.data()) % 32 == 0 && bytes.size() % 32 == 0, "Sample data is not aligned");
    }
}

void checkEncoders() {
    const std::vector samples{tone("mono", 1000), tone("stereo", 700, 2, 0.9f), tone("wide", 300, 3), tone("one", 1)};
    const std::vector<std::pair<Sound::CodecId, double>> codecs{{Sound::CodecId::Pcm8, 0.004}, {Sound::CodecId::Pcm16, 2e-5},
        {Sound::CodecId::Pcm24, 1e-7}, {Sound::CodecId::Pcm32, 1e-7}, {Sound::CodecId::PcmFloat, 0}, {Sound::CodecId::Fadpcm, 0.005}};
    for (const auto& [codec, limit] : codecs) {
        const auto bytes = Sound::WriteFsb5(codec, samples);
        const auto bank = Sound::ReadBank(bytes);
        require(bank.Codec == static_cast<std::uint32_t>(codec), "Wrong codec written");
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const auto error = difference(Sound::DecodeSample(bank, i), samples[i].Samples);
            if (error > limit) throw std::runtime_error(std::string(Sound::CodecName(bank.Codec)) + " audio differs by " + std::to_string(error));
        }
    }
    auto loud = tone("loud", 600, 1, 1.0f);
    for (std::size_t i = 0; i < 600; ++i) loud.Samples[i] = i % 7 < 3 ? 1.0f : -1.0f;
    const auto bytes = Sound::WriteFsb5(Sound::CodecId::Fadpcm, {loud});
    require(difference(Sound::DecodeSample(Sound::ReadBank(bytes), 0), loud.Samples) < 0.05, "Loud FADPCM audio differs");
    rejection([&] { Sound::WriteFsb5(Sound::CodecId::Mpeg, samples); }, "Codec without an encoder accepted");
}

void checkBankEditor() {
    auto first = tone("first", 3000);
    first.Repeat = Sound::Loop{100, 2999};
    first.Cues = {{10, "start"}, {3000, "end"}};
    auto bytes = Sound::WriteFsb5Vorbis({first, tone("second", 2000, 2), tone("third", 500)});
    // FMOD may leave anything after a cue's name.
    bytes[bytes.find("start") + 7] = 'x';
    const auto original = Sound::ReadBank(bytes);

    Sound::BankEditor editor(bytes);
    require(!editor.IsChanged() && editor.Write() == bytes, "Unchanged sound bank written differently");
    editor.SetName(1, "renamed");
    const auto renamed = editor.Write();
    auto bank = Sound::ReadBank(renamed);
    require(bank.Samples[1].Name == "renamed" && bank.Samples[0].Name == "first", "Sample not renamed");
    for (std::size_t i = 0; i < 3; ++i) {
        require(bank.Samples[i].Data == original.Samples[i].Data, "Renaming a sample changed encoded audio");
    }
    editor.SetName(1, "second");
    auto same = editor.Write();
    same.replace(44, 16, bytes, 44, 16); // The hash covers the 'x' now.
    require(same == bytes, "Metadata of unchanged samples was not kept exactly");
    const auto plain = Sound::WriteFsb5Pcm16(std::vector{first, tone("second", 20, 6)});
    Sound::BankEditor rewritten(plain);
    rewritten.SetName(0, "first");
    require(rewritten.IsChanged() && rewritten.Write() == plain, "Rewritten sound bank differs");

    // Audio of another length, rate and channel count.
    const auto shorter = tone("ignored", 1500, 2, 0.25f);
    editor.Replace(0, {32000, 2, shorter.Samples});
    const auto message = rejection([&] { editor.Write(); }, "Loop past the end of the new audio accepted");
    require(message.find("first") != std::string::npos && message.find("1500") != std::string::npos, "Unclear loop error");
    editor.SetLoop(0, Sound::Loop{5, 1499});
    rejection([&] { editor.Write(); }, "Cue past the end of the new audio accepted");
    editor.SetCues(0, {{10, ""}, {20, ""}});
    require(Sound::ReadBank(editor.Write()).Samples[0].Cues.at(1).Frame == 20, "Unnamed cues lost");
    editor.SetCues(0, {{10, "start"}});
    editor.SetPeak(2, std::nullopt);
    const auto replaced = editor.Write();
    bank = Sound::ReadBank(replaced);
    const auto& sample = bank.Samples[0];
    require(sample.Name == "first" && sample.Frames == 1500 && sample.Rate == 32000 && sample.Channels == 2
        && sample.Repeat->Begin == 5 && sample.Cues.size() == 1 && std::abs(sample.Peak - 0.25f) < 0.001f, "Replaced sample metadata differs");
    require(difference(Sound::DecodeSample(bank, 0), shorter.Samples) < 0.02, "Replaced audio differs");
    require(bank.Samples[1].Data == original.Samples[1].Data && bank.Samples[2].Data == original.Samples[2].Data,
        "Replacing a sample encoded another one");
    require(!Sound::BankEditor(replaced).GetPeak(2), "Removed peak still there");

    editor.Remove(1);
    require(editor.Add(tone("fourth", 800)) == 2, "Wrong index of an added sample");
    const auto map = editor.MapSamples();
    require(map.size() == 3 && map[0] == 0u && !map[1] && map[2] == 1u && !editor.GetOrigin(2), "Wrong sample map");
    const auto changed = editor.Write();
    bank = Sound::ReadBank(changed);
    require(bank.Samples.size() == 3 && bank.Samples[1].Data == original.Samples[2].Data && bank.Samples[2].Name == "fourth",
        "Samples removed or added wrongly");

    Sound::BankEditor converted(bytes);
    converted.Convert(Sound::CodecId::Fadpcm);
    const auto output = converted.Write();
    bank = Sound::ReadBank(output);
    require(bank.Codec == static_cast<std::uint32_t>(Sound::CodecId::Fadpcm) && bank.Samples[0].Repeat
        && bank.Samples[0].Cues.size() == 2 && !bank.Samples[0].VorbisSetup, "Converted metadata differs");
    require(difference(Sound::DecodeSample(bank, 1), Sound::DecodeSample(original, 1)) < 0.005, "Converted audio differs");
    rejection([] { Sound::BankEditor(Sound::CodecId::Vorbis).Write(); }, "Empty sound bank accepted");
}

void checkSoundEditor() {
    const std::vector<std::string> sounds{Sound::WriteFsb5Pcm16(std::vector{tone("a", 100), tone("b", 50), tone("c", 60)}),
        Sound::WriteFsb5Pcm16(std::vector{tone("d", 70)})};
    const auto bank = makeBank(sounds, {{0, 2}, {1, 0}, {0, 0}}, true);
    Bank::SoundEditor editor(bank);
    require(editor.Write() == bank, "Unchanged sounds wrote another bank");

    auto unused = editor;
    unused.Get(0).Remove(0);
    require(rejection([&] { unused.Write(); }, "Removal of a used sample accepted").find("wave {00000003") != std::string::npos,
        "The error does not name the wave");

    editor.Get(0).Remove(1);
    const auto index = editor.Add(Sound::CodecId::PcmFloat);
    editor.Get(index).Add(tone("new", 40));
    const auto output = editor.Write();
    const auto sources = readSources(output);
    require(sources.Banks.size() == 3 && sources.Banks[2].Samples[0].Name == "new", "New sound bank misread");
    Bank::Guid id{};
    for (const auto& [wave, name] : std::vector<std::pair<unsigned char, std::string>>{{1, "c"}, {2, "d"}, {3, "a"}}) {
        id[0] = wave;
        require(sources.Require(id).Name == name, "A wave lost its sample");
    }

    Bank::SoundEditor file(sounds[1]);
    file.Get(0).SetName(0, "renamed");
    require(Sound::ReadBank(file.Write()).Samples[0].Name == "renamed", "FSB5 file not edited");
    rejection([&] { file.Add(Sound::CodecId::Pcm16); }, "Second sound bank added to an FSB5 file");
}

void checkEncryption() {
    const std::vector<std::string> sounds{Sound::WriteFsb5Pcm16(std::vector{tone("a", 100)}), Sound::WriteFsb5Pcm16(std::vector{tone("b", 90)})};
    const auto encrypted = Sound::EncryptFsb5(sounds[0], "Key");
    // 'F' ^ 'K' = 0x0d and 'S' ^ 'e' = 0x36, bits reversed.
    require(encrypted[0] == '\xb0' && encrypted[1] == '\x6c', "Wrong encryption");
    require(Sound::DecryptFsb5(encrypted, "Key") == sounds[0], "Decryption does not undo encryption");

    const auto plain = makeBank(sounds, {{0, 0}, {1, 0}}, true);
    auto bank = plain;
    for (const auto& range : Bank::ReadSoundRanges(plain, Bank::ReadContainer(plain))) {
        bank.replace(range.Offset, range.Size, Sound::EncryptFsb5(plain.substr(range.Offset, range.Size), "Key"));
    }
    require(Bank::HasEncryptedSounds(bank) && !Bank::HasEncryptedSounds(plain), "Encryption not noticed");
    require(Bank::DecryptSounds(bank, "Key") == plain && Bank::DecryptSounds(plain, "") == plain, "Bank decrypted wrongly");
    require(rejection([&] { Bank::SoundEditor{bank}; }, "Encrypted bank read without a key").find("key") != std::string::npos
        && rejection([&] { Bank::SoundEditor(bank, "key"); }, "Encrypted bank read with a wrong key").find("key") != std::string::npos,
        "Unclear key error");

    Bank::SoundEditor editor(bank, "Key");
    require(editor.Write() == bank, "Unchanged encrypted bank written differently");
    editor.Get(1).SetName(0, "renamed");
    editor.Get(editor.Add(Sound::CodecId::Pcm16)).Add(tone("new", 40));
    const auto output = editor.Write();
    require(output.find("FSB5") == std::string::npos, "Edited sounds were left without encryption");
    const auto sources = Bank::DecryptSounds(output, "Key");
    const auto read = readSources(sources);
    require(read.Banks.size() == 3 && read.Banks[1].Samples[0].Name == "renamed" && read.Banks[2].Samples[0].Name == "new",
        "Edited encrypted bank misread");
}
}
void CheckSoundEditor() {
    checkSoundChunks();
    checkLayout();
    checkEncoders();
    checkBankEditor();
    checkSoundEditor();
    checkEncryption();
}
