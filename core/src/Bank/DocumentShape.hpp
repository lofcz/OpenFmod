#ifndef OPENFMOD_BANK_DOCUMENTSHAPE_HPP
#define OPENFMOD_BANK_DOCUMENTSHAPE_HPP
#include "OpenFmod/Bank/Document.hpp"
#include "OpenFmod/Bank/Identity.hpp"
#include <array>
#include <string>
#include <string_view>
namespace OpenFmod::Bank::Detail {
// The collections of a project in the order in which FMOD writes and reads
// them. All of them are there, also when they are empty.
constexpr std::array<std::string_view, 29> CollectionOrder{"IBSS", "GBSS", "RBSS", "PRTS", "MBSS", "BEFX", "PEFX", "SEFX", "SCFX",
    "VCAS", "EVTS", "TLNS", "PMLS", "PRMS", "CTRS", "CRVS", "MPGS", "MUIS", "SPIS", "PRIS", "EVIS", "WAIS", "EFIS", "CMDS", "SLNS",
    "LWVS", "WAVS", "SNAS", "MODS"};
// A bank without content. `strings` is the payload of STDT, `sounds` an FSB5 or nothing.
std::string EmptyBank(std::uint32_t version, const Guid& id, std::string_view strings, std::string_view sounds);
// A bus without effects. A mixer bus belongs to the project, others to an event.
Document::Node BusNode(Document& bank, std::string_view form, const Guid& id, const Guid& parent, std::uint32_t channelLayout, bool mixer);
}
#endif
