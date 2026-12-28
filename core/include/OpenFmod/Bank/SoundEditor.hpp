#ifndef OPENFMOD_BANK_SOUND_EDITOR_HPP
#define OPENFMOD_BANK_SOUND_EDITOR_HPP
#include "OpenFmod/Sound/Editor.hpp"
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank {
// Whether a `.bank` or `.fsb` file holds a sound bank that is not plain FSB5.
bool HasEncryptedSounds(std::string_view bytes);

// Decrypt the sound banks of a `.bank` or `.fsb` file in place, so that it can be
// read as usual. Plain ones are left alone. Throws FormatError when one stays unreadable.
std::string DecryptSounds(std::string_view bytes, std::string_view key);

// The sound banks of a `.bank` or `.fsb` file, open for editing. Events, timelines
// and the wave table are not edited, except that waves follow samples that move.
class SoundEditor {
public:
    // An encrypted file needs its key and is encrypted with it again.
    explicit SoundEditor(std::string bytes, std::string_view key = {});
    std::size_t Count() const;
    Sound::BankEditor& Get(std::size_t index);
    const Sound::BankEditor& Get(std::size_t index) const;
    // Append an empty sound bank to a `.bank` file and return its index.
    std::size_t Add(Sound::CodecId codec);
    // Without a change the result is the original file, byte for byte. Throws
    // FormatError when a wave uses a removed sample.
    std::string Write() const;
private:
    std::shared_ptr<const std::string> source; // Decrypted.
    std::string key;
    std::vector<bool> encrypted;
    std::vector<Sound::BankEditor> banks;
    bool isBank{};
};
}
#endif
