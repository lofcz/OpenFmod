#ifndef OPENFMOD_BANK_CATALOG_HPP
#define OPENFMOD_BANK_CATALOG_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include <string>
#include <string_view>
#include <vector>
namespace OpenFmod::Bank {
struct CatalogEntry {
    Guid Id{};
    std::string Path;
};
std::vector<CatalogEntry> ReadCatalog(std::string_view bytes);

// Encode a list of (Guid, Path) catalog entries into an FMOD Studio `STDT` Radix Trie payload.
std::string WriteCatalog(const std::vector<CatalogEntry>& entries);

// Build a complete RIFF/FEV `.strings.bank` containing the encoded `STDT` Radix Trie catalog.
// If `bankId` is all zeroes, a deterministic non-zero GUID is derived from the catalog payload.
std::string WriteStringsBank(const std::vector<CatalogEntry>& entries, const Guid& bankId = {}, std::uint32_t version = 140);
}
#endif
