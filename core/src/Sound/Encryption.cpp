#include "OpenFmod/Sound/Encryption.hpp"
#include "OpenFmod/Binary/Reader.hpp"
namespace OpenFmod::Sound {
namespace {
// Every byte of the bank, from its first, is combined with the repeated key and
// then stored with its bits in reverse order. The scheme was learned from
// vgmstream (ISC licence), src/meta/fsb_encrypted_streamfile.h; no code is copied.
char reverseBits(unsigned value) {
    unsigned result = 0;
    for (unsigned bit = 0; bit < 8; ++bit) result |= (value >> bit & 1u) << (7 - bit);
    return static_cast<char>(result);
}
unsigned byteAt(std::string_view bytes, std::size_t index) {
    return static_cast<unsigned char>(bytes[index % bytes.size()]);
}
void requireKey(std::string_view key) {
    if (key.empty()) throw FormatError("The sound bank key is empty");
}
}
bool IsFsb5(std::string_view bytes) { return bytes.substr(0, 4) == "FSB5"; }
std::string DecryptFsb5(std::string_view bytes, std::string_view key) {
    requireKey(key);
    std::string result(bytes);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        const auto plain = static_cast<unsigned char>(reverseBits(byteAt(bytes, index)));
        result[index] = static_cast<char>(plain ^ byteAt(key, index));
        if (index == 3 && !IsFsb5(result)) break;
    }
    if (!IsFsb5(result)) throw FormatError("The key does not decrypt the sound bank: it is wrong, or the bank is damaged");
    return result;
}
std::string EncryptFsb5(std::string_view bytes, std::string_view key) {
    requireKey(key);
    std::string result(bytes);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        result[index] = reverseBits(byteAt(bytes, index) ^ byteAt(key, index));
    }
    return result;
}
}
