#pragma once

#include <cstdint>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

namespace shapeword {

using ObjectId = std::uint64_t;

// Where an object stands relative to another. The object's transform always holds the solved
// placement; a relation says which part of it follows from what, so it can be solved again when
// either object changes. Relations hold at rest: animation does not drag related objects along.
struct Relation {
    enum class Kind : std::uint8_t {
        On,       // rests on the target (the ground plane without one), at `at` or wherever it stands
        Inside,   // rests on what is inside the target, below `spot`
        Against,  // touches the target's surface, on the side `axis` and `positive` say
        Beside,   // next to the target's box on that side, `gap` apart
        Between,  // its middle at `t` between the middles of the target and `second`, seen from above
        Align,    // the `side` of its box in line with the target's, along `axes`
        Facing,   // turned about Z so its front faces the target
        Frames,   // a camera: stands where the target and `others` fill its picture, seen as `view` says
        Settle,   // fell from `start` and came to rest; falls again when what it lies on or among changes
    };
    enum class At : std::uint8_t { Anywhere, Spot, Edge };

    // The parts of a placement, as bits: what a relation decides.
    static constexpr unsigned kX = 1, kY = 2, kZ = 4, kTurn = 8;

    Kind kind = Kind::On;
    ObjectId target = 0;  // 0: the ground (On only)
    ObjectId second = 0;  // Between
    At at = At::Anywhere;
    glm::vec3 spot{0.5f};  // fractions of the target's box: x, y of its top (On); x, y, z (Inside)
    std::uint8_t axis = 0;  // Against, Beside and an edge: 0 x, 1 y, 2 z
    bool positive = true;   // the side toward + of that axis
    bool centered = false;  // Beside: also centered on the target along the other horizontal axis
    std::uint8_t axes = 0;  // Align: bits kX, kY, kZ
    std::int8_t side = 0;   // Align: -1 min, 0 center, 1 max
    float t = 0.5f;         // Between
    float gap = 0.0f;       // meters kept clear
    bool tilt = false;      // On: leans with the surface
    glm::quat turn{1.0f, 0.0f, 0.0f, 0.0f};  // the lean it was given, to take back before leaning anew
    // On, for scattered copies: the point under its origin is on the target's surface, on whichever side of
    // it, and it is sunk in until its low side touches (a tree on a slope); with `tilt`, leaning with it.
    bool rooted = false;
    std::vector<ObjectId> others;  // Frames: what else is to be in the picture
    glm::vec3 view{0.0f};          // Frames: which way it stands from them (degrees from +x), how high (degrees), and the margin (share of the picture)
    glm::vec3 start{0.0f};         // Settle: where it falls from, in the world
    glm::quat start_turn{1.0f, 0.0f, 0.0f, 0.0f};
    bool fallen = false;  // Settle: it has fallen from there and lies where it came to rest

    unsigned owns() const {
        switch (kind) {
            case Kind::On: return kZ | (at == At::Anywhere ? 0u : kX | kY);
            case Kind::Inside: return kX | kY | kZ;
            case Kind::Against:
            case Kind::Beside: return 1u << axis;
            case Kind::Between: return kX | kY;
            case Kind::Align: return axes;
            case Kind::Facing: return kTurn;
            case Kind::Frames:
            case Kind::Settle: return kX | kY | kZ | kTurn;
        }
        return 0;
    }
    // Decides all of where its object is, so it goes with no other.
    bool whole() const { return kind == Kind::Frames || kind == Kind::Settle; }
    // Every object it speaks of (0 for the ground).
    template <typename Visit>
    void each_target(const Visit& visit) const {
        visit(target);
        if (second != 0) visit(second);
        for (const ObjectId id : others) visit(id);
    }
    bool operator==(const Relation&) const = default;
};

}  // namespace shapeword
