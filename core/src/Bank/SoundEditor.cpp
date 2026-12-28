#include "OpenFmod/Bank/SoundEditor.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/Patcher.hpp"
#include "OpenFmod/Bank/Sources.hpp"
#include "OpenFmod/Sound/Encryption.hpp"
#include <algorithm>
namespace OpenFmod::Bank {
namespace {
bool isContainer(std::string_view bytes) { return bytes.substr(0, 4) == "RIFF"; }

std::vector<SoundRange> findSounds(std::string_view bytes) {
    if (!isContainer(bytes)) return {{0, bytes.size(), 0}};
    return ReadSoundRanges(bytes, ReadContainer(bytes));
}
}
bool HasEncryptedSounds(std::string_view bytes) {
    const auto ranges = findSounds(bytes);
    return std::any_of(ranges.begin(), ranges.end(), [&](const auto& range) {
        return !Sound::IsFsb5(bytes.substr(range.Offset, range.Size));
    });
}
std::string DecryptSounds(std::string_view bytes, std::string_view key) {
    std::string result(bytes);
    for (const auto& range : findSounds(bytes)) {
        const auto sound = bytes.substr(range.Offset, range.Size);
        if (Sound::IsFsb5(sound)) continue;
        if (key.empty()) {
            throw FormatError(isContainer(bytes) ? "A sound bank is encrypted or damaged: its key is needed"
                : "Neither a RIFF bank nor a plain FSB5 sound bank: an encrypted one needs its key");
        }
        result.replace(range.Offset, range.Size, Sound::DecryptFsb5(sound, key));
    }
    return result;
}

SoundEditor::SoundEditor(std::string bytes, std::string_view key) : key(key), isBank(isContainer(bytes)) {
    const auto ranges = findSounds(bytes);
    for (const auto& range : ranges) {
        encrypted.push_back(!Sound::IsFsb5(std::string_view(bytes).substr(range.Offset, range.Size)));
    }
    if (std::find(encrypted.begin(), encrypted.end(), true) != encrypted.end()) bytes = DecryptSounds(bytes, key);
    source = std::make_shared<const std::string>(std::move(bytes));
    for (const auto& range : ranges) {
        banks.emplace_back(source, std::string_view(*source).substr(range.Offset, range.Size));
    }
}
std::size_t SoundEditor::Count() const { return banks.size(); }
Sound::BankEditor& SoundEditor::Get(std::size_t index) {
    if (index >= banks.size()) throw FormatError("Sound bank index out of range: " + std::to_string(index));
    return banks[index];
}
const Sound::BankEditor& SoundEditor::Get(std::size_t index) const {
    if (index >= banks.size()) throw FormatError("Sound bank index out of range: " + std::to_string(index));
    return banks[index];
}
std::size_t SoundEditor::Add(Sound::CodecId codec) {
    if (!isBank) throw FormatError("An FSB5 file cannot hold a second sound bank");
    banks.emplace_back(codec);
    return banks.size() - 1;
}
std::string SoundEditor::Write() const {
    SoundPatch patch;
    for (std::size_t index = 0; index < banks.size(); ++index) {
        const auto& bank = banks[index];
        if (index >= encrypted.size()) {
            patch.Added.push_back(bank.Write());
        } else if (bank.IsChanged()) {
            patch.Replaced.emplace(index, bank.Write());
            const auto map = bank.MapSamples();
            for (std::size_t sample = 0; sample < map.size(); ++sample) {
                if (map[sample] == sample) continue;
                patch.Samples.emplace(index, map);
                break;
            }
        }
    }
    std::string result;
    if (patch.Replaced.empty() && patch.Added.empty()) result = *source;
    else if (isBank) result = PatchSounds(*source, patch);
    else result = std::move(patch.Replaced.begin()->second);

    // Added banks follow the others: a file has one key for all of its sounds.
    const bool encryptAdded = std::find(encrypted.begin(), encrypted.end(), true) != encrypted.end();
    if (encryptAdded) {
        const auto ranges = findSounds(result);
        for (std::size_t index = 0; index < ranges.size(); ++index) {
            if (index < encrypted.size() && !encrypted[index]) continue;
            const auto& range = ranges[index];
            result.replace(range.Offset, range.Size,
                Sound::EncryptFsb5(std::string_view(result).substr(range.Offset, range.Size), key));
        }
    }
    return result;
}
}
