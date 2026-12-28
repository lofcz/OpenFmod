#ifndef OPENFMOD_BINARY_MD5_HPP
#define OPENFMOD_BINARY_MD5_HPP
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
namespace OpenFmod::Binary {
// The MD5 digest (RFC 1321), which FSB5 headers hold. It finds changes, not forgeries.
std::array<std::uint8_t, 16> Md5(std::string_view bytes);
std::string FormatHex(const std::array<std::uint8_t, 16>& digest);
}
#endif
