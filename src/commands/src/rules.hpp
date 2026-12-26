#pragma once

// Scene descriptions with rules: values by name, parts made once and used many times, entries that repeat, and
// formulas. The scene keeps the rules as they were written; what they come to are ordinary objects.

#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

class Rules {
public:
    // The scene's rules, less those of which no object is left.
    explicit Rules(const Scene& scene);

    // Takes in what `document` says with rules and returns the plain description it comes to: of what was made by
    // rules before, only what differs now. Throws std::invalid_argument; then nothing of this may be kept.
    nlohmann::json apply(nlohmann::json document, const Scene& scene);

    // After that was applied: notes how the objects are now, to tell later which were changed by other means.
    void keep(const Scene& scene);

    bool empty() const { return entries_.empty() && vars_.empty() && parts_.empty(); }
    // The text a scene keeps them as; "" for none.
    std::string text() const;

    // Objects made by a repeat, by the name it was written with ("Book {i}").
    const std::map<std::string, std::string>& groups() const { return all_.groups; }
    // A copy of `names`, each name of a repeat replaced by its objects.
    nlohmann::json spread(const nlohmann::json& names) const;
    // The scene's document, objects made by rules shown as the rules they come from, and by themselves only where
    // they were changed since.
    void fold(nlohmann::json& document, const Scene& scene) const;

private:
    struct Expanded {
        std::map<std::string, nlohmann::json> objects;
        std::map<std::string, std::string> groups, sources;  // object: its repeat; object: its entry in entries_
    };
    Expanded expand() const;
    bool changed_by_hand(const Scene& scene, const std::string& name) const;
    bool is_group(const nlohmann::json& name) const;
    nlohmann::json without_groups(const nlohmann::json& value) const;
    std::string rule_of(const std::string& name) const;
    std::string owner_of(const std::string& name) const;

    nlohmann::json vars_ = nlohmann::json::object(), parts_ = nlohmann::json::object(), entries_ = nlohmann::json::object();
    nlohmann::json made_ = nlohmann::json::object();  // object: its signature when made; "" once changed by hand
    std::set<std::string> by_hand_;
    Expanded all_;
};

// A tool's answer made short: what is said of many objects of one repeat is said once.
nlohmann::json summed_up(const nlohmann::json& answer, const std::map<std::string, std::string>& groups);

}  // namespace shapeword::detail
