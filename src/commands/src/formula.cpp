#include "formula.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>

namespace shapeword::detail {

using nlohmann::json;

// One step of an expression. `kids` are its operands.
struct FormulaNode {
    enum class Kind { Value, Name, Text, List, Spread, Dict, Binary, Minus, Plus, Not, And, Or, Compare, If, Index, Slice, Each, Call };
    Kind kind = Kind::Value;
    json value;                       // Value
    std::string name;                 // Name, Call, Binary's operator
    std::vector<FormulaNode> kids;
    std::vector<std::string> names;   // Compare's operators
    struct Clause {                   // Each: for names in kids[in] if kids[tests]...
        std::vector<std::string> names;
        std::size_t in = 0;
        std::vector<std::size_t> tests;
    };
    std::vector<Clause> clauses;
    int height = 1;                   // of the tree below it: bounds what reading, working out and deleting it need
};

namespace {

using Node = FormulaNode;
using Kind = FormulaNode::Kind;

constexpr std::size_t kMaxList = 100'000, kMaxText = 20'000;
constexpr int kMaxDepth = 100, kMaxHeight = 90, kMaxBrackets = 40;

[[noreturn]] void wrong(const std::string& message) { throw std::invalid_argument(message); }

bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }

// ---- Reading

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) { next(); }

    Node all() {
        Node node = tuple();
        if (type_ != Type::End) fail("unexpected '" + token_ + "'");
        return node;
    }

private:
    enum class Type { End, Number, String, Name, Sign };

    [[noreturn]] void fail(const std::string& message) const { wrong(message); }

    void next() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r')) ++at_;
        token_.clear();
        formatted_ = false;
        if (at_ >= text_.size()) {
            type_ = Type::End;
            token_ = "the end";
            return;
        }
        const char c = text_[at_];
        if (digit(c) || (c == '.' && at_ + 1 < text_.size() && digit(text_[at_ + 1]))) {
            const std::size_t from = at_;
            bool whole = true;
            while (at_ < text_.size() && (digit(text_[at_]) || text_[at_] == '.')) whole = text_[at_++] != '.' && whole;
            if (at_ < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
                std::size_t e = at_ + 1;
                if (e < text_.size() && (text_[e] == '+' || text_[e] == '-')) ++e;
                if (e < text_.size() && digit(text_[e])) {
                    whole = false;
                    at_ = e;
                    while (at_ < text_.size() && digit(text_[at_])) ++at_;
                }
            }
            token_ = std::string(text_.substr(from, at_ - from));
            if (std::count(token_.begin(), token_.end(), '.') > 1 || (at_ < text_.size() && letter(text_[at_]))) fail("'" + token_ + "' is no number");
            std::string readable = token_;
            if (readable.front() == '.') readable.insert(0, "0");
            if (const std::size_t dot = readable.find('.'); dot != std::string::npos && (dot + 1 == readable.size() || !digit(readable[dot + 1]))) readable.insert(dot + 1, "0");
            while (readable.size() > 1 && readable[0] == '0' && digit(readable[1])) readable.erase(0, 1);
            value_ = json::parse(readable, nullptr, false);
            if (!value_.is_number() || (whole && readable.size() > 15)) fail("'" + token_ + "' is no number that can be used");
            type_ = Type::Number;
            return;
        }
        if (letter(c)) {
            const std::size_t from = at_;
            while (at_ < text_.size() && (letter(text_[at_]) || digit(text_[at_]))) ++at_;
            token_ = std::string(text_.substr(from, at_ - from));
            type_ = Type::Name;
            if (token_ == "f" && at_ < text_.size() && (text_[at_] == '"' || text_[at_] == '\'')) {
                quoted();
                formatted_ = true;
            }
            return;
        }
        if (c == '"' || c == '\'') return quoted();
        type_ = Type::Sign;
        for (const char* two : {"**", "//", "==", "!=", "<=", ">="}) {
            if (text_.substr(at_, 2) == two) {
                token_ = two;
                at_ += 2;
                return;
            }
        }
        if (std::string_view("+-*/%()[]{},:<>.").find(c) == std::string_view::npos) fail(std::string("unexpected '") + c + "'");
        token_ = c;
        ++at_;
    }

    void quoted() {
        const char quote = text_[at_++];
        token_.clear();
        while (at_ < text_.size() && text_[at_] != quote) {
            if (text_[at_] == '\\' && at_ + 1 < text_.size()) ++at_;
            token_ += text_[at_++];
        }
        if (at_ >= text_.size()) fail("a text without its closing quote");
        ++at_;
        type_ = Type::String;
    }

    bool sign(std::string_view s) const { return type_ == Type::Sign && token_ == s; }
    bool word(std::string_view s) const { return type_ == Type::Name && token_ == s; }
    bool take(std::string_view s) {
        if (!sign(s) && !word(s)) return false;
        next();
        return true;
    }
    void need(std::string_view s) {
        if (!take(s)) fail("'" + std::string(s) + "' expected before " + (type_ == Type::End ? token_ : "'" + token_ + "'"));
    }

    static void measure(Node& n) {
        for (const Node& k : n.kids) n.height = std::max(n.height, k.height + 1);
        if (n.height > kMaxHeight) wrong("the formula is too deep: name parts of it with 'let'");
    }
    static Node made(Kind kind, std::vector<Node> kids = {}, std::string name = {}) {
        Node n;
        n.kind = kind;
        n.kids = std::move(kids);
        n.name = std::move(name);
        measure(n);
        return n;
    }
    static Node made(Kind kind, Node a, Node b, std::string name = {}) {
        std::vector<Node> kids;
        kids.push_back(std::move(a));
        kids.push_back(std::move(b));
        return made(kind, std::move(kids), std::move(name));
    }
    static Node made(Kind kind, Node a, std::string name = {}) {
        std::vector<Node> kids;
        kids.push_back(std::move(a));
        return made(kind, std::move(kids), std::move(name));
    }

    struct Deeper {
        explicit Deeper(int& depth) : depth_(depth) {
            if (++depth_ > kMaxBrackets) wrong("too many brackets in each other");
        }
        ~Deeper() { --depth_; }
        int& depth_;
    };

    Node tuple() {
        Node first = expression();
        if (!sign(",")) return first;
        std::vector<Node> kids;
        kids.push_back(std::move(first));
        while (take(",")) {
            if (type_ == Type::End) break;
            kids.push_back(expression());
        }
        return made(Kind::List, std::move(kids));
    }

    Node expression() {
        const Deeper deeper(depth_);
        Node value = either();
        if (!take("if")) return value;
        Node test = either();
        need("else");
        Node other = expression();
        std::vector<Node> kids;
        kids.push_back(std::move(test));
        kids.push_back(std::move(value));
        kids.push_back(std::move(other));
        return made(Kind::If, std::move(kids));
    }
    Node either() {
        Node a = both();
        while (take("or")) a = made(Kind::Or, std::move(a), both());
        return a;
    }
    Node both() {
        Node a = negated();
        while (take("and")) a = made(Kind::And, std::move(a), negated());
        return a;
    }
    Node negated() {
        if (!take("not")) return compared();
        const Deeper deeper(depth_);
        return made(Kind::Not, negated());
    }
    Node compared() {
        Node first = sum();
        std::vector<Node> kids;
        std::vector<std::string> names;
        for (;;) {
            std::string op;
            if (type_ == Type::Sign && (token_ == "==" || token_ == "!=" || token_ == "<" || token_ == "<=" || token_ == ">" || token_ == ">=")) {
                op = token_;
                next();
            } else if (word("in")) {
                op = "in";
                next();
            } else if (word("not")) {
                next();
                need("in");
                op = "not in";
            } else {
                break;
            }
            if (kids.empty()) kids.push_back(std::move(first));
            kids.push_back(sum());
            names.push_back(op);
        }
        if (kids.empty()) return first;
        Node n = made(Kind::Compare, std::move(kids));
        n.names = std::move(names);
        return n;
    }
    Node sum() {
        Node a = product();
        while (sign("+") || sign("-")) {
            const std::string op = token_;
            next();
            a = made(Kind::Binary, std::move(a), product(), op);
        }
        return a;
    }
    Node product() {
        Node a = signed_value();
        while (sign("*") || sign("/") || sign("//") || sign("%")) {
            const std::string op = token_;
            next();
            a = made(Kind::Binary, std::move(a), signed_value(), op);
        }
        return a;
    }
    Node signed_value() {
        if (sign("-") || sign("+")) {
            const Deeper deeper(depth_);
            const Kind kind = sign("-") ? Kind::Minus : Kind::Plus;
            next();
            return made(kind, signed_value());
        }
        Node a = picked();
        if (take("**")) return made(Kind::Binary, std::move(a), signed_value(), "**");
        return a;
    }
    Node picked() {
        Node a = atom();
        while (take("[")) {
            std::vector<Node> kids;
            kids.push_back(std::move(a));
            const Node none;  // null: left out
            Node from = sign(":") ? none : expression();
            if (take(":")) {
                Node to = sign("]") || sign(":") ? none : expression();
                Node by = take(":") && !sign("]") ? expression() : none;
                kids.push_back(std::move(from));
                kids.push_back(std::move(to));
                kids.push_back(std::move(by));
                a = made(Kind::Slice, std::move(kids));
            } else {
                kids.push_back(std::move(from));
                a = made(Kind::Index, std::move(kids));
            }
            need("]");
        }
        return a;
    }
    // What follows "[" or "(": values, or one value for each turn of a loop.
    Node items(std::string_view end) {
        std::vector<Node> kids;
        while (!sign(end)) {
            const bool spread = take("*");
            Node item = expression();
            if (!spread && kids.empty() && word("for")) {
                Node each = looped(std::move(item));
                need(end);
                return each;
            }
            kids.push_back(spread ? made(Kind::Spread, std::move(item)) : std::move(item));
            if (!take(",")) break;
        }
        need(end);
        return made(Kind::List, std::move(kids));
    }
    Node looped(Node item) {
        Node n = made(Kind::Each, std::move(item));
        while (take("for")) {
            Node::Clause clause;
            const bool bracket = take("(");
            do {
                if (type_ != Type::Name) fail("a name expected after 'for'");
                clause.names.push_back(token_);
                next();
            } while (take(","));
            if (bracket) need(")");
            need("in");
            clause.in = n.kids.size();
            n.kids.push_back(either());
            while (take("if")) {
                clause.tests.push_back(n.kids.size());
                n.kids.push_back(either());
            }
            n.clauses.push_back(std::move(clause));
        }
        measure(n);
        return n;
    }
    Node formatted(const std::string& text) {
        Node n = made(Kind::Text);
        std::string plain;
        const auto flush = [&] {
            if (plain.empty()) return;
            Node p;
            p.value = plain;
            n.kids.push_back(std::move(p));
            plain.clear();
        };
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] != '{') {
                plain += text[i];
                continue;
            }
            const std::size_t end = text.find('}', i);
            if (end == std::string::npos) fail("'{' without '}'");
            flush();
            Reader inner(std::string_view(text).substr(i + 1, end - i - 1));
            inner.depth_ = depth_;
            n.kids.push_back(inner.all());
            i = end;
        }
        flush();
        measure(n);
        return n;
    }
    Node atom() {
        if (type_ == Type::Number) {
            Node n;
            n.value = value_;
            next();
            return n;
        }
        if (type_ == Type::String) {
            Node n;
            if (formatted_) n = formatted(token_);
            else n.value = token_;
            next();
            return n;
        }
        if (type_ == Type::Name) {
            const std::string name = token_;
            for (const char* own : {"if", "else", "for", "in", "and", "or", "not", "lambda", "is"}) {
                if (name == own) fail("unexpected '" + name + "'");
            }
            next();
            if (!take("(")) return made(Kind::Name, std::vector<Node>{}, name);
            Node args = items(")");
            if (args.kind == Kind::List) return made(Kind::Call, std::move(args.kids), name);
            return made(Kind::Call, std::move(args), name);
        }
        if (take("(")) {
            Node first = expression();
            if (word("for")) {
                first = looped(std::move(first));
            } else if (sign(",")) {
                std::vector<Node> kids;
                kids.push_back(std::move(first));
                while (take(",")) {
                    if (sign(")")) break;
                    kids.push_back(expression());
                }
                first = made(Kind::List, std::move(kids));
            }
            need(")");
            return first;
        }
        if (take("[")) return items("]");
        if (take("{")) {
            std::vector<Node> kids;
            while (!sign("}")) {
                kids.push_back(expression());
                need(":");
                kids.push_back(expression());
                if (!take(",")) break;
            }
            need("}");
            return made(Kind::Dict, std::move(kids));
        }
        fail(type_ == Type::End ? "it ends too early" : "unexpected '" + token_ + "'");
    }

    std::string_view text_;
    std::size_t at_ = 0;
    Type type_ = Type::End;
    std::string token_;
    json value_;
    bool formatted_ = false;
    int depth_ = 0;
};

// ---- Values

std::string shown(const json& v) {
    std::string text = v.dump(-1, ' ', false, json::error_handler_t::replace);
    if (text.size() > 60) text = text.substr(0, 57) + "...";
    return text;
}

bool truth(const json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) return !v.get_ref<const std::string&>().empty();
    return !v.is_null() && !v.empty();
}

bool numeric(const json& v) { return v.is_number() || v.is_boolean(); }

double number(const json& v) {
    if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
    if (!v.is_number()) wrong(shown(v) + " is not a number");
    return v.get<double>();
}

bool whole(const json& v) { return v.is_boolean() || v.is_number_integer(); }

// A number as a whole one where both it came from were, and it fits.
json result_of(double v, bool as_whole) {
    if (!std::isfinite(v)) wrong("the result is no finite number");
    if (as_whole && std::abs(v) < 9.0e15) return static_cast<std::int64_t>(v);
    return v;
}

std::int64_t integer(const json& v, const char* what) {
    const double d = number(v);
    if (d != std::floor(d) || std::abs(d) > 9.0e15) wrong(std::string(what) + " must be a whole number, not " + shown(v));
    return static_cast<std::int64_t>(d);
}

const json& list(const json& v, const char* what) {
    if (!v.is_array()) wrong(std::string(what) + " takes a list, not " + shown(v));
    return v;
}

int compare(const json& a, const json& b) {
    if (numeric(a) && numeric(b)) {
        const double x = number(a), y = number(b);
        return x < y ? -1 : x > y ? 1 : 0;
    }
    if (a.is_string() && b.is_string()) return a.get_ref<const std::string&>().compare(b.get_ref<const std::string&>());
    if (a.is_array() && b.is_array()) {
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
            if (const int c = compare(a[i], b[i]); c != 0) return c;
        }
        return a.size() < b.size() ? -1 : a.size() > b.size() ? 1 : 0;
    }
    wrong(shown(a) + " and " + shown(b) + " cannot be compared");
}

bool same(const json& a, const json& b) {
    if (numeric(a) && numeric(b)) return number(a) == number(b);
    if (a.is_array() && b.is_array()) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), same);
    }
    return a == b;
}

bool within(const json& item, const json& in) {
    if (in.is_string() && item.is_string()) return in.get_ref<const std::string&>().find(item.get_ref<const std::string&>()) != std::string::npos;
    if (in.is_object() && item.is_string()) return in.contains(item.get<std::string>());
    return std::any_of(list(in, "'in'").begin(), in.end(), [&](const json& v) { return same(item, v); });
}

json binary(const std::string& op, const json& a, const json& b, FormulaBudget& budget) {
    if (op == "+" && a.is_array() && b.is_array()) {
        if (a.size() + b.size() > kMaxList) wrong("the list is too long");
        budget.spend(static_cast<std::int64_t>(a.size() + b.size()));
        json out = a;
        for (const json& v : b) out.push_back(v);
        return out;
    }
    if (op == "+" && a.is_string() && b.is_string()) {
        if (a.get_ref<const std::string&>().size() + b.get_ref<const std::string&>().size() > kMaxText) wrong("the text is too long");
        return a.get<std::string>() + b.get<std::string>();
    }
    if (op == "*" && (a.is_array() || b.is_array())) {
        const json& items = a.is_array() ? a : b;
        const std::int64_t times = std::max<std::int64_t>(0, integer(a.is_array() ? b : a, "how often a list is repeated"));
        if (times > static_cast<std::int64_t>(kMaxList) || items.size() * static_cast<std::size_t>(times) > kMaxList) wrong("the list is too long");
        budget.spend(static_cast<std::int64_t>(items.size()) * times);
        json out = json::array();
        for (std::int64_t i = 0; i < times; ++i) {
            for (const json& v : items) out.push_back(v);
        }
        return out;
    }
    const double x = number(a), y = number(b);
    const bool both = whole(a) && whole(b);
    if (op == "+") return result_of(x + y, both);
    if (op == "-") return result_of(x - y, both);
    if (op == "*") return result_of(x * y, both);
    if (op == "**") {
        if (x == 0.0 && y < 0.0) wrong("division by zero");
        if (x < 0.0 && y != std::floor(y)) wrong("a negative number to a broken power");
        return result_of(std::pow(x, y), both && y >= 0.0);
    }
    if (y == 0.0) wrong("division by zero");
    if (op == "/") return result_of(x / y, false);
    if (op == "//") return result_of(std::floor(x / y), both);
    double rest = std::fmod(x, y);  // "%", with the sign of what it is divided by
    if (rest != 0.0 && (rest < 0.0) != (y < 0.0)) rest += y;
    return result_of(rest, both);
}

std::array<int, 3> channels(const json& color) {
    const std::string text = color.is_string() ? color.get<std::string>() : std::string();
    std::string hex = text.empty() || text[0] != '#' ? std::string() : text.substr(1);
    if (hex.size() == 3) hex = {hex[0], hex[0], hex[1], hex[1], hex[2], hex[2]};
    std::array<int, 3> out{};
    if (hex.size() != 6 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) wrong(shown(color) + " is no color such as \"#a65032\"");
    for (std::size_t k = 0; k < 3; ++k) out[k] = std::stoi(hex.substr(2 * k, 2), nullptr, 16);
    return out;
}

// A number as it stands in a name or text.
std::string told(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "True" : "False";
    if (v.is_number_float()) {
        const double d = v.get<double>();
        char text[40];
        if (d == std::floor(d) && std::abs(d) < 9.0e15) std::snprintf(text, sizeof text, "%.0f", d == 0.0 ? 0.0 : d);
        else std::snprintf(text, sizeof text, "%.4g", d);
        return text;
    }
    return v.dump(-1, ' ', false, json::error_handler_t::replace);
}

// Numbers as they go into the scene: a millionth is enough, and whole ones are whole.
json neat(json v) {
    if (v.is_number_float()) {
        const double d = std::round(v.get<double>() * 1e6) / 1e6;
        if (d == std::floor(d) && std::abs(d) < 9.0e15) return static_cast<std::int64_t>(d);
        return d;
    }
    if (v.is_structured()) {
        for (json& item : v) item = neat(std::move(item));
    }
    return v;
}

json numbers_between(const std::vector<json>& args) {
    if (args.empty() || args.size() > 3) wrong("range takes one to three whole numbers");
    const std::int64_t from = args.size() > 1 ? integer(args[0], "range") : 0;
    const std::int64_t to = integer(args.size() > 1 ? args[1] : args[0], "range");
    const std::int64_t by = args.size() > 2 ? integer(args[2], "range") : 1;
    if (by == 0) wrong("range cannot go in steps of 0");
    json out = json::array();
    for (std::int64_t i = from; by > 0 ? i < to : i > to; i += by) {
        if (out.size() >= kMaxList) wrong("the range is too long");
        out.push_back(i);
    }
    return out;
}

struct Plain {
    std::size_t least, most;
    json (*run)(const std::vector<json>&);
};

template <double (*F)(double)>
json one(const std::vector<json>& a) { return result_of(F(number(a[0])), false); }

json best(const std::vector<json>& a, int sign, const char* name) {
    const json items = a.size() == 1 ? list(a[0], name) : json(a);
    if (items.empty()) wrong(std::string(name) + " of an empty list");
    const json* found = &items[0];
    for (const json& v : items) {
        if (compare(v, *found) * sign > 0) found = &v;
    }
    return *found;
}

// Half to even, as in Python.
double rounded(double v) {
    const double r = std::round(v);
    return std::abs(v - std::trunc(v)) == 0.5 && std::fmod(r, 2.0) != 0.0 ? r - std::copysign(1.0, v) : r;
}

const std::map<std::string, Plain, std::less<>>& plain_functions() {
    constexpr std::size_t kMany = std::numeric_limits<std::size_t>::max();
    static const std::map<std::string, Plain, std::less<>> all = {
        {"sin", {1, 1, one<std::sin>}}, {"cos", {1, 1, one<std::cos>}}, {"tan", {1, 1, one<std::tan>}},
        {"asin", {1, 1, one<std::asin>}}, {"acos", {1, 1, one<std::acos>}}, {"atan", {1, 1, one<std::atan>}},
        {"sqrt", {1, 1, one<std::sqrt>}}, {"exp", {1, 1, one<std::exp>}},
        {"atan2", {2, 2, [](const std::vector<json>& a) { return result_of(std::atan2(number(a[0]), number(a[1])), false); }}},
        {"log", {1, 2, [](const std::vector<json>& a) { return result_of(a.size() > 1 ? std::log(number(a[0])) / std::log(number(a[1])) : std::log(number(a[0])), false); }}},
        {"hypot", {1, kMany, [](const std::vector<json>& a) {
             double sum = 0.0;
             for (const json& v : a) sum += number(v) * number(v);
             return result_of(std::sqrt(sum), false);
         }}},
        {"radians", {1, 1, [](const std::vector<json>& a) { return result_of(number(a[0]) * std::numbers::pi / 180.0, false); }}},
        {"degrees", {1, 1, [](const std::vector<json>& a) { return result_of(number(a[0]) * 180.0 / std::numbers::pi, false); }}},
        {"abs", {1, 1, [](const std::vector<json>& a) { return result_of(std::abs(number(a[0])), whole(a[0])); }}},
        {"floor", {1, 1, [](const std::vector<json>& a) { return result_of(std::floor(number(a[0])), true); }}},
        {"ceil", {1, 1, [](const std::vector<json>& a) { return result_of(std::ceil(number(a[0])), true); }}},
        {"int", {1, 1, [](const std::vector<json>& a) { return result_of(std::trunc(number(a[0])), true); }}},
        {"float", {1, 1, [](const std::vector<json>& a) { return result_of(number(a[0]), false); }}},
        {"round", {1, 2, [](const std::vector<json>& a) {
             if (a.size() == 1) return result_of(rounded(number(a[0])), true);
             const double by = std::pow(10.0, static_cast<double>(std::clamp<std::int64_t>(integer(a[1], "round"), -12, 12)));
             return result_of(rounded(number(a[0]) * by) / by, whole(a[0]));
         }}},
        {"min", {1, kMany, [](const std::vector<json>& a) { return best(a, -1, "min"); }}},
        {"max", {1, kMany, [](const std::vector<json>& a) { return best(a, 1, "max"); }}},
        {"clamp", {3, 3, [](const std::vector<json>& a) { return best({best({a[0], a[1]}, 1, "max"), a[2]}, -1, "min"); }}},
        {"lerp", {3, 3, [](const std::vector<json>& a) { return result_of(number(a[0]) + (number(a[1]) - number(a[0])) * number(a[2]), false); }}},
        {"mix", {3, 3, [](const std::vector<json>& a) {
             const std::array<int, 3> x = channels(a[0]), y = channels(a[1]);
             const double t = std::clamp(number(a[2]), 0.0, 1.0);
             const auto at = [&](std::size_t k) { return static_cast<int>(std::lround(x[k] + (y[k] - x[k]) * t)); };
             char text[8];
             std::snprintf(text, sizeof text, "#%02x%02x%02x", at(0) & 255, at(1) & 255, at(2) & 255);
             return json(text);
         }}},
        {"sum", {1, 2, [](const std::vector<json>& a) {
             double sum = a.size() > 1 ? number(a[1]) : 0.0;
             bool all_whole = a.size() < 2 || whole(a[1]);
             for (const json& v : list(a[0], "sum")) {
                 sum += number(v);
                 all_whole = all_whole && whole(v);
             }
             return result_of(sum, all_whole);
         }}},
        {"len", {1, 1, [](const std::vector<json>& a) {
             if (!a[0].is_structured() && !a[0].is_string()) wrong("len takes a list, not " + shown(a[0]));
             return json(static_cast<std::int64_t>(a[0].is_string() ? a[0].get_ref<const std::string&>().size() : a[0].size()));
         }}},
        {"range", {1, 3, numbers_between}},
        {"str", {1, 1, [](const std::vector<json>& a) { return json(told(a[0])); }}},
        {"list", {1, 1, [](const std::vector<json>& a) { return list(a[0], "list"); }}},
        {"any", {1, 1, [](const std::vector<json>& a) { return json(std::any_of(list(a[0], "any").begin(), a[0].end(), truth)); }}},
        {"all", {1, 1, [](const std::vector<json>& a) { return json(std::all_of(list(a[0], "all").begin(), a[0].end(), truth)); }}},
        {"sorted", {1, 1, [](const std::vector<json>& a) {
             std::vector<json> items(list(a[0], "sorted").begin(), a[0].end());
             std::stable_sort(items.begin(), items.end(), [](const json& x, const json& y) { return compare(x, y) < 0; });
             return json(std::move(items));
         }}},
        {"reversed", {1, 1, [](const std::vector<json>& a) {
             std::vector<json> items(list(a[0], "reversed").begin(), a[0].end());
             std::reverse(items.begin(), items.end());
             return json(std::move(items));
         }}},
        {"enumerate", {1, 1, [](const std::vector<json>& a) {
             json out = json::array();
             for (const json& v : list(a[0], "enumerate")) out.push_back(json::array({static_cast<std::int64_t>(out.size()), v}));
             return out;
         }}},
        {"zip", {1, kMany, [](const std::vector<json>& a) {
             std::size_t least = std::numeric_limits<std::size_t>::max();
             for (const json& v : a) least = std::min(least, list(v, "zip").size());
             json out = json::array();
             for (std::size_t i = 0; i < least; ++i) {
                 json row = json::array();
                 for (const json& v : a) row.push_back(v[i]);
                 out.push_back(std::move(row));
             }
             return out;
         }}},
    };
    return all;
}

std::size_t place_in(const json& index, std::size_t size) {
    std::int64_t at = integer(index, "a place in a list");
    if (at < 0) at += static_cast<std::int64_t>(size);
    if (at < 0 || at >= static_cast<std::int64_t>(size)) wrong("there is no item " + shown(index) + " in a list of " + std::to_string(size));
    return static_cast<std::size_t>(at);
}

std::string trimmed(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t\n"), b = s.find_last_not_of(" \t\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

bool is_name(const std::string& s) {
    return !s.empty() && letter(s[0]) && std::all_of(s.begin(), s.end(), [](char c) { return letter(c) || digit(c); });
}

// The next {expression} in `text` from `at` on: where it starts and ends (its braces), if there is one.
std::optional<std::pair<std::size_t, std::size_t>> next_hole(std::string_view text, std::size_t at) {
    for (; at < text.size(); ++at) {
        if (text[at] != '{') continue;
        if (at + 1 < text.size() && text[at + 1] == '{') {
            ++at;
            continue;
        }
        const std::size_t end = text.find_first_of("{}", at + 1);
        if (end != std::string_view::npos && text[end] == '}' && end > at + 1) return std::pair{at, end};
    }
    return std::nullopt;
}

}  // namespace

// ---- Working out

void FormulaBudget::spend(std::int64_t steps) {
    if ((steps_ -= steps) < 0) wrong("too much to work out: use fewer repeats or simpler formulas");
}

const std::string& FormulaBudget::kept(const std::string& text) { return *texts_.insert(text).first; }

const FormulaNode& FormulaBudget::read(const std::string& text) {
    auto it = read_.find(text);
    if (it == read_.end()) {
        if (text.size() > kMaxText) wrong("the formula is too long");
        it = read_.emplace(text, std::make_shared<const FormulaNode>(Reader(text).all())).first;
    }
    return *it->second;
}

void FormulaScope::define(const json& values, const char* what) {
    if (!values.is_object()) wrong(std::string("'") + what + "' must be {name: value}");
    for (const auto& [key, value] : values.items()) {
        const std::size_t open = key.find('(');
        const std::string name = trimmed(key.substr(0, open));
        if (!is_name(name)) wrong("'" + key + "' is no name for a value: use letters, digits and _, or \"w(i)\" for a function");
        if (open == std::string::npos) {
            raw_[name] = value;
            values_.erase(name);
            functions_.erase(name);
            continue;
        }
        const std::size_t close = key.rfind(')');
        if (close == std::string::npos || close < open || !trimmed(key.substr(close + 1)).empty()) wrong("'" + key + "' is no name for a function such as \"w(i)\"");
        Function f;
        std::string params = key.substr(open + 1, close - open - 1);
        for (std::size_t at = 0; at <= params.size();) {
            const std::size_t comma = std::min(params.find(',', at), params.size());
            const std::string p = trimmed(params.substr(at, comma - at));
            if (!p.empty()) {
                if (!is_name(p)) wrong("'" + p + "' in '" + key + "' is no name");
                f.params.push_back(p);
            }
            at = comma + 1;
        }
        f.body = value.is_string() ? value.get<std::string>() : value.dump();
        if (!f.body.empty() && f.body[0] == '=') f.body.erase(0, 1);
        functions_[name] = std::move(f);
        raw_.erase(name);
        values_.erase(name);
    }
}

void FormulaScope::set(const std::string& name, json value) {
    raw_.erase(name);
    functions_.erase(name);
    values_[name] = std::move(value);
}

json FormulaScope::find(const std::string& name) {
    for (FormulaScope* s = this; s != nullptr; s = s->parent_) {
        if (const auto known = s->values_.find(name); known != s->values_.end()) return known->second;
        const auto raw = s->raw_.find(name);
        if (raw == s->raw_.end()) {
            if (s->functions_.contains(name)) wrong("'" + name + "' is a function: write " + name + "(...)");
            continue;
        }
        if (!s->busy_.insert(name).second) wrong("'" + name + "' is defined by itself");
        struct Busy {
            std::set<std::string>& all;
            const std::string& name;
            ~Busy() { all.erase(name); }
        } const busy{s->busy_, name};
        FormulaScope own(s);
        own.chance = {s->chance.salt, s->chance.who + "." + name, 0};
        return s->values_[name] = own.fill(raw->second);
    }
    if (name == "pi") return std::numbers::pi;
    if (name == "tau") return 2.0 * std::numbers::pi;
    if (name == "true" || name == "True") return true;
    if (name == "false" || name == "False") return false;
    if (name == "null" || name == "None") return nullptr;
    wrong("unknown name '" + name + "'");
}

double FormulaScope::chance_of(const std::vector<json>& args, std::size_t keys, const json& range) {
    std::string key = chance.salt + "|" + range.dump(-1, ' ', false, json::error_handler_t::replace) + "|";
    if (args.size() <= keys) {
        key += "#" + chance.who + "#" + std::to_string(++chance.count);
    } else {
        for (std::size_t i = keys; i < args.size(); ++i) key += neat(args[i]).dump(-1, ' ', false, json::error_handler_t::replace) + ",";
    }
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : key) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebull;
    h ^= h >> 31;
    return static_cast<double>(h >> 11) * 0x1.0p-53;
}

json FormulaScope::call(const std::string& name, const std::vector<json>& args) {
    if (name == "rand") {
        const double low = args.size() >= 2 ? number(args[0]) : 0.0, high = args.empty() ? 1.0 : number(args[args.size() >= 2 ? 1 : 0]);
        return result_of(low + (high - low) * chance_of(args, 2, json::array({low, high})), false);
    }
    if (name == "choice") {
        if (args.empty() || !args[0].is_array() || args[0].empty()) wrong("choice takes a list that is not empty");
        const std::size_t n = args[0].size();
        return args[0][std::min(n - 1, static_cast<std::size_t>(chance_of(args, 1, n) * static_cast<double>(n)))];
    }
    for (FormulaScope* s = this; s != nullptr; s = s->parent_) {
        if (s->values_.contains(name) || s->raw_.contains(name)) wrong("'" + name + "' is a value, not a function");
        const auto f = s->functions_.find(name);
        if (f == s->functions_.end()) continue;
        const Function& function = f->second;
        if (args.size() != function.params.size()) {
            wrong("'" + name + "' takes " + std::to_string(function.params.size()) + " values, got " + std::to_string(args.size()));
        }
        FormulaScope inner(s);
        inner.chance = chance;
        for (std::size_t i = 0; i < args.size(); ++i) inner.values_[function.params[i]] = args[i];
        json out = inner.work(function.body);
        chance.count = inner.chance.count;
        return out;
    }
    const auto plain = plain_functions().find(name);
    if (plain == plain_functions().end()) wrong("unknown function '" + name + "'");
    if (args.size() < plain->second.least || args.size() > plain->second.most) wrong("'" + name + "' does not take " + std::to_string(args.size()) + " values");
    for (const json& a : args) {
        if (a.is_array()) budget_.spend(static_cast<std::int64_t>(a.size()));
    }
    return plain->second.run(args);
}

void FormulaScope::loop(const FormulaNode& node, std::size_t clause, json& out) {
    if (clause == node.clauses.size()) {
        if (out.size() >= kMaxList) wrong("the list is too long");
        out.push_back(step(node.kids[0]));
        return;
    }
    const FormulaNode::Clause& c = node.clauses[clause];
    const json items = step(node.kids[c.in]);
    FormulaScope inner(this);
    for (const json& item : list(items, "'for'")) {
        if (c.names.size() == 1) {
            inner.values_[c.names[0]] = item;
        } else {
            if (!item.is_array() || item.size() != c.names.size()) wrong("the names after 'for' do not fit " + shown(item));
            for (std::size_t i = 0; i < c.names.size(); ++i) inner.values_[c.names[i]] = item[i];
        }
        if (std::all_of(c.tests.begin(), c.tests.end(), [&](std::size_t t) { return truth(inner.step(node.kids[t])); })) inner.loop(node, clause + 1, out);
    }
    chance.count = inner.chance.count;
}

namespace {

struct Depth {
    explicit Depth(int& depth) : depth_(depth) {
        if (++depth_ > kMaxDepth) {
            --depth_;
            wrong("a function calls itself too often, or a formula is too deep");
        }
    }
    ~Depth() { --depth_; }
    Depth(const Depth&) = delete;
    int& depth_;
};

}  // namespace

json FormulaScope::step(const FormulaNode& n) {
    budget_.spend();
    const Depth deeper(budget_.depth_);
    switch (n.kind) {
        case Kind::Value: return n.value;
        case Kind::Name: return find(n.name);
        case Kind::If: return step(truth(step(n.kids[0])) ? n.kids[1] : n.kids[2]);
        case Kind::Not: return !truth(step(n.kids[0]));
        case Kind::Call: return called(n);
        case Kind::Binary: {
            const json a = step(n.kids[0]), b = step(n.kids[1]);
            return binary(n.name, a, b, budget_);
        }
        default: return other(n);
    }
}

// Apart from step(), to keep small what each level of a formula needs of the stack.
json FormulaScope::called(const FormulaNode& n) {
    std::vector<json> args;
    for (const FormulaNode& k : n.kids) {
        if (k.kind != Kind::Spread) {
            args.push_back(step(k));
            continue;
        }
        const json items = step(k.kids[0]);
        budget_.spend(static_cast<std::int64_t>(list(items, "'*'").size()));
        for (const json& v : items) args.push_back(v);
    }
    return call(n.name, args);
}

json FormulaScope::other(const FormulaNode& n) {
    switch (n.kind) {
        case Kind::Text: {
            std::string out;
            for (const FormulaNode& k : n.kids) out += told(step(k));
            if (out.size() > kMaxText) wrong("the text is too long");
            return out;
        }
        case Kind::List: {
            json out = json::array();
            for (const FormulaNode& k : n.kids) {
                if (k.kind != Kind::Spread) {
                    out.push_back(step(k));
                    continue;
                }
                const json items = step(k.kids[0]);
                budget_.spend(static_cast<std::int64_t>(list(items, "'*'").size()));
                for (const json& v : items) out.push_back(v);
            }
            if (out.size() > kMaxList) wrong("the list is too long");
            return out;
        }
        case Kind::Spread: wrong("'*' before a list works only inside [...] and calls");
        case Kind::Dict: {
            json out = json::object();
            for (std::size_t i = 0; i + 1 < n.kids.size(); i += 2) out[told(step(n.kids[i]))] = step(n.kids[i + 1]);
            return out;
        }
        case Kind::Minus: {
            const json v = step(n.kids[0]);
            return result_of(-number(v), whole(v));
        }
        case Kind::Plus: {
            const json v = step(n.kids[0]);
            return result_of(number(v), whole(v));
        }
        case Kind::And:
        case Kind::Or: {
            json a = step(n.kids[0]);
            return truth(a) == (n.kind == Kind::Or) ? a : step(n.kids[1]);
        }
        case Kind::Compare: {
            json a = step(n.kids[0]);
            for (std::size_t i = 0; i < n.names.size(); ++i) {
                json b = step(n.kids[i + 1]);
                const std::string& op = n.names[i];
                const bool holds = op == "==" ? same(a, b) : op == "!=" ? !same(a, b) : op == "in" ? within(a, b) : op == "not in" ? !within(a, b)
                                 : op == "<" ? compare(a, b) < 0 : op == "<=" ? compare(a, b) <= 0 : op == ">" ? compare(a, b) > 0 : compare(a, b) >= 0;
                if (!holds) return false;
                a = std::move(b);
            }
            return true;
        }
        case Kind::Index: {
            const json of = step(n.kids[0]), at = step(n.kids[1]);
            if (of.is_object()) {
                const std::string key = told(at);
                if (!of.contains(key)) wrong("there is no " + shown(at) + " in " + shown(of));
                return of[key];
            }
            if (of.is_string()) return std::string(1, of.get_ref<const std::string&>()[place_in(at, of.get_ref<const std::string&>().size())]);
            return list(of, "[...]")[place_in(at, of.size())];
        }
        case Kind::Slice: {
            const json of = step(n.kids[0]), from = step(n.kids[1]), to = step(n.kids[2]), by = step(n.kids[3]);
            const auto size = static_cast<std::int64_t>(list(of, "[a:b]").size());
            const std::int64_t stride = by.is_null() ? 1 : integer(by, "the step of [a:b:step]");
            if (stride == 0) wrong("[a:b:step] cannot go in steps of 0");
            const auto limit = [&](const json& v, std::int64_t otherwise) {
                if (v.is_null()) return otherwise;
                std::int64_t i = integer(v, "a place in a list");
                if (i < 0) i += size;
                return std::clamp<std::int64_t>(i, stride > 0 ? 0 : -1, stride > 0 ? size : size - 1);
            };
            const std::int64_t first = limit(from, stride > 0 ? 0 : size - 1), last = limit(to, stride > 0 ? size : -1);
            json out = json::array();
            for (std::int64_t i = first; stride > 0 ? i < last : i > last; i += stride) out.push_back(of[static_cast<std::size_t>(i)]);
            budget_.spend(static_cast<std::int64_t>(out.size()));
            return out;
        }
        case Kind::Each: {
            json out = json::array();
            loop(n, 0, out);
            return out;
        }
        default: wrong("a formula that cannot be read");
    }
}

json FormulaScope::work(const std::string& text) {
    // The innermost formula that went wrong is named. Only the outermost catches: to catch and throw again at every
    // level would need the stack of all of them at once.
    struct Working {
        Working(FormulaBudget& b, const std::string& t) : budget(b), text(t), before(std::uncaught_exceptions()) { ++budget.working_; }
        ~Working() {
            --budget.working_;
            if (std::uncaught_exceptions() > before && budget.failed_ == nullptr) budget.failed_ = &text;
        }
        FormulaBudget& budget;
        const std::string& text;
        int before;
    };
    if (budget_.working_ > 0) {
        const Working working(budget_, budget_.kept(text));
        return step(budget_.read(text));
    }
    budget_.failed_ = nullptr;
    try {
        const Working working(budget_, budget_.kept(text));
        return step(budget_.read(text));
    } catch (const std::exception& e) {
        const std::string& in = budget_.failed_ != nullptr ? *budget_.failed_ : text;
        wrong(std::string(e.what()) + ", in the formula '" + (in.size() > 160 ? in.substr(0, 157) + "..." : in) + "'");
    }
}

std::string FormulaScope::text(const std::string& text) {
    std::string out;
    std::size_t at = 0;
    const auto plain = [&](std::size_t end) {
        for (; at < end; ++at) {
            out += text[at];
            if ((text[at] == '{' || text[at] == '}') && at + 1 < end && text[at + 1] == text[at]) ++at;
        }
    };
    while (const auto hole = next_hole(text, at)) {
        plain(hole->first);
        out += told(work(text.substr(hole->first + 1, hole->second - hole->first - 1)));
        at = hole->second + 1;
        if (out.size() > kMaxText) wrong("the text is too long");
    }
    plain(text.size());
    return out;
}

json FormulaScope::fill(const json& value, const std::string& place) {
    std::optional<Depth> deeper;
    if (value.is_structured()) deeper.emplace(budget_.depth_);
    if (value.is_object()) {
        json out = json::object();
        for (const auto& [key, v] : value.items()) out[key] = fill(v, place + "/" + key);
        return out;
    }
    if (value.is_array()) {
        json out = json::array();
        for (const json& v : value) out.push_back(fill(v, place + "/" + std::to_string(out.size())));
        return out;
    }
    if (!value.is_string()) return value;
    const std::string& written = value.get_ref<const std::string&>();
    if (!has_formula(value)) return value;
    FormulaScope own(this);
    if (!place.empty()) own.chance = {chance.salt, chance.who + place, 0};
    return written[0] == '=' ? neat(own.work(written.substr(1))) : json(own.text(written));
}

bool has_formula(const json& value) {
    if (value.is_structured()) return std::any_of(value.begin(), value.end(), has_formula);
    if (!value.is_string()) return false;
    const std::string& text = value.get_ref<const std::string&>();
    const std::size_t braces = text.find("{{");
    return (text.size() > 1 && text[0] == '=') || next_hole(text, 0).has_value() || (braces != std::string::npos && text.find("}}", braces) != std::string::npos);
}

bool formula_uses(std::string_view text, std::string_view name) {
    for (std::size_t at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const auto part = [&](std::size_t i) { return i < text.size() && (letter(text[i]) || digit(text[i])); };
        if ((at == 0 || !part(at - 1)) && !part(at + name.size())) return true;
    }
    return false;
}

}  // namespace shapeword::detail
