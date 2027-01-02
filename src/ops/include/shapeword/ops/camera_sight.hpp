#pragma once

// What a camera sees of a scene, by casting rays through its picture: which things show and how much of it
// they fill, what the frame cuts off, what does not show at all, and where nothing but one bare surface is.
// Things are whole ones: a tree's trunk and crown together. Uses the shown meshes at rest, which must be up
// to date (evaluate_modifiers). Depth of field, fog and cut-out pictures are left out of account.

#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

// A part of the picture, from 0 to 1: from the left and from the top.
struct PictureBox {
    float left = 1.0f, top = 1.0f, right = 0.0f, bottom = 0.0f;
};

struct SeenThing {
    ObjectId object = 0;
    float share = 0.0f;   // of the picture
    PictureBox box;
    float inside = 1.0f;  // how much of what shows of it, in a view half as wide again, lies in the picture
    float open = 1.0f;    // of spots on it in the picture, how many nothing else hides; looked at only where little shows
    bool cut_left = false, cut_right = false, cut_top = false, cut_bottom = false;  // goes on beyond that edge
};

// An upright rectangle of the picture in which only one flat side of one object shows.
struct BareStretch {
    ObjectId object = 0;
    float share = 0.0f;
    PictureBox box;
};

struct CameraSight {
    std::vector<SeenThing> seen;     // largest first; glass and volumes, which one looks through, are left out
    std::vector<ObjectId> unseen;    // things of which nothing shows in the picture
    std::vector<BareStretch> bare;   // largest first, at least `least_bare` of the picture each, three at most
};

CameraSight camera_sight(const Scene& scene, const Object& camera, float aspect, float least_bare = 0.08f);

}  // namespace shapeword::ops
