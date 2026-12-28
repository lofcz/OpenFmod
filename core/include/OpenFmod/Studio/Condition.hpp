#ifndef OPENFMOD_STUDIO_CONDITION_HPP
#define OPENFMOD_STUDIO_CONDITION_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include <functional>
#include <optional>
#include <variant>
#include <vector>
namespace OpenFmod::Studio {
class Condition {
public:
    explicit Condition(std::string_view bytes);
    bool Evaluate(const std::function<float(const Bank::Guid&)>& parameter, bool stopping) const;
    // Adds the parameters it reads, each once.
    void Collect(std::vector<Bank::Guid>& parameters) const;
    // A parameter within a range, or whether the event was told to stop.
    struct Term {
        std::optional<Bank::Guid> Parameter;
        float Minimum{};
        float Maximum{};
        bool IncludesMaximum{};
        bool Inverted{};
    };
    struct Terms {
        std::vector<Term> Entries; // None: always met.
        bool MatchesAny{};
    };
    // Empty for conditions of another shape than FMOD Studio writes.
    std::optional<Terms> GetTerms() const;
private:
    struct Instruction {
        std::uint32_t Word{};
        Bank::Guid Parameter{};
        float First{};
        float Second{};
    };
    using Value = std::variant<std::monostate, bool, float>;
    Value evaluate(std::size_t& position, const std::function<float(const Bank::Guid&)>& parameter, bool stopping) const;
    static Value apply(Value current, Value argument, std::uint32_t operation);
    std::vector<Instruction> instructions;
};
}
#endif
