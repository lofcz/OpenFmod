#ifndef OPENFMOD_BANK_INSPECTOR_HPP
#define OPENFMOD_BANK_INSPECTOR_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include <string>
#include <string_view>
namespace OpenFmod::Bank {
// Format a 16-byte FMOD GUID using standard mixed-endian FMOD notation:
// "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}".
std::string FormatGuid(const Guid& id);

// Parse a standard mixed-endian FMOD GUID string (with or without enclosing braces).
Guid ParseGuid(std::string_view text);

// Inspect a `.bank`, `.strings.bank`, or raw `.fsb` (FSB5) buffer and return structured JSON.
std::string InspectBank(std::string_view bytes);
}
#endif
