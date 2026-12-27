#ifndef OPENFMOD_STUDIO_PARAMETER_SCOPE_HPP
#define OPENFMOD_STUDIO_PARAMETER_SCOPE_HPP
#include "OpenFmod/Studio/Parameter/State.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include <functional>
namespace OpenFmod::Studio {
class ParameterScope {
public:
    explicit ParameterScope(const Library& library, std::function<float()> random = {});
    ParameterScope(const Library& library, const Event& event, ParameterScope& globals, std::function<float()> random = {});
    void Refresh(const Library& library);
    void Inherit(const ParameterScope& parent, const Instrument& instrument);
    float GetValue(const Bank::Guid& id) const;
    float GetTarget(const Bank::Guid& id) const;
    Bank::Guid FindId(const std::string& name) const;
    void SetValue(const Bank::Guid& id, float value, bool immediate = false);
    void SetAutomaticValue(const Bank::Guid& id, float value, bool immediate = false);
    void SetAutomaticDistance(float value);
    void SetTempo(float beatsPerMinute, std::uint32_t tick = 0);
    void Release();
    // Apply current targets and any values set before time passes without their seek speed.
    void Begin();
    void Advance(double seconds);
private:
    struct Entry {
        std::shared_ptr<ParameterState> State;
        bool Owned{};
    };
    const Entry& require(const Bank::Guid& id) const;
    void add(const Library& library, std::shared_ptr<const Parameter> model, ParameterScope* globals, float tempo);
    std::map<Bank::Guid, Entry> entries;
    std::map<std::string, Bank::Guid> names;
    std::function<float()> random;
    const Library* refreshedLibrary{};
    std::uint64_t refreshedRevision{};
    bool global;
    bool beginning{};
};
}
#endif
