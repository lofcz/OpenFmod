#ifndef OPENFMOD_STUDIO_PARAMETER_SCOPE_HPP
#define OPENFMOD_STUDIO_PARAMETER_SCOPE_HPP
#include "OpenFmod/Studio/Parameter/State.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
namespace OpenFmod::Studio {
class ParameterScope {
public:
    explicit ParameterScope(const Library& library);
    ParameterScope(const Library& library, const Event& event, ParameterScope& globals);
    void Refresh(const Library& library);
    void Inherit(const ParameterScope& parent, const Instrument& instrument);
    float GetValue(const Bank::Guid& id) const;
    float GetTarget(const Bank::Guid& id) const;
    Bank::Guid FindId(const std::string& name) const;
    void SetValue(const Bank::Guid& id, float value, bool immediate = false);
    void SetAutomaticValue(const Bank::Guid& id, float value, bool immediate = false);
    void SetAutomaticDistance(float value);
    // Apply current targets and any values set before time passes without their seek speed.
    void Begin();
    void Advance(double seconds);
private:
    struct Entry {
        std::shared_ptr<ParameterState> State;
        bool Owned{};
    };
    const Entry& require(const Bank::Guid& id) const;
    void add(std::shared_ptr<const Parameter> model, ParameterScope* globals);
    std::map<Bank::Guid, Entry> entries;
    std::map<std::string, Bank::Guid> names;
    const Library* refreshedLibrary{};
    std::uint64_t refreshedRevision{};
    bool global;
    bool beginning{};
};
}
#endif
