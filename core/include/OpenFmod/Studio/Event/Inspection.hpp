#ifndef OPENFMOD_STUDIO_EVENT_INSPECTION_HPP
#define OPENFMOD_STUDIO_EVENT_INSPECTION_HPP
#include "OpenFmod/Studio/Project/Library.hpp"
namespace OpenFmod::Studio {
bool IsEventOneshot(const Library& library, const Bank::Guid& event);
// How far ahead an event schedules its sounds: the largest mode of its own and
// of the events nested in it.
std::uint32_t EventScheduling(const Library& library, const Bank::Guid& event);
}
#endif
