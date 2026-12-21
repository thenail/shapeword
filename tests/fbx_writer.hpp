#pragma once

// A small binary FBX writer for the tests: records with values and children, written in the 32-bit
// (7.0-7.4) or 64-bit (7.5+) layout, without compression.

#include <cstdint>
#include <string>
#include <vector>

namespace fbx_writer {
namespace {  // each test file its own copy

struct P {
    char type;
    std::int64_t i = 0;
    double d = 0.0;
    std::string s;
    std::vector<double> dv;
    std::vector<std::int64_t> iv;
};
P L(std::int64_t v) { return {'L', v}; }
P I(std::int64_t v) { return {'I', v}; }
P D(double v) { P p{'D'}; p.d = v; return p; }
P S(std::string v) { P p{'S'}; p.s = std::move(v); return p; }
P R(std::string v) { P p{'R'}; p.s = std::move(v); return p; }
P Darr(std::vector<double> v) { P p{'d'}; p.dv = std::move(v); return p; }
P Farr(std::vector<double> v) { P p{'f'}; p.dv = std::move(v); return p; }
P Iarr(std::vector<std::int64_t> v) { P p{'i'}; p.iv = std::move(v); return p; }
P Larr(std::vector<std::int64_t> v) { P p{'l'}; p.iv = std::move(v); return p; }

struct N {
    std::string name;
    std::vector<P> props;
    std::vector<N> kids;
};

// A Properties70 entry.
N prop(const std::string& name, const std::string& type, std::vector<double> values) {
    N n{"P", {S(name), S(type), S(""), S("A")}, {}};
    for (const double v : values) n.props.push_back(D(v));
    return n;
}
N prop_int(const std::string& name, std::int64_t value) { return N{"P", {S(name), S("int"), S("Integer"), S(""), I(value)}, {}}; }
N props70(std::vector<N> list) { return N{"Properties70", {}, std::move(list)}; }
N name_class(const std::string& record, std::int64_t id, const std::string& name, const std::string& cls, std::vector<N> kids = {}) {
    return N{record, {L(id), S(name + std::string("\x00\x01", 2) + record), S(cls)}, std::move(kids)};
}
N link(std::int64_t child, std::int64_t parent) { return N{"C", {S("OO"), L(child), L(parent)}, {}}; }
N link_property(std::int64_t child, std::int64_t parent, const std::string& property) { return N{"C", {S("OP"), L(child), L(parent), S(property)}, {}}; }

class Writer {
public:
    explicit Writer(int version) : wide_(version >= 7500) {
        const char magic[] = "Kaydara FBX Binary  ";
        out_.insert(out_.end(), magic, magic + 20);
        out_.push_back(0);
        out_.push_back(0x1A);
        out_.push_back(0);
        put32(static_cast<std::uint32_t>(version));
    }
    std::vector<std::uint8_t> finish(const std::vector<N>& top) {
        for (const N& n : top) node(n);
        null_record();
        return out_;
    }

private:
    void put32(std::uint32_t v) { for (int i = 0; i < 4; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    void put64(std::uint64_t v) { for (int i = 0; i < 8; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    void patch(std::size_t at, std::uint64_t v) {
        for (int i = 0; i < (wide_ ? 8 : 4); ++i) out_[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    void header(std::uint64_t a, std::uint64_t b, std::uint64_t c) {
        if (wide_) put64(a), put64(b), put64(c);
        else put32(static_cast<std::uint32_t>(a)), put32(static_cast<std::uint32_t>(b)), put32(static_cast<std::uint32_t>(c));
    }
    void null_record() {
        header(0, 0, 0);
        out_.push_back(0);
    }
    void node(const N& n) {
        const std::size_t start = out_.size();
        header(0, n.props.size(), 0);
        out_.push_back(static_cast<std::uint8_t>(n.name.size()));
        out_.insert(out_.end(), n.name.begin(), n.name.end());
        const std::size_t props_start = out_.size();
        for (const P& p : n.props) property(p);
        patch(start + (wide_ ? 16 : 8), out_.size() - props_start);
        for (const N& k : n.kids) node(k);
        if (!n.kids.empty()) null_record();
        patch(start, out_.size());
    }
    void property(const P& p) {
        out_.push_back(static_cast<std::uint8_t>(p.type));
        const auto raw = [&](const void* data, std::size_t size) {
            const auto* b = static_cast<const std::uint8_t*>(data);
            out_.insert(out_.end(), b, b + size);
        };
        switch (p.type) {
            case 'L': raw(&p.i, 8); break;
            case 'I': { const std::int32_t v = static_cast<std::int32_t>(p.i); raw(&v, 4); break; }
            case 'D': raw(&p.d, 8); break;
            case 'S':
            case 'R': put32(static_cast<std::uint32_t>(p.s.size())); raw(p.s.data(), p.s.size()); break;
            case 'd': put32(static_cast<std::uint32_t>(p.dv.size())); put32(0); put32(static_cast<std::uint32_t>(8 * p.dv.size())); raw(p.dv.data(), 8 * p.dv.size()); break;
            case 'f': {
                put32(static_cast<std::uint32_t>(p.dv.size())); put32(0); put32(static_cast<std::uint32_t>(4 * p.dv.size()));
                for (const double d : p.dv) { const float f = static_cast<float>(d); raw(&f, 4); }
                break;
            }
            case 'i': {
                put32(static_cast<std::uint32_t>(p.iv.size())); put32(0); put32(static_cast<std::uint32_t>(4 * p.iv.size()));
                for (const std::int64_t v : p.iv) { const std::int32_t w = static_cast<std::int32_t>(v); raw(&w, 4); }
                break;
            }
            case 'l': put32(static_cast<std::uint32_t>(p.iv.size())); put32(0); put32(static_cast<std::uint32_t>(8 * p.iv.size())); raw(p.iv.data(), 8 * p.iv.size()); break;
        }
    }
    std::vector<std::uint8_t> out_;
    bool wide_;
};

}  // namespace
}  // namespace fbx_writer
