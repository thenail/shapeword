#pragma once

// Formulas in scene descriptions: "=i*0.3", "{i + 1}" in a name. A small language of expressions that reads like
// Python's, with no statements and no access to anything but the names it is given.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace shapeword::detail {

struct FormulaNode;

// What all formulas of one description share: those already read, and how much more may be worked out.
class FormulaBudget {
public:
    explicit FormulaBudget(std::int64_t steps = 3'000'000) : steps_(steps) {}
    void spend(std::int64_t steps = 1);
    const FormulaNode& read(const std::string& text);

private:
    friend class FormulaScope;
    const std::string& kept(const std::string& text);
    std::int64_t steps_;
    int depth_ = 0, working_ = 0;            // levels of values; formulas being worked out
    const std::string* failed_ = nullptr;    // the innermost formula something went wrong in
    std::set<std::string> texts_;
    std::map<std::string, std::shared_ptr<const FormulaNode>> read_;
};

// Where random numbers come from: `salt` is the use of a part, `who` asks when no key is given.
struct FormulaChance {
    std::string salt, who;
    int count = 0;
};

// The names a formula can use. Values are worked out when first asked for, so their order does not matter.
class FormulaScope {
public:
    explicit FormulaScope(FormulaBudget& budget) : budget_(budget) {}
    // Within another: what is not found here is looked for there.
    explicit FormulaScope(FormulaScope* parent) : parent_(parent), budget_(parent->budget_), chance(parent->chance) {}
    FormulaScope(const FormulaScope&) = delete;

    // {name: value or formula}; "w(i)": a formula is a function.
    void define(const nlohmann::json& values, const char* what);
    void set(const std::string& name, nlohmann::json value);
    nlohmann::json find(const std::string& name);

    // `text` is an expression, without the "=".
    nlohmann::json work(const std::string& text);
    // A value with its formulas worked out, wherever they are in it. `place` keeps its random numbers apart from others'.
    nlohmann::json fill(const nlohmann::json& value, const std::string& place = {});
    // Text with each {expression} in it replaced by its value; {{ and }} are braces.
    std::string text(const std::string& text);

private:
    struct Function {
        std::vector<std::string> params;
        std::string body;
    };
    nlohmann::json step(const FormulaNode& node);
    nlohmann::json called(const FormulaNode& node);
    nlohmann::json other(const FormulaNode& node);
    nlohmann::json call(const std::string& name, const std::vector<nlohmann::json>& args);
    void loop(const FormulaNode& node, std::size_t clause, nlohmann::json& out);
    double chance_of(const std::vector<nlohmann::json>& args, std::size_t keys, const nlohmann::json& range);

    FormulaScope* parent_ = nullptr;
    FormulaBudget& budget_;
    std::map<std::string, nlohmann::json> raw_, values_;
    std::map<std::string, Function> functions_;
    std::set<std::string> busy_;

public:
    FormulaChance chance;
};

// Whether there is a formula anywhere in `value`, or {{ and }} that stand for braces.
bool has_formula(const nlohmann::json& value);
// Whether `text` uses `name` as a name.
bool formula_uses(std::string_view text, std::string_view name);

}  // namespace shapeword::detail
