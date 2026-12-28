#ifndef OPENFMOD_BANK_DOCUMENTJSON_HPP
#define OPENFMOD_BANK_DOCUMENTJSON_HPP
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include <string>
#include <string_view>
namespace OpenFmod::Bank {
// Everything the bank says about its events, buses, parameters and waves, with
// the GUIDs that edits refer to. `strings` may be empty.
std::string ExportProject(std::string_view bank, std::string_view strings = {});
// Applies a JSON array of operations in order, each an object with an "op". When
// one of them fails, the editor stays as it was.
// Returns a JSON array with the identity that each one made, or null. A later
// operation may refer to it as "$name" when the earlier one says "as": "name", and
// to the first track, the master track or the first instrument of an event as
// "$name.track", "$name.master" and "$name.instrument".
std::string ApplyOperations(DocumentEditor& editor, std::string_view json);
}
#endif
