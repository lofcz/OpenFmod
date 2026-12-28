#ifndef OPENFMOD_SOUND_ENCRYPTION_HPP
#define OPENFMOD_SOUND_ENCRYPTION_HPP
#include <string>
#include <string_view>
namespace OpenFmod::Sound {
// Whether the bytes start as a plain FSB5 bank. An encrypted one does not.
bool IsFsb5(std::string_view bytes);

// Decrypt an FSB5 bank with the key it was built with. Throws FormatError when
// the key is empty or the result is not an FSB5 bank.
std::string DecryptFsb5(std::string_view bytes, std::string_view key);
std::string EncryptFsb5(std::string_view bytes, std::string_view key);
}
#endif
