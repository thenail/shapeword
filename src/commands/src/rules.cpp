#include "rules.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <stdexcept>
#include <utility>

#include "formula.hpp"
#include "scene_commands.hpp"

namespace shapeword::detail {

using nlohmann::json;

namespace {

constexpr std::size_t kMostObjects = 4000;
constexpr int kDeepestPart = 8;
constexpr int kDeepestValue = 40;
constexpr std::size_t kFew = 4;  // so many objects of a repeat are still named one by one

[[noreturn]] void wrong(const std::string& message) { throw std::invalid_argument(message); }

void check_depth(const json& value, int left = kDeepestValue) {
    if (!value.is_structured()) return;
    if (left == 0) wrong("the description is nested too deep");
    for (const json& v : value) check_depth(v, left - 1);
}

// Words of an entry that say what to make of it and are not the object's own.
bool is_rule_word(const std::string& key) { return key == "repeat" || key == "let" || key == "if" || key == "part"; }

// Fields whose text names other objects.
bool names_objects(const std::string& key) {
    static const std::set<std::string> all = {"parent", "on", "inside", "against", "beside", "between", "facing", "frames", "look_at", "copy", "scatter", "over",
                                              "avoid_objects", "object", "objects", "focus_on", "track", "path", "target", "aligned", "rooted"};
    return all.contains(key);
}

const std::set<std::string>& relation_words() {
    static const std::set<std::string> all = {"on", "rooted", "at", "tilt", "gap", "inside", "against", "beside", "between", "t", "facing", "nudge", "settle", "aligned"};
    return all;
}

// `given` laid over `kept`, however deep; null takes a field out.
void lay_over(json& kept, const json& given) {
    if (!kept.is_object() || !given.is_object()) {
        kept = given;
        return;
    }
    for (const auto& [key, value] : given.items()) {
        if (value.is_null()) kept.erase(key);
        else if (key == "repeat" || !kept.contains(key)) kept[key] = value;
        else if (key == "make" && value.is_object() && kept[key].is_object() && !made_by(value).empty() && made_by(value) != made_by(kept[key])) kept[key] = value;
        else if (key == "material" && kept[key].is_string() && value.is_object()) {
            json material = {{"preset", kept[key]}};
            lay_over(material, value);
            kept[key] = std::move(material);
        } else lay_over(kept[key], value);
    }
}

// Names of objects of the same part turned into their full names.
json renamed(const json& value, const std::map<std::string, std::string>& names, bool refers) {
    if (value.is_object()) {
        json out = json::object();
        for (const auto& [key, v] : value.items()) out[key] = renamed(v, names, refers || names_objects(key));
        return out;
    }
    if (value.is_array()) {
        json out = json::array();
        for (const json& v : value) out.push_back(renamed(v, names, refers));
        return out;
    }
    if (!refers || !value.is_string()) return value;
    const auto it = names.find(value.get<std::string>());
    return it == names.end() ? value : json(it->second);
}

bool repeats(const json& entry) { return entry.is_object() && entry.contains("repeat"); }

// The names of a repeat, each after those its values use.
std::vector<std::string> in_order(const json& repeat) {
    if (!repeat.is_object() || repeat.empty()) wrong("'repeat' is {\"i\": how many, a list, or a formula}");
    std::vector<std::string> left, out;
    for (const auto& [name, unused] : repeat.items()) left.push_back(name);
    while (!left.empty()) {
        const auto free = std::find_if(left.begin(), left.end(), [&](const std::string& name) {
            const std::string text = repeat[name].dump(-1, ' ', false, json::error_handler_t::replace);
            return std::none_of(left.begin(), left.end(), [&](const std::string& other) { return other != name && formula_uses(text, other); });
        });
        if (free == left.end()) wrong("the values of 'repeat' use each other in a circle");
        out.push_back(*free);
        left.erase(free);
    }
    return out;
}

class Expander {
public:
    Expander(const json& vars, const json& parts, std::map<std::string, json>& out, std::map<std::string, std::string>& groups, std::map<std::string, std::string>& sources)
        : vars_(vars), parts_(parts), out_(out), groups_(groups), sources_(sources) {}

    void rule(const std::string& name, const json& entry) {
        FormulaScope world(budget_);
        world.define(vars_, "vars");
        std::map<std::string, json> made;
        std::map<std::string, std::string> groups;
        this->entry(name, entry, world, made, groups, 0);
        for (auto& [object, fields] : made) {
            if (out_.contains(object)) wrong("two entries make an object called '" + object + "'");
            sources_[object] = name;
            out_[object] = std::move(fields);
        }
        groups_.merge(groups);
        if (out_.size() > kMostObjects) too_many();
    }

private:
    [[noreturn]] static void too_many() { wrong("the rules come to more than " + std::to_string(kMostObjects) + " objects"); }

    // Calls `work` with a scope for each turn of a repeat.
    void turns(const json& repeat, const std::vector<std::string>& names, std::size_t k, FormulaScope& scope, const std::function<void(FormulaScope&)>& work) {
        if (k == names.size()) return work(scope);
        json values = scope.fill(repeat[names[k]], "/repeat/" + names[k]);
        if (values.is_number()) {
            const double count = values.get<double>();
            if (count != std::floor(count)) wrong("repeat '" + names[k] + "' must be a whole number, not " + values.dump());
            if (count > 100'000.0) too_many();
            values = json::array();
            for (std::int64_t i = 0; i < static_cast<std::int64_t>(count); ++i) values.push_back(i);
        }
        if (!values.is_array()) wrong("repeat '" + names[k] + "' must be a count, a list or a formula");
        for (const json& v : values) {
            FormulaScope inner(&scope);
            inner.set(names[k], v);
            turns(repeat, names, k + 1, inner, work);
        }
    }

    void entry(std::string name, const json& raw, FormulaScope& scope, std::map<std::string, json>& out, std::map<std::string, std::string>& groups, int depth) {
        const std::string written = name;
        if (raw.is_object() && raw.contains("repeat") && raw["repeat"].is_object() && name.find('{') == std::string::npos) {
            for (const auto& [n, unused] : raw["repeat"].items()) name += " {" + n + "}";
        }
        const std::string group = name;
        try {
            if (!raw.is_object()) wrong("an entry must be an object of fields");
            if (depth > kDeepestPart) wrong("parts are used in each other too deep");
            const auto one = [&](FormulaScope& turn) {
                const std::string full = turn.text(name);
                FormulaScope own(&turn);
                own.chance = {turn.chance.salt, full, 0};
                if (raw.contains("let") && !raw["let"].is_null()) own.define(raw["let"], "let");
                if (raw.contains("if")) {
                    const json keep = own.fill(raw["if"], "/if");
                    if (keep.is_null() || keep == json(false) || (keep.is_number() && keep.get<double>() == 0.0)) return;
                }
                if (raw.contains("part")) return part(full, raw, own, out, groups, group, depth);
                if (out.contains(full)) {
                    wrong("two objects would be called '" + full + "': put every name of 'repeat' in the entry's name, as \"" + name.substr(0, name.find(" {")) + " {i}\"");
                }
                json fields = json::object();
                for (const auto& [key, value] : raw.items()) {
                    if (!is_rule_word(key)) fields[key] = own.fill(value, "/" + key);
                }
                out[full] = std::move(fields);
                groups[full] = group;
                if (out.size() > kMostObjects) too_many();
            };
            if (!raw.contains("repeat")) return one(scope);
            const std::vector<std::string> names = in_order(raw["repeat"]);
            turns(raw["repeat"], names, 0, scope, one);
        } catch (const std::exception& e) {
            const std::string message = e.what();
            if (!message.empty() && message[0] == '\'') throw;  // told where already
            wrong("'" + written + "': " + message);
        }
    }

    // The object that stands for the whole part: it gets the entry's name, place and other fields.
    static std::string main_of(const std::string& which, const json& part, const json& objects) {
        if (part.contains("main")) {
            if (!part["main"].is_string() || !objects.contains(part["main"].get<std::string>())) wrong("part '" + which + "': 'main' must name one of its objects");
            const std::string name = part["main"].get<std::string>();
            if (repeats(objects[name]) || name.find('{') != std::string::npos) wrong("part '" + which + "': its main object '" + name + "' cannot repeat");
            return name;
        }
        std::vector<std::string> single;
        for (const auto& [name, entry] : objects.items()) {
            if (!repeats(entry) && name.find('{') == std::string::npos) single.push_back(name);
        }
        if (single.size() == 1) return single[0];
        wrong("part '" + which + "': say which of its objects the others belong to, with \"main\": \"" + (single.empty() ? "Body" : single[0]) + "\"");
    }

    void part(const std::string& full, const json& raw, FormulaScope& scope, std::map<std::string, json>& out, std::map<std::string, std::string>& groups,
              const std::string& group, int depth) {
        const json asked = scope.fill(raw["part"], "/part");
        const std::string which = asked.is_string() ? asked.get<std::string>() : asked.dump();
        if (!parts_.contains(which)) {
            std::string known;
            for (const auto& [name, unused] : parts_.items()) known += (known.empty() ? "; there are " : ", ") + name;
            wrong("there is no part '" + which + "'" + known);
        }
        const json& part = parts_[which];
        const json params = part.value("params", json::object());
        json objects = part.value("objects", json::object());
        if (raw.contains("objects")) lay_over(objects, raw["objects"]);
        if (!objects.is_object() || objects.empty()) wrong("part '" + which + "' has no objects");
        const std::string main = main_of(which, part, objects);

        FormulaScope world(budget_);
        world.define(vars_, "vars");
        FormulaScope inner(&world);
        inner.chance = {scope.chance.salt + "|" + full, full, 0};
        inner.define(params, "params");
        for (const auto& [key, value] : raw.items()) {
            if (params.contains(key)) inner.set(key, scope.fill(value, "/" + key));
        }
        if (params.contains("seed")) inner.chance.salt = "seed " + inner.find("seed").dump();
        if (part.contains("let")) inner.define(part["let"], "let");

        std::map<std::string, json> local;
        std::map<std::string, std::string> local_groups;
        for (const auto& [name, entry] : objects.items()) this->entry(name, entry, inner, local, local_groups, depth + 1);
        if (!local.contains(main)) wrong("part '" + which + "': its main object '" + main + "' cannot be left out with 'if'");
        std::map<std::string, std::string> names;
        for (const auto& [name, unused] : local) names[name] = name == main ? full : full + " " + name;
        for (const auto& [name, plain] : local) {
            json fields = renamed(plain, names, false);
            if (name == main) {
                json own = json::object();
                for (const auto& [key, value] : raw.items()) {
                    if (!params.contains(key) && !is_rule_word(key) && key != "objects") own[key] = scope.fill(value, "/" + key);
                }
                lay_over(fields, own);
            } else if (!fields.contains("parent")) {
                fields["parent"] = full;
            }
            const std::string& object = names[name];
            if (out.contains(object)) wrong("two objects would be called '" + object + "'");
            out[object] = std::move(fields);
            groups[object] = name == main ? group : group + " " + local_groups[name];
            if (out.size() > kMostObjects) too_many();
        }
    }

    const json &vars_, &parts_;
    std::map<std::string, json>& out_;
    std::map<std::string, std::string>&groups_, &sources_;
    FormulaBudget budget_;
};

// The fields of `now` that are otherwise than in `before`: null for one that is gone.
json changed_fields(const json& before, const json& now) {
    json out = json::object();
    for (const auto& [key, value] : now.items()) {
        if (!before.contains(key) || before[key] != value) out[key] = value;
    }
    for (const auto& [key, unused] : before.items()) {
        if (!now.contains(key)) out[key] = nullptr;
    }
    return out;
}

// The same, however deep.
json changed_deep(const json& before, const json& now) {
    if (!before.is_object() || !now.is_object()) return now;
    json out = changed_fields(before, now);
    for (auto& [key, value] : out.items()) {
        if (value.is_object() && before.contains(key)) value = changed_deep(before[key], value);
    }
    return out;
}

// What `now` says otherwise than `before`: null for a field that is gone.
json difference(const json& before, const json& now) {
    json out = json::object();
    bool related = false;
    for (const auto& [key, value] : now.items()) {
        if (before.contains(key) && before[key] == value) continue;
        const bool both = before.contains(key) && before[key].is_object() && value.is_object();
        if (both && key == "make" && made_by(before[key]) == made_by(value) && !made_by(value).empty() && made_by(value) != "copy" && made_by(value) != "scatter") {
            out[key] = made_by(value) == "body" ? changed_deep(before[key], value) : changed_fields(before[key], value);
        } else if (both && key == "material" && before[key].value("preset", json()) == value.value("preset", json())) {
            out[key] = changed_fields(before[key], value);
            const bool gone = std::any_of(out[key].begin(), out[key].end(), [](const json& v) { return v.is_null(); });
            if (gone && value.contains("preset")) out[key] = value;  // the preset gives what is no longer said
        } else {
            out[key] = value;
        }
        related = related || relation_words().contains(key);
    }
    for (const auto& [key, unused] : before.items()) {
        if (now.contains(key)) continue;
        out[key] = nullptr;
        related = related || relation_words().contains(key);
    }
    // What says where a thing stands is understood together.
    for (const auto& [key, value] : now.items()) {
        if (related && relation_words().contains(key)) out[key] = value;
    }
    return out;
}

void take_names(json& kept, const json& given, const char* what) {
    if (!given.is_object()) wrong(std::string("'") + what + "' must be an object by name");
    lay_over(kept, given);
}

}  // namespace

Rules::Rules(const Scene& scene) {
    if (!scene.rules()) return;
    const json kept = json::parse(*scene.rules(), nullptr, false);
    if (!kept.is_object()) return;
    vars_ = kept.value("vars", json::object());
    parts_ = kept.value("parts", json::object());
    entries_ = kept.value("objects", json::object());
    made_ = kept.value("made", json::object());
    try {
        for (const json* part : {&vars_, &parts_, &entries_, &made_}) {
            if (!part->is_object()) wrong("not an object");
            check_depth(*part);
        }
        for (const auto& [name, part] : parts_.items()) {
            if (!part.is_object()) wrong("not a part");
        }
        all_ = expand();
    } catch (const std::exception&) {  // from a file that was changed by hand: the objects are all there
        vars_ = parts_ = entries_ = made_ = json::object();
        all_ = {};
        return;
    }
    std::set<std::string> there, alive, gone;
    for (const Object& o : scene.objects()) there.insert(o.name);
    for (const auto& [object, source] : all_.sources) {
        (there.contains(object) ? alive : gone).insert(source);
    }
    const auto dead = [&](const std::string& object) {
        const auto source = all_.sources.find(object);
        return source == all_.sources.end() || !alive.contains(source->second);
    };
    std::erase_if(all_.objects, [&](const auto& item) { return dead(item.first); });
    std::erase_if(all_.groups, [&](const auto& item) { return dead(item.first); });
    std::erase_if(made_.get_ref<json::object_t&>(), [&](const auto& item) { return dead(item.first); });
    std::erase_if(all_.sources, [&](const auto& item) { return !alive.contains(item.second); });
    // One that comes to nothing just now ("repeat": {"i": 0}) stays.
    std::erase_if(entries_.get_ref<json::object_t&>(), [&](const auto& item) { return gone.contains(item.first) && !alive.contains(item.first); });
}

bool Rules::changed_by_hand(const Scene& scene, const std::string& name) const {
    const Object* o = scene.find_by_name(name);
    return o != nullptr && (!made_.contains(name) || made_[name] != json(signature(scene, *o)));
}

void Rules::keep(const Scene& scene) {
    made_ = json::object();
    for (const auto& [name, unused] : all_.sources) {
        const Object* o = scene.find_by_name(name);
        if (o != nullptr) made_[name] = by_hand_.contains(name) ? std::string() : signature(scene, *o);
    }
}

bool Rules::is_group(const json& name) const {
    if (!name.is_string()) return false;
    const std::string& text = name.get_ref<const std::string&>();
    if (text.find('{') == std::string::npos) return false;
    return entries_.contains(text) || std::any_of(all_.groups.begin(), all_.groups.end(), [&](const auto& item) { return item.second == text; });
}

// Less the names of repeats in lists: "frames": ["Book {i}"] is no formula.
json Rules::without_groups(const json& value) const {
    if (!value.is_structured()) return value;
    json out = value;
    if (value.is_array()) {
        std::erase_if(out.get_ref<json::array_t&>(), [&](const json& v) { return is_group(v); });
    }
    for (json& v : out) v = without_groups(v);
    return out;
}

Rules::Expanded Rules::expand() const {
    Expanded all;
    Expander expander(vars_, parts_, all.objects, all.groups, all.sources);
    for (const auto& [name, entry] : entries_.items()) expander.rule(name, entry);
    return all;
}

std::string Rules::text() const {
    if (empty()) return {};
    json out = json::object();
    if (!vars_.empty()) out["vars"] = vars_;
    if (!parts_.empty()) out["parts"] = parts_;
    if (!entries_.empty()) out["objects"] = entries_;
    if (!made_.empty()) out["made"] = made_;
    return out.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string Rules::rule_of(const std::string& name) const {
    if (entries_.contains(name)) return name;
    if (name.find('{') != std::string::npos) return {};
    for (const auto& [rule, entry] : entries_.items()) {
        if (repeats(entry) && rule.substr(0, rule.find(" {")) == name) return rule;
    }
    return {};
}

// The use of a part that `name` ("House 1 Window {f}") is a rule within.
std::string Rules::owner_of(const std::string& name) const {
    if (name.find('{') == std::string::npos) return {};
    std::string best;
    for (const auto& [rule, entry] : entries_.items()) {
        if (entry.contains("part") && name.size() > rule.size() + 1 && name.compare(0, rule.size() + 1, rule + " ") == 0 && rule.size() > best.size()) best = rule;
    }
    return best;
}

json Rules::apply(json document, const Scene& scene) {
    const bool replace = document.contains("mode") && document["mode"] == json("replace");
    if (replace && !document.contains("objects")) wrong("mode \"replace\" needs 'objects': everything else is deleted");
    const bool said = document.contains("vars") || document.contains("parts");
    check_depth(document);
    by_hand_.clear();
    if (replace) {
        vars_ = parts_ = entries_ = made_ = json::object();
        all_ = {};
    }
    const std::map<std::string, json> before = std::move(all_.objects);
    for (const auto& [name, unused] : before) {
        if (changed_by_hand(scene, name)) by_hand_.insert(name);
    }
    if (document.contains("vars")) {
        take_names(vars_, document["vars"], "vars");
        document.erase("vars");
    }
    if (document.contains("parts")) {
        take_names(parts_, document["parts"], "parts");
        document.erase("parts");
        for (const auto& [name, part] : parts_.items()) {
            if (!part.is_object()) wrong("part '" + name + "' must be {\"params\": ..., \"main\": ..., \"objects\": ...}");
            for (const auto& [key, unused] : part.items()) {
                if (key != "params" && key != "let" && key != "objects" && key != "main") wrong("part '" + name + "': unknown '" + key + "'; a part has params, let, main and objects");
            }
        }
    }
    json plain = json::object();
    const json given = document.value("objects", json::object());
    if (!given.is_object()) return document;  // told by apply_scene itself
    std::vector<std::string> plain_names;
    for (const auto& [name, entry] : given.items()) {
        const std::string rule = rule_of(name), owner = rule.empty() ? owner_of(name) : std::string();
        if (!rule.empty()) {
            if (entry.is_null()) entries_.erase(rule);
            else lay_over(entries_[rule], entry);
        } else if (!owner.empty()) {
            if (entry.is_null()) wrong("'" + name + "': give \"if\": false to leave out what repeats within one use of a part");
            json inner = json::object();
            inner["objects"][name.substr(owner.size() + 1)] = entry;
            lay_over(entries_[owner], inner);
        } else if (entry.is_object() && (has_formula(name) || entry.contains("repeat") || entry.contains("let") || entry.contains("if") || entry.contains("part"))) {
            entries_[name] = entry;
        } else {
            plain_names.push_back(name);
        }
    }
    for (const std::string& name : plain_names) {  // now that the names of all repeats are known
        const json& entry = given[name];
        if (entry.is_object() && has_formula(without_groups(entry))) entries_[name] = entry;
        else plain[name] = entry;
    }
    std::map<std::string, std::string> old_groups = std::move(all_.groups);
    all_ = expand();
    all_.groups.merge(old_groups);  // what is deleted now is told of by its repeat too
    const Expanded& now = all_;
    json objects = json::object();
    for (const auto& [name, unused] : before) {
        if (!now.objects.contains(name) && scene.find_by_name(name) != nullptr) objects[name] = nullptr;
    }
    for (const auto& [name, entry] : now.objects) {
        const auto old = before.find(name);
        if (old == before.end()) objects[name] = entry;
        else if (scene.find_by_name(name) == nullptr) continue;  // deleted or renamed since: stays so
        else if (json differs = difference(old->second, entry); !differs.empty()) objects[name] = std::move(differs);
    }
    for (const auto& [name, entry] : plain.items()) {
        if (entry.is_object() && objects.contains(name) && objects[name].is_object()) lay_over(objects[name], entry);
        else objects[name] = entry;
        if (entry.is_null() && scene.find_by_name(name) == nullptr && now.objects.contains(name)) objects.erase(name);  // stays away
        if (now.objects.contains(name)) by_hand_.insert(name);
    }
    if (document.contains("objects") || !objects.empty() || said) document["objects"] = std::move(objects);
    return spread(document);
}

json Rules::spread(const json& value) const {
    if (value.is_object()) {
        json out = json::object();
        for (const auto& [key, v] : value.items()) out[key] = spread(v);
        return out;
    }
    if (!value.is_array()) return value;
    json out = json::array();
    for (const json& v : value) {
        std::size_t found = 0;
        if (v.is_string() && v.get_ref<const std::string&>().find('{') != std::string::npos) {
            for (const auto& [object, group] : all_.groups) {
                if (group != v.get_ref<const std::string&>()) continue;
                out.push_back(object);
                ++found;
            }
        }
        if (found == 0) out.push_back(spread(v));
    }
    return out;
}

void Rules::fold(json& document, const Scene& scene) const {
    if (!vars_.empty()) document["vars"] = vars_;
    if (!parts_.empty()) document["parts"] = parts_;
    if (entries_.empty() || !document.contains("objects")) return;
    json objects = json::object();
    std::map<std::string, std::vector<json>> places;
    for (auto& [name, entry] : document["objects"].items()) {
        const auto source = all_.sources.find(name);
        if (source == all_.sources.end()) {
            objects[name] = std::move(entry);
            continue;
        }
        if (entry.contains("solved")) places[source->second].push_back(entry["solved"]);
        objects[source->second] = entries_[source->second];
        if (name != source->second && changed_by_hand(scene, name)) objects[name] = std::move(entry);
        else if (name == source->second && changed_by_hand(scene, name)) lay_over(objects[name], entry);
    }
    for (const auto& [name, source] : all_.sources) {
        if (scene.find_by_name(name) == nullptr) objects[name] = nullptr;  // deleted since
    }
    for (const auto& [rule, solved] : places) {
        std::map<std::string, std::string> one;
        json by_name = json::object();
        for (std::size_t i = 0; i < solved.size(); ++i) {
            const std::string name = std::to_string(i);
            by_name[name] = solved[i];
            one[name] = rule + " {}";
        }
        const json summed = summed_up(by_name, one);
        objects[rule]["solved"] = summed.size() == 1 ? *summed.begin() : summed;
    }
    document["objects"] = std::move(objects);
}

// ---- Answers

namespace {

class Summary {
public:
    explicit Summary(const std::map<std::string, std::string>& groups) : groups_(groups) {
        for (const auto& [object, group] : groups) ++sizes_[group];
    }

    json of(const json& value) const {
        if (value.is_object()) return fields(value);
        if (value.is_array()) return items(value);
        return value;
    }

private:
    // The repeat an object is told of with, if that has more than a few.
    const std::string* many(const std::string& object) const {
        const auto it = groups_.find(object);
        return it != groups_.end() && it->second.find('{') != std::string::npos && sizes_.at(it->second) > kFew ? &it->second : nullptr;
    }

    json fields(const json& value) const {
        json out = json::object();
        std::map<std::string, std::vector<const json*>> sums;
        for (const auto& [key, v] : value.items()) {
            if (const std::string* group = many(key)) sums[*group].push_back(&v);
            else out[key] = of(v);
        }
        for (const auto& [group, entries] : sums) {
            json sum = {{"objects", entries.size()}};
            const bool boxes = std::all_of(entries.begin(), entries.end(), [](const json* e) {
                return e->is_object() && e->contains("min") && e->contains("max") && (*e)["min"].is_array() && (*e)["max"].is_array() && (*e)["min"].size() == 3 && (*e)["max"].size() == 3;
            });
            if (boxes) {
                json low = (*entries[0])["min"], high = (*entries[0])["max"];
                for (const json* e : entries) {
                    for (std::size_t a = 0; a < 3; ++a) {
                        if ((*e)["min"][a] < low[a]) low[a] = (*e)["min"][a];
                        if ((*e)["max"][a] > high[a]) high[a] = (*e)["max"][a];
                    }
                }
                sum["min"] = std::move(low);
                sum["max"] = std::move(high);
            } else {
                sum["first"] = of(*entries[0]);
            }
            out[group] = std::move(sum);
        }
        return out;
    }

    json items(const json& value) const {
        json out = json::array();
        std::map<std::string, std::size_t> names, seen;
        for (const json& v : value) {
            if (v.is_string()) {
                if (const std::string* group = many(v.get_ref<const std::string&>())) {
                    ++names[*group];
                    continue;
                }
            }
            if (v.is_string() || v.is_object()) {
                if (const std::string like = pattern(v); !like.empty() && ++seen[like] > 2) continue;
            }
            out.push_back(of(v));
        }
        for (const auto& [group, count] : names) out.push_back(std::to_string(count) + " x " + group);
        for (const auto& [like, count] : seen) {
            if (count > 2) out.push_back("and " + std::to_string(count - 2) + " more like: " + (like.size() > 160 ? like.substr(0, 160) + "..." : like));
        }
        return out;
    }

    // A message with the names in it replaced by their repeats and every number by N; "" if it names nothing that repeats.
    std::string pattern(const json& v) const {
        const std::string text = v.is_string() ? v.get<std::string>() : v.dump(-1, ' ', false, json::error_handler_t::replace);
        std::string out;
        bool hit = false;
        for (std::size_t i = 0; i < text.size();) {
            if (text[i] == '\'' || text[i] == '"') {
                const std::size_t end = text.find(text[i], i + 1);
                if (end != std::string::npos) {
                    if (const std::string* group = many(text.substr(i + 1, end - i - 1))) {
                        out += "'" + *group + "'";
                        hit = true;
                        i = end + 1;
                        continue;
                    }
                }
            }
            if (text[i] >= '0' && text[i] <= '9') {
                out += 'N';
                while (i < text.size() && ((text[i] >= '0' && text[i] <= '9') || (text[i] == '.' && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9'))) ++i;
                continue;
            }
            out += text[i++];
        }
        return hit ? out : std::string();
    }

    const std::map<std::string, std::string>& groups_;
    std::map<std::string, std::size_t> sizes_;
};

}  // namespace

json summed_up(const json& answer, const std::map<std::string, std::string>& groups) { return groups.empty() ? answer : Summary(groups).of(answer); }

}  // namespace shapeword::detail
