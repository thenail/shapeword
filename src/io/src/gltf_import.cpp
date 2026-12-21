#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <functional>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <meshoptimizer.h>
#include <draco/compression/decode.h>
#include <draco/mesh/mesh.h>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/core/transform.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::io {
namespace {

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kGlbMagic = 0x46546C67;
constexpr std::uint32_t kChunkJson = 0x4E4F534A;
constexpr std::uint32_t kChunkBin = 0x004E4942;
constexpr int kMaxNodeDepth = 64;
constexpr std::size_t kMaxSkinBones = 1000;
constexpr std::size_t kMaxTargets = 1000;                  // morph targets per primitive
constexpr std::size_t kMaxTargetVertices = 16'000'000;   // vertices of all the morph targets together
constexpr std::size_t kMaxKeys = 4'000'000;  // read from the file, and made by sampling
constexpr float kSampleRate = 30.0f;          // samples per second, at least, where the file interpolates
constexpr float kMaxTurnPerSample = 2.0f;     // degrees, at most, between samples where the file interpolates

[[noreturn]] void bad(const std::string& message) {
    throw std::invalid_argument("invalid glTF file: " + message);
}

std::uint32_t read32(const Bytes& b, std::size_t at) {
    if (at + 4 > b.size()) bad("the file is truncated");
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

Bytes decode_base64(const std::string& text, std::size_t start) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    Bytes out;
    out.reserve((text.size() - start) * 3 / 4);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '=') break;
        const int v = value(c);
        if (v < 0) bad("a data URI is not valid base64");
        buffer = (buffer << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xff));
        }
    }
    return out;
}

// Index into a JSON array, with a readable error instead of an exception from the library.
const json& element(const json& doc, const char* array, std::size_t index) {
    if (!doc.contains(array) || !doc.at(array).is_array() || index >= doc.at(array).size()) {
        bad(std::string("reference to ") + array + "[" + std::to_string(index) + "], which does not exist");
    }
    return doc.at(array).at(index);
}

std::size_t index_field(const json& object, const char* key) {
    if (!object.contains(key) || !object.at(key).is_number_unsigned()) {
        bad(std::string("missing or invalid '") + key + "'");
    }
    return object.at(key).get<std::size_t>();
}

std::uint64_t size_field(const json& object, const char* key, std::uint64_t fallback) {
    if (!object.contains(key)) return fallback;
    if (!object.at(key).is_number_unsigned()) bad(std::string("'") + key + "' must be a non-negative integer");
    return object.at(key).get<std::uint64_t>();
}

float number(const json& value, float fallback) {
    return value.is_number() ? value.get<float>() : fallback;
}

// A bone name without a "name:" or "name|" prefix, a ".001" suffix or case.
std::string bone_key(std::string s) {
    if (const std::size_t at = s.find_last_of(":|"); at != std::string::npos) s = s.substr(at + 1);
    if (const std::size_t dot = s.find_last_of('.');
        dot != std::string::npos && dot + 1 < s.size() && s.find_first_not_of("0123456789", dot + 1) == std::string::npos) {
        s = s.substr(0, dot);
    }
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The part of a humanoid body a bone's name says it moves, for retargeting.
enum class BodyPart { None, Hips, Spine, Neck, Head, Shoulder, UpperArm, ForeArm, Hand, Thigh, Shin, Foot, Toe, Finger };
struct NamedPart {
    BodyPart part = BodyPart::None;
    int side = 0;    // 1 left, -1 right, 0 the middle
    int finger = 0;  // a finger's: 0 thumb, 1 index, 2 middle, 3 ring, 4 little
};

// From the names of Mixamo, Unity, Unreal, 3ds Max Biped, Blender (Rigify) and KayKit rigs, among others.
NamedPart body_part(const std::string& name) {
    const std::string key = bone_key(name);
    std::vector<std::string> tokens;
    std::string token;
    for (const char c : key) {
        if (c == ' ' || c == '_' || c == '.' || c == '-') {
            if (!token.empty()) tokens.push_back(std::move(token));
            token.clear();
        } else {
            token += c;
        }
    }
    if (!token.empty()) tokens.push_back(std::move(token));
    NamedPart named;
    std::string core;
    for (const std::string& t : tokens) {
        if (t == "l" || t == "left") {
            named.side = 1;
        } else if (t == "r" || t == "right") {
            named.side = -1;
        } else if (t == "ik" || t == "end" || t == "nub" || t == "tip" || t == "mch" || t == "ctrl" || t == "ear" || t == "lip") {
            return {};
        } else if (t != "mixamorig" && t != "def" && t != "org" && t != "bip01" && t != "bip001" && t != "bip") {
            core += t;
        }
    }
    const auto starts = [&](const char* s) { return core.rfind(s, 0) == 0; };
    const auto ends = [&](const std::string& s) { return core.size() >= s.size() && core.compare(core.size() - s.size(), s.size(), s) == 0; };
    const auto has = [&](const char* s) { return core.find(s) != std::string::npos; };
    if (named.side == 0) {
        for (const auto& [word, side] : {std::pair<const char*, int>{"left", 1}, {"right", -1}}) {
            const std::string w(word);
            if (starts(word)) {
                core = core.substr(w.size());
                named.side = side;
            } else if (ends(w)) {
                core = core.substr(0, core.size() - w.size());
                named.side = side;
            }
            if (named.side != 0) break;
        }
    }
    if (core.empty() || starts("ik") || ends("ik") || ends("end") || ends("nub")) return {};
    if (named.side != 0 && !has("twist") && !has("meta")) {
        int finger = 0;
        for (const char* word : {"thumb", "index", "middle", "ring", "pinky", "little"}) {
            if (has(word)) {
                named.part = BodyPart::Finger;
                named.finger = std::min(finger, 4);
                return named;
            }
            ++finger;
        }
    }
    for (const char* other : {"thumb", "index", "middle", "ring", "pinky", "little", "finger", "eye", "jaw", "tongue", "teeth", "brow",
                              "twist", "roll", "helper", "pole", "target", "control", "socket", "weapon", "prop", "slot", "corrective",
                              "hair", "top"}) {
        if (has(other)) return {};
    }
    if (named.side == 0) {
        if (core == "hips" || core == "hip" || core == "pelvis") named.part = BodyPart::Hips;
        else if (starts("spine") || has("chest") || core == "torso" || core == "abdomen" || core == "stomach" || core == "belly") named.part = BodyPart::Spine;
        else if (starts("neck")) named.part = BodyPart::Neck;
        else if (starts("head")) named.part = BodyPart::Head;
        return named;
    }
    if (has("upleg") || has("upperleg") || has("thigh") || core == "hip") named.part = BodyPart::Thigh;
    else if (has("lowerleg") || has("lowleg") || has("shin") || has("calf") || has("knee") || core == "leg") named.part = BodyPart::Shin;
    else if (has("foot") || has("ankle")) named.part = BodyPart::Foot;
    else if (has("toe") || core == "ball") named.part = BodyPart::Toe;
    else if (has("shoulder") || has("clavicle") || has("collar") || has("clav")) named.part = BodyPart::Shoulder;
    else if (has("forearm") || has("lowerarm") || has("lowarm") || has("elbow")) named.part = BodyPart::ForeArm;
    else if (has("upperarm") || has("uparm") || core == "arm") named.part = BodyPart::UpperArm;
    else if (has("hand") || has("wrist")) named.part = BodyPart::Hand;
    return named;
}

// The shortest turn taking the direction `from` onto `to` (both of length 1).
glm::mat3 shortest_turn(const glm::vec3& from, const glm::vec3& to) {
    const float c = glm::dot(from, to);
    if (c < -0.99999f) {
        const glm::vec3 side = std::abs(from.x) < 0.9f ? glm::cross(from, glm::vec3(1, 0, 0)) : glm::cross(from, glm::vec3(0, 1, 0));
        return glm::mat3_cast(glm::angleAxis(glm::pi<float>(), glm::normalize(side)));
    }
    const glm::vec3 axis = glm::cross(from, to);
    return glm::mat3_cast(glm::normalize(glm::quat(1.0f + c, axis.x, axis.y, axis.z)));
}

class Reader {
public:
    Reader(const Bytes& file, const BufferLoader& load_buffer, std::size_t max_vertices, std::string animation, const std::vector<RigBone>* rig,
           const RigOptions* rig_options)
        : rig_(rig), rig_options_(rig_options), load_buffer_(load_buffer), max_vertices_(max_vertices), animation_choice_(std::move(animation)) {
        if (file.size() >= 12 && read32(file, 0) == kGlbMagic) {
            parse_glb(file);
        } else {
            parse_json(std::string(file.begin(), file.end()));
        }
        if (!doc_.is_object()) bad("the top level is not a JSON object");
        const json asset = doc_.value("asset", json::object());
        const std::string version = asset.is_object() ? asset.value("version", "") : "";
        if (version.rfind("2.", 0) != 0) bad("only glTF 2.0 is supported (asset.version is '" + version + "')");
        // Extensions a file may require that are read here; any other required one is refused.
        static const std::set<std::string> understood = {"KHR_texture_transform", "KHR_mesh_quantization", "KHR_materials_emissive_strength",
                                                         "KHR_materials_transmission", "KHR_materials_ior", "KHR_lights_punctual",
                                                         "KHR_materials_volume", "KHR_materials_unlit", "KHR_materials_pbrSpecularGlossiness",
                                                         "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_specular",
                                                         "KHR_materials_iridescence", "KHR_materials_anisotropy", "KHR_materials_dispersion",
                                                         "KHR_materials_variants", "EXT_mesh_gpu_instancing", "EXT_meshopt_compression",
                                                         "KHR_meshopt_compression", "KHR_draco_mesh_compression"};
        const json required = doc_.value("extensionsRequired", json::array());
        if (required.is_array()) {
            for (const json& name : required) {
                if (name.is_string() && understood.count(name.get<std::string>()) != 0) continue;
                throw std::invalid_argument("the file requires the extension " + name.dump() + ", which is not supported");
            }
        }
    }

    ImportResult run() {
        std::vector<std::size_t> roots;
        if (doc_.contains("scenes") && doc_.at("scenes").is_array() && !doc_.at("scenes").empty()) {
            const std::size_t scene = doc_.contains("scene") ? index_field(doc_, "scene") : 0;
            for (const json& n : element(doc_, "scenes", scene).value("nodes", json::array())) {
                if (!n.is_number_unsigned()) bad("scene node indices must be integers");
                roots.push_back(n.get<std::size_t>());
            }
        } else if (doc_.contains("nodes") && doc_.at("nodes").is_array()) {
            std::set<std::size_t> children;
            for (const json& node : doc_.at("nodes")) {
                for (const json& c : node.value("children", json::array())) {
                    if (c.is_number_unsigned()) children.insert(c.get<std::size_t>());
                }
            }
            for (std::size_t i = 0; i < doc_.at("nodes").size(); ++i) {
                if (!children.count(i)) roots.push_back(i);
            }
        }
        if (rig_) return run_for_rig(roots);
        for (const json& skin : doc_.value("skins", json::array())) {
            if (!skin.is_object()) continue;
            for (const json& j : skin.value("joints", json::array())) {
                if (j.is_number_unsigned()) joints_.insert(j.get<std::size_t>());
            }
        }
        for (std::size_t root : roots) visit(root, SIZE_MAX, to_z_up_, 0, SIZE_MAX);
        if (result_.objects.empty()) {
            const json animations = doc_.value("animations", json::array());
            if (animations.is_array() && !animations.empty()) {
                throw std::invalid_argument("the file holds only animations: give 'rig' the name of a bone or skinned mesh of a character "
                                            "already in the scene (import it first) to load them onto it");
            }
            throw std::invalid_argument("the file contains no triangle meshes, lights or cameras to import");
        }
        make_bones();
        bind_skins();
        read_animations();
        carry_skeletons();
        return std::move(result_);
    }

private:
    // Only the animations, for the bones of a skeleton in the scene (see import_gltf).
    ImportResult run_for_rig(const std::vector<std::size_t>& roots) {
        // Which node is which bone: exact names first, then names without prefixes, suffixes or case.
        const auto key = [](std::string s) {
            if (const std::size_t at = s.find_last_of(":|"); at != std::string::npos) s = s.substr(at + 1);
            if (const std::size_t dot = s.find_last_of('.');
                dot != std::string::npos && dot + 1 < s.size() && s.find_first_not_of("0123456789", dot + 1) == std::string::npos) {
                s = s.substr(0, dot);
            }
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        const json nodes = doc_.value("nodes", json::array());
        if (!nodes.is_array()) bad("'nodes' must be an array");
        std::vector<bool> taken(rig_->size(), false);
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t n = 0; n < nodes.size(); ++n) {
                if (rig_match_.count(n) || !nodes[n].is_object()) continue;
                const std::string name = nodes[n].value("name", "");
                if (name.empty()) continue;
                for (std::size_t b = 0; b < rig_->size(); ++b) {
                    if (taken[b]) continue;
                    if (pass == 0 ? (*rig_)[b].name == name : key((*rig_)[b].name) == key(name)) {
                        rig_match_[n] = b;
                        taken[b] = true;
                        break;
                    }
                }
            }
        }
        for (const auto& [node, bone] : rig_match_) joints_.insert(node);
        for (const std::size_t root : roots) walk(root, SIZE_MAX, to_z_up_, 0);
        for (auto it = rig_match_.begin(); it != rig_match_.end();) {  // named like a bone, but not in the scene
            if (!nodes_.count(it->first)) {
                joints_.erase(it->first);
                it = rig_match_.erase(it);
            } else {
                ++it;
            }
        }
        if (rig_match_.empty() && rig_options_ != nullptr && rig_options_->retarget == RigOptions::Retarget::Never) {
            std::string names;
            for (std::size_t b = 0; b < rig_->size() && b < 5; ++b) names += (b ? ", '" : "'") + (*rig_)[b].name + "'";
            throw std::invalid_argument("none of the file's nodes is named like a bone of the rig (" + names +
                                        (rig_->size() > 5 ? ", ..." : "") + ")");
        }
        const json animations = doc_.value("animations", json::array());
        if (!animations.is_array() || animations.empty()) throw std::invalid_argument("the file has no animations");
        const RigOptions defaults;
        const RigOptions& options = rig_options_ != nullptr ? *rig_options_ : defaults;
        // Bones named alike may still sit otherwise (a Mixamo skeleton of another size or rest pose):
        // compare where each sits from the bone above it, in the file and in the rig.
        double apart = 0.0, length = 0.0;
        for (const auto& [node, bone] : rig_match_) {
            std::size_t above = nodes_.at(node).parent;
            while (above != SIZE_MAX && !rig_match_.count(above)) above = nodes_.at(above).parent;
            if (above == SIZE_MAX || (*rig_)[bone].parent != rig_match_.at(above)) continue;
            const glm::vec3 file_offset = glm::vec3(nodes_.at(node).world[3]) - glm::vec3(nodes_.at(above).world[3]);
            apart += glm::length(glm::vec3((*rig_)[bone].rest[3]) - file_offset);
            length += glm::length(file_offset);
        }
        const bool unlike = rig_match_.size() * 2 < rig_->size() || (length > 0.0 && apart > 0.2 * length);
        if (options.retarget == RigOptions::Retarget::Always || !options.bone_map.empty() ||
            (options.retarget == RigOptions::Retarget::Auto && unlike)) {
            rig_match_.clear();
            joints_.clear();
            return run_retarget(options);
        }
        make_bones();
        // A bone the file hangs from another than the rig does moves the wrong way.
        std::string moved_about;
        for (const auto& [node, bone] : rig_match_) {
            const std::size_t parent = parent_joint(node);
            const std::size_t file_parent = parent == SIZE_MAX ? SIZE_MAX : rig_match_.at(parent);
            if (file_parent != (*rig_)[bone].parent && moved_about.empty()) moved_about = (*rig_)[bone].name;
        }
        if (!moved_about.empty()) {
            warn_once("the file's skeleton is not built like the rig ('" + moved_about +
                      "' hangs from another bone), so some bones may not move as in the file");
        }
        read_animations();
        if (result_.clips.empty()) throw std::invalid_argument("the file's animations move none of the rig's bones");
        return std::move(result_);
    }

    // Retargeting: the file's animations onto a rig named or posed otherwise (see import_gltf).
    ImportResult run_retarget(const RigOptions& options) {
        const std::vector<RigBone>& rig = *rig_;
        const std::size_t count = rig.size();
        Retarget r;
        r.source.assign(count, SIZE_MAX);
        r.above.assign(count, SIZE_MAX);
        r.object.assign(count, SIZE_MAX);
        r.correct.assign(count, glm::mat3(1.0f));
        std::vector<std::size_t> rig_depth(count, 0);
        for (std::size_t b = 0; b < count; ++b) {
            if (rig[b].parent != SIZE_MAX && rig[b].parent >= b) throw std::invalid_argument("the rig's bones must come after the bones they hang from");
            rig_depth[b] = rig[b].parent == SIZE_MAX ? 0 : rig_depth[rig[b].parent] + 1;
            r.rest.push_back((rig[b].parent == SIZE_MAX ? options.world : r.rest[rig[b].parent]) * rig[b].rest);
        }
        std::map<std::size_t, std::size_t> node_depth;
        std::map<std::size_t, std::string> node_name;
        for (const std::size_t n : order_) {
            const std::size_t parent = nodes_.at(n).parent;
            node_depth[n] = parent == SIZE_MAX ? 0 : node_depth.at(parent) + 1;
            node_name[n] = element(doc_, "nodes", n).value("name", "");
        }
        std::set<std::size_t> taken;  // the file's nodes paired already
        const auto pair = [&](std::size_t b, std::size_t n) {
            if (r.source[b] != SIZE_MAX || taken.count(n)) return;
            r.source[b] = n;
            taken.insert(n);
        };
        // 1. As the caller says.
        for (const auto& [file_bone, rig_bone] : options.bone_map) {
            std::size_t n = SIZE_MAX, b = SIZE_MAX;
            for (int pass = 0; pass < 2 && n == SIZE_MAX; ++pass) {
                for (const std::size_t node : order_) {
                    if (pass == 0 ? node_name[node] == file_bone : bone_key(node_name[node]) == bone_key(file_bone)) {
                        n = node;
                        break;
                    }
                }
            }
            for (int pass = 0; pass < 2 && b == SIZE_MAX; ++pass) {
                for (std::size_t i = 0; i < count; ++i) {
                    if (pass == 0 ? rig[i].name == rig_bone : bone_key(rig[i].name) == bone_key(rig_bone)) {
                        b = i;
                        break;
                    }
                }
            }
            if (n == SIZE_MAX) throw std::invalid_argument("'bone_map': the file has no bone named '" + file_bone + "'");
            if (b == SIZE_MAX) throw std::invalid_argument("'bone_map': the rig has no bone named '" + rig_bone + "'");
            if (r.source[b] != SIZE_MAX) throw std::invalid_argument("'bone_map' pairs the rig's '" + rig_bone + "' twice");
            if (taken.count(n)) throw std::invalid_argument("'bone_map' pairs the file's '" + file_bone + "' twice");
            pair(b, n);
        }
        // 2. By the body part the names say: the one nearest the top of each (a wrist before a hand),
        // and the spines, in order up the back, spread over each other.
        struct Parts {
            std::map<std::pair<BodyPart, int>, std::pair<std::size_t, std::size_t>> single;  // (part, side) -> (depth, bone)
            std::vector<std::pair<std::size_t, std::size_t>> spine;                          // (depth, bone)
            std::map<std::pair<int, int>, std::vector<std::pair<std::size_t, std::size_t>>> fingers;  // (finger, side) -> (depth, bone)
            void add(const std::string& name, std::size_t depth, std::size_t bone) {
                const NamedPart p = body_part(name);
                if (p.part == BodyPart::None) return;
                if (p.part == BodyPart::Finger) {
                    fingers[{p.finger, p.side}].emplace_back(depth, bone);
                    return;
                }
                if (p.part == BodyPart::Spine) {
                    spine.emplace_back(depth, bone);
                    return;
                }
                const auto key = std::make_pair(p.part, p.side);
                const auto it = single.find(key);
                if (it == single.end() || depth < it->second.first) single[key] = {depth, bone};
            }
            void finish() {
                const auto by_depth = [](const auto& a, const auto& b) { return a.first < b.first; };
                std::stable_sort(spine.begin(), spine.end(), by_depth);
                for (auto& [key, list] : fingers) std::stable_sort(list.begin(), list.end(), by_depth);
                const auto hips = std::make_pair(BodyPart::Hips, 0);
                if (!single.count(hips) && spine.size() >= 2) {  // Rigify's hips are its first spine bone
                    single[hips] = spine.front();
                    spine.erase(spine.begin());
                }
            }
        } rig_parts, file_parts;
        for (std::size_t b = 0; b < count; ++b) rig_parts.add(rig[b].name, rig_depth[b], b);
        for (const std::size_t n : order_) file_parts.add(node_name[n], node_depth[n], n);
        rig_parts.finish();
        file_parts.finish();
        for (const auto& [key, at] : rig_parts.single) {
            const auto it = file_parts.single.find(key);
            if (it != file_parts.single.end()) pair(at.second, it->second.second);
        }
        for (const auto& [key, list] : rig_parts.fingers) {  // joint by joint from the hand
            const auto it = file_parts.fingers.find(key);
            if (it == file_parts.fingers.end()) continue;
            for (std::size_t k = 0; k < list.size() && k < it->second.size(); ++k) pair(list[k].second, it->second[k].second);
        }
        const std::size_t rig_spines = rig_parts.spine.size(), file_spines = file_parts.spine.size();
        for (std::size_t i = 0; i < rig_spines && file_spines > 0; ++i) {
            const std::size_t j = rig_spines == 1 ? (file_spines - 1) / 2
                                                  : static_cast<std::size_t>(std::lround(static_cast<double>(i) * static_cast<double>(file_spines - 1) /
                                                                                         static_cast<double>(rig_spines - 1)));
            pair(rig_parts.spine[i].second, file_parts.spine[j].second);
        }
        // 3. By name, for the rest (fingers, tails, props of the same name).
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t b = 0; b < count; ++b) {
                if (r.source[b] != SIZE_MAX) continue;
                for (const std::size_t n : order_) {
                    if (taken.count(n) || node_name[n].empty()) continue;
                    if (pass == 0 ? node_name[n] == rig[b].name : bone_key(node_name[n]) == bone_key(rig[b].name)) {
                        pair(b, n);
                        break;
                    }
                }
            }
        }
        std::size_t paired = 0;
        for (std::size_t b = 0; b < count; ++b) paired += r.source[b] != SIZE_MAX;
        if (paired == 0) {
            throw std::invalid_argument("none of the file's bones could be paired with the rig's: name the body parts (hips, spine, "
                                        "head, upperarm.l...) or pair them with 'bone_map'");
        }
        for (std::size_t b = 0; b < count; ++b) {
            for (std::size_t up = rig[b].parent; up != SIZE_MAX; up = rig[up].parent) {
                if (r.source[up] != SIZE_MAX) {
                    r.above[b] = up;
                    break;
                }
            }
        }
        const auto rig_at = [&](std::size_t b) { return glm::vec3(r.rest[b][3]); };
        const auto file_at = [&](std::size_t n) { return glm::vec3(nodes_.at(n).world[3]); };

        // Facing: the turn about the up axis that best lays the file's paired joints onto the rig's.
        glm::vec3 rig_center(0.0f), file_center(0.0f);
        for (std::size_t b = 0; b < count; ++b) {
            if (r.source[b] == SIZE_MAX) continue;
            rig_center += rig_at(b);
            file_center += file_at(r.source[b]);
        }
        rig_center /= static_cast<float>(paired);
        file_center /= static_cast<float>(paired);
        double across = 0.0, along = 0.0;
        for (std::size_t b = 0; b < count; ++b) {
            if (r.source[b] == SIZE_MAX) continue;
            const glm::vec3 t = rig_at(b) - rig_center, s = file_at(r.source[b]) - file_center;
            across += static_cast<double>(s.x) * t.y - static_cast<double>(s.y) * t.x;
            along += static_cast<double>(s.x) * t.x + static_cast<double>(s.y) * t.y;
        }
        if (std::abs(across) + std::abs(along) > 1e-12) {
            r.face = glm::mat3(glm::rotate(glm::mat4(1.0f), static_cast<float>(std::atan2(across, along)), glm::vec3(0, 0, 1)));
        }
        // Size: the paired bones' lengths, the rig's against the file's.
        double rig_length = 0.0, file_length = 0.0;
        for (std::size_t b = 0; b < count; ++b) {
            if (r.source[b] == SIZE_MAX || r.above[b] == SIZE_MAX) continue;
            rig_length += glm::length(rig_at(b) - rig_at(r.above[b]));
            file_length += glm::length(file_at(r.source[b]) - file_at(r.source[r.above[b]]));
        }
        if (file_length > 1e-9 && rig_length > 1e-9) r.scale = static_cast<float>(rig_length / file_length);
        // The rest pose: each paired bone first turns to point as the file's does at rest, toward the
        // paired bone below that carries on its line (the spine from the hips, the neck from the chest,
        // the middle finger from the hand); a bone with none below turns with the one above.
        std::vector<std::size_t> below_count(count, 0);
        for (std::size_t b = count; b-- > 0;) {
            if (r.source[b] != SIZE_MAX && r.above[b] != SIZE_MAX) below_count[r.above[b]] += below_count[b] + 1;
        }
        for (std::size_t b = 0; b < count; ++b) {
            if (r.source[b] == SIZE_MAX) continue;
            if (r.above[b] == SIZE_MAX && (r.travels == SIZE_MAX || below_count[b] > below_count[r.travels])) r.travels = b;
            glm::vec3 incoming(0, 0, 1);
            if (r.above[b] != SIZE_MAX && glm::length(rig_at(b) - rig_at(r.above[b])) > 1e-6f) incoming = glm::normalize(rig_at(b) - rig_at(r.above[b]));
            std::size_t next = SIZE_MAX;
            float best = -2.0f;
            for (std::size_t c = b + 1; c < count; ++c) {
                if (r.source[c] == SIZE_MAX || r.above[c] != b) continue;
                const glm::vec3 to = rig_at(c) - rig_at(b);
                const glm::vec3 from = file_at(r.source[c]) - file_at(r.source[b]);
                if (!(glm::length(to) > 1e-6f) || !(glm::length(from) > 1e-9f)) continue;
                const float d = glm::dot(glm::normalize(to), incoming);
                if (d > best) {
                    best = d;
                    next = c;
                }
            }
            if (next != SIZE_MAX) {
                const glm::vec3 to = glm::normalize(rig_at(next) - rig_at(b));
                const glm::vec3 from = glm::normalize(r.face * (file_at(r.source[next]) - file_at(r.source[b])));
                r.correct[b] = shortest_turn(to, from);
            } else if (r.above[b] != SIZE_MAX) {
                r.correct[b] = r.correct[r.above[b]];
            }
        }
        for (std::size_t b = 0; b < count; ++b) {
            if (r.source[b] == SIZE_MAX) continue;
            ImportedObject bone;
            bone.type = ObjectType::Bone;
            bone.name = rig[b].name;
            bone.transform = transform_from_matrix(rig[b].rest);
            bone.rig_bone = b;
            r.object[b] = result_.objects.size();
            result_.objects.push_back(std::move(bone));
            result_.retargeted.emplace_back(node_name[r.source[b]], rig[b].name);
        }
        if (paired * 2 < count) {
            warn_once("only " + std::to_string(paired) + " of the rig's " + std::to_string(count) +
                      " bones could be paired with the file's; the others keep their rest pose (pair more with 'bone_map')");
        }
        retarget_ = std::move(r);
        frame_ = {};
        frame_.world.assign(count, std::nullopt);
        read_animations();
        if (result_.clips.empty()) throw std::invalid_argument("the file's animations move none of the bones paired with the rig's");
        return std::move(result_);
    }

    // The file's node in the world at `time`, remembered for the frame being retargeted.
    const glm::mat4& retarget_source(std::size_t node) const {
        const auto it = frame_.source.find(node);
        if (it != frame_.source.end()) return it->second;
        const std::size_t parent = nodes_.at(node).parent;
        const glm::mat4 world = (parent == SIZE_MAX ? to_z_up_ : retarget_source(parent)) * local_at(node, frame_.time);
        return frame_.source[node] = world;
    }

    // How the file's node is turned from its rest in the world at the frame's time.
    glm::mat3 source_turn(std::size_t n) const {
        return glm::mat3(rotation_of(retarget_source(n))) * glm::transpose(glm::mat3(rotation_of(nodes_.at(n).world)));
    }

    // How a rig bone is turned from its rest in the world at the frame's time.
    glm::mat3 retarget_turn(std::size_t b) const {
        const Retarget& r = *retarget_;
        if (r.source[b] == SIZE_MAX) return r.above[b] == SIZE_MAX ? glm::mat3(1.0f) : retarget_turn(r.above[b]);
        return r.face * source_turn(r.source[b]) * glm::transpose(r.face) * r.correct[b];
    }

    // A rig bone in the world at the frame's time.
    const glm::mat4& retarget_world(std::size_t b) const {
        if (frame_.world[b]) return *frame_.world[b];
        const Retarget& r = *retarget_;
        const std::size_t parent = (*rig_)[b].parent;
        glm::mat4 world = r.rest[b];
        if (r.source[b] != SIZE_MAX || r.above[b] != SIZE_MAX) {
            world = glm::mat4(retarget_turn(b) * glm::mat3(r.rest[b]));
            if (b == r.travels) {
                const std::size_t n = r.source[b];
                const glm::vec3 moved = glm::vec3(retarget_source(n)[3]) - glm::vec3(nodes_.at(n).world[3]);
                world[3] = glm::vec4(glm::vec3(r.rest[b][3]) + r.scale * (r.face * moved), 1.0f);
            } else {
                const glm::mat4& up = parent == SIZE_MAX ? rig_options_world() : retarget_world(parent);
                world[3] = up * (*rig_)[b].rest[3];
                if (r.source[b] != SIZE_MAX && r.above[b] != SIZE_MAX) {
                    // Where the file moves the bone from the paired bone above it, other than by turning
                    // with it (a hips' bob under a travelling root, a shrug of a shoulder the rig lacks).
                    const std::size_t n = r.source[b], a = r.source[r.above[b]];
                    const glm::vec3 now = glm::vec3(retarget_source(n)[3]) - glm::vec3(retarget_source(a)[3]);
                    const glm::vec3 rest = glm::vec3(nodes_.at(n).world[3]) - glm::vec3(nodes_.at(a).world[3]);
                    const glm::vec3 shift = now - source_turn(a) * rest;
                    world[3] += glm::vec4(r.scale * (r.face * shift), 0.0f);
                }
            }
        }
        return *(frame_.world[b] = world);
    }

    glm::mat4 rig_options_world() const { return rig_options_ ? rig_options_->world : glm::mat4(1.0f); }

    // A paired rig bone's placement relative to the bone above it (or the rig's holder) at `time`.
    glm::mat4 retarget_local(std::size_t b, float time) const {
        if (frame_.time != time) {
            frame_.time = time;
            frame_.source.clear();
            std::fill(frame_.world.begin(), frame_.world.end(), std::nullopt);
        }
        const std::size_t parent = (*rig_)[b].parent;
        return glm::inverse(parent == SIZE_MAX ? rig_options_world() : retarget_world(parent)) * retarget_world(b);
    }

    // The nodes' places at rest, for run_for_rig (which makes no meshes, lights or cameras).
    void walk(std::size_t index, std::size_t parent_node, const glm::mat4& parent, int depth) {
        if (depth > kMaxNodeDepth) bad("the node hierarchy is too deep or loops");
        if (nodes_.count(index)) return;
        const json& node = element(doc_, "nodes", index);
        const glm::mat4 local = local_matrix(node);
        nodes_[index] = {parent_node, local, parent * local};
        order_.push_back(index);
        for (const json& c : node.value("children", json::array())) {
            if (!c.is_number_unsigned()) bad("node children must be integers");
            walk(c.get<std::size_t>(), index, parent * local, depth + 1);
        }
    }

    void parse_json(const std::string& text) {
        try {
            doc_ = json::parse(text);
        } catch (const json::exception&) {
            bad("it is neither a .glb file nor valid glTF JSON");
        }
    }

    void parse_glb(const Bytes& file) {
        const std::uint32_t version = read32(file, 4);
        const std::uint64_t length = read32(file, 8);
        if (version != 2) bad("only binary glTF version 2 is supported");
        if (length > file.size()) bad("the file is truncated");
        std::size_t at = 12;
        bool have_json = false;
        while (at + 8 <= length) {
            const std::uint64_t chunk_length = read32(file, at);
            const std::uint32_t type = read32(file, at + 4);
            at += 8;
            if (at + chunk_length > length) bad("a chunk runs past the end of the file");
            if (type == kChunkJson && !have_json) {
                parse_json(std::string(file.begin() + static_cast<std::ptrdiff_t>(at),
                                       file.begin() + static_cast<std::ptrdiff_t>(at + chunk_length)));
                have_json = true;
            } else if (type == kChunkBin && !glb_bin_) {
                glb_bin_ = Bytes(file.begin() + static_cast<std::ptrdiff_t>(at), file.begin() + static_cast<std::ptrdiff_t>(at + chunk_length));
            }
            at += static_cast<std::size_t>((chunk_length + 3) & ~std::uint64_t{3});
        }
        if (!have_json) bad("the .glb has no JSON chunk");
    }

    const Bytes& buffer(std::size_t index) {
        const json& b = element(doc_, "buffers", index);  // checks the index before it sizes anything
        if (index >= buffers_.size()) buffers_.resize(index + 1);
        if (buffers_[index]) return *buffers_[index];
        const std::uint64_t length = size_field(b, "byteLength", 0);
        Bytes data;
        if (!b.contains("uri")) {
            if (index != 0 || !glb_bin_) bad("buffer " + std::to_string(index) + " has no data");
            data = *glb_bin_;
        } else {
            const std::string uri = b.at("uri").is_string() ? b.at("uri").get<std::string>() : std::string();
            if (uri.rfind("data:", 0) == 0) {
                const std::size_t comma = uri.find(',');
                if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos) {
                    bad("only base64 data URIs are supported");
                }
                data = decode_base64(uri, comma + 1);
            } else {
                if (!load_buffer_) bad("it refers to an external file '" + uri + "'");
                data = load_buffer_(uri);
            }
        }
        if (data.size() < length) bad("buffer " + std::to_string(index) + " is shorter than its byteLength");
        buffers_[index] = std::move(data);
        return *buffers_[index];
    }

    struct View {
        const std::uint8_t* data;
        std::uint64_t length;
        std::uint64_t stride;  // 0 = tightly packed
    };

    View view(std::size_t index) {
        const json& v = element(doc_, "bufferViews", index);
        if (const json* meshopt = meshopt_of(v)) return compressed_view(index, *meshopt);
        const Bytes& b = buffer(index_field(v, "buffer"));
        const std::uint64_t offset = size_field(v, "byteOffset", 0);
        const std::uint64_t length = size_field(v, "byteLength", 0);
        if (offset > b.size() || length > b.size() - offset) bad("bufferView " + std::to_string(index) + " runs past its buffer");
        return {b.data() + offset, length, size_field(v, "byteStride", 0)};
    }

    // A buffer view's EXT_meshopt_compression (or KHR_) part, if it has one.
    static const json* meshopt_of(const json& v) {
        const auto extensions = v.find("extensions");
        if (extensions == v.end() || !extensions->is_object()) return nullptr;
        for (const char* name : {"KHR_meshopt_compression", "EXT_meshopt_compression"}) {
            const auto it = extensions->find(name);
            if (it != extensions->end() && it->is_object()) return &*it;
        }
        return nullptr;
    }

    // A meshopt-compressed buffer view, decoded once: `count` elements of `byteStride` bytes
    // (vertex attributes, triangle indices or plain index lists), then un-filtered (octahedral
    // normals, quaternions, exponent-coded floats, colors) as the file says. The decoders check
    // every read against the compressed data, and the size is capped before anything is allocated.
    View compressed_view(std::size_t index, const json& c) {
        const auto found = decoded_views_.find(index);
        if (found != decoded_views_.end()) return {found->second.data(), found->second.size(), found->second.stride};
        const std::string where = "bufferView " + std::to_string(index);
        const Bytes& b = buffer(index_field(c, "buffer"));
        const std::uint64_t offset = size_field(c, "byteOffset", 0);
        const std::uint64_t length = size_field(c, "byteLength", 0);
        if (offset > b.size() || length > b.size() - offset) bad(where + "'s compressed data runs past its buffer");
        const std::uint64_t stride = size_field(c, "byteStride", 0);
        const std::uint64_t count = size_field(c, "count", 0);
        const std::string mode = c.value("mode", "");
        const std::string filter = c.value("filter", "NONE");
        if (mode == "ATTRIBUTES") {
            if (stride == 0 || stride > 256 || stride % 4 != 0) bad(where + " has a compressed byteStride that is not a multiple of 4 up to 256");
        } else if (mode == "TRIANGLES" || mode == "INDICES") {
            if (stride != 2 && stride != 4) bad(where + " has compressed indices that are not 2 or 4 bytes");
            if (mode == "TRIANGLES" && count % 3 != 0) bad(where + " has a compressed triangle count that is not a multiple of 3");
            if (filter != "NONE") bad(where + " filters indices, which is not allowed");
        } else {
            bad(where + " has an unknown compression mode '" + mode + "'");
        }
        if (count > max_vertices_ * 6 || count * stride > (std::uint64_t{512} << 20)) bad(where + " decompresses to more than 512 MB");
        DecodedView out;
        out.stride = stride;
        out.bytes.resize(static_cast<std::size_t>(count * stride));
        const unsigned char* data = b.data() + offset;
        const auto n = static_cast<std::size_t>(count), size = static_cast<std::size_t>(stride), bytes = static_cast<std::size_t>(length);
        int failed = 0;
        if (mode == "ATTRIBUTES") failed = meshopt_decodeVertexBuffer(out.bytes.data(), n, size, data, bytes);
        else if (mode == "TRIANGLES") failed = meshopt_decodeIndexBuffer(out.bytes.data(), n, size, data, bytes);
        else failed = meshopt_decodeIndexSequence(out.bytes.data(), n, size, data, bytes);
        if (failed != 0) bad(where + "'s compressed data is damaged or uses a newer encoding");
        if (filter == "OCTAHEDRAL") {
            if (stride != 4 && stride != 8) bad(where + ": an octahedral filter needs 4 or 8 bytes per element");
            meshopt_decodeFilterOct(out.bytes.data(), n, size);
        } else if (filter == "QUATERNION") {
            if (stride != 8) bad(where + ": a quaternion filter needs 8 bytes per element");
            meshopt_decodeFilterQuat(out.bytes.data(), n, size);
        } else if (filter == "EXPONENTIAL") {
            meshopt_decodeFilterExp(out.bytes.data(), n, size);  // any multiple of 4
        } else if (filter == "COLOR") {
            if (stride != 4 && stride != 8) bad(where + ": a color filter needs 4 or 8 bytes per element");
            meshopt_decodeFilterColor(out.bytes.data(), n, size);
        } else if (filter != "NONE") {
            bad(where + " has an unknown compression filter '" + filter + "'");
        }
        const DecodedView& kept = decoded_views_.emplace(index, std::move(out)).first->second;
        return {kept.data(), kept.size(), kept.stride};
    }

    // Reads an accessor as `components` values per element, converted to float or uint32. Sparse
    // accessors (a few elements replaced, over zeros or over a buffer view) are filled in.
    template <typename Out>
    std::vector<Out> read_accessor(std::size_t index, int components, const std::set<int>& allowed_types) {
        const json& a = element(doc_, "accessors", index);
        const int type = static_cast<int>(size_field(a, "componentType", 0));
        if (!allowed_types.count(type)) bad("accessor " + std::to_string(index) + " has an unsupported component type " + std::to_string(type));
        const std::string shape = a.value("type", "");
        const char* expected = components == 1 ? "SCALAR" : components == 2 ? "VEC2" : components == 3 ? "VEC3" : components == 4 ? "VEC4" : "MAT4";
        if (shape != expected) bad("accessor " + std::to_string(index) + " has type '" + shape + "', not " + expected);
        const std::uint64_t count = size_field(a, "count", 0);
        if (count > max_vertices_ * 6) bad("accessor " + std::to_string(index) + " is too large");
        const std::uint64_t component_size = type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : 1;
        const std::uint64_t element_size = component_size * static_cast<std::uint64_t>(components);
        // Normalized integers (texture coordinates, weights, rotations) map to 0..1, or -1..1 if signed.
        const bool normalized = std::is_floating_point_v<Out> && a.value("normalized", false) && type != 5126;
        const float unit = type == 5123 ? 65535.0f : type == 5122 ? 32767.0f : type == 5120 ? 127.0f : 255.0f;
        const auto decode = [&](const std::uint8_t* p, Out* to) {
            for (int c = 0; c < components; ++c) {
                const std::uint8_t* q = p + static_cast<std::uint64_t>(c) * component_size;
                if (type == 5126) {
                    float f;
                    std::memcpy(&f, q, 4);
                    to[c] = static_cast<Out>(f);
                } else if (type == 5125) {
                    std::uint32_t u;
                    std::memcpy(&u, q, 4);
                    to[c] = static_cast<Out>(u);
                } else if (type == 5123) {
                    std::uint16_t u;
                    std::memcpy(&u, q, 2);
                    to[c] = normalized ? static_cast<Out>(static_cast<float>(u) / unit) : static_cast<Out>(u);
                } else if (type == 5122 || type == 5120) {  // signed: whole numbers unless normalized
                    std::int16_t i16 = 0;
                    if (type == 5122) {
                        std::memcpy(&i16, q, 2);
                    } else {
                        i16 = static_cast<std::int8_t>(*q);
                    }
                    to[c] = normalized ? static_cast<Out>(std::max(static_cast<float>(i16) / unit, -1.0f)) : static_cast<Out>(i16);
                } else {
                    to[c] = normalized ? static_cast<Out>(static_cast<float>(*q) / unit) : static_cast<Out>(*q);
                }
            }
        };
        std::vector<Out> out;
        if (count == 0) return out;
        if (const auto d = draco_accessors_.find(index); d != draco_accessors_.end() && !a.contains("bufferView")) {
            if (d->second.components != components || d->second.values.size() != count * static_cast<std::uint64_t>(components)) {
                bad("accessor " + std::to_string(index) + " does not match its Draco-compressed data");
            }
            out.reserve(d->second.values.size());
            for (const double value : d->second.values) {
                if constexpr (std::is_floating_point_v<Out>) {
                    out.push_back(static_cast<Out>(value));
                } else {
                    if (!(value >= 0.0 && value <= 4294967295.0) || value != std::floor(value)) bad("accessor " + std::to_string(index) + " has Draco values that are not whole numbers");
                    out.push_back(static_cast<Out>(value));
                }
            }
            return out;
        }
        if (a.contains("bufferView")) {
            const View v = view(index_field(a, "bufferView"));
            const std::uint64_t offset = size_field(a, "byteOffset", 0);
            const std::uint64_t stride = v.stride ? v.stride : element_size;
            if (stride < element_size || stride > (components == 16 ? 64u : 252u)) bad("accessor " + std::to_string(index) + " has an invalid stride");
            // count is capped above and stride at 252, so this cannot overflow.
            if (offset > v.length || offset + (count - 1) * stride + element_size > v.length) {
                bad("accessor " + std::to_string(index) + " runs past its bufferView");
            }
            out.resize(static_cast<std::size_t>(count * static_cast<std::uint64_t>(components)));
            for (std::uint64_t i = 0; i < count; ++i) decode(v.data + offset + i * stride, out.data() + i * static_cast<std::uint64_t>(components));
        } else if (a.contains("sparse")) {
            out.assign(static_cast<std::size_t>(count * static_cast<std::uint64_t>(components)), Out{});  // zeros
        } else {
            bad("accessor " + std::to_string(index) + " has no data");
        }
        if (a.contains("sparse")) {
            const json& sparse = a.at("sparse");
            if (!sparse.is_object()) bad("accessor " + std::to_string(index) + " has an invalid sparse part");
            const std::uint64_t changed = size_field(sparse, "count", 0);
            if (changed == 0 || changed > count) bad("accessor " + std::to_string(index) + " replaces more elements than it has");
            if (!sparse.contains("indices") || !sparse.at("indices").is_object() || !sparse.contains("values") || !sparse.at("values").is_object()) {
                bad("accessor " + std::to_string(index) + "'s sparse part needs indices and values");
            }
            const json& ij = sparse.at("indices");
            const json& vj = sparse.at("values");
            const int index_type = static_cast<int>(size_field(ij, "componentType", 0));
            if (index_type != 5121 && index_type != 5123 && index_type != 5125) bad("accessor " + std::to_string(index) + " has invalid sparse indices");
            const std::uint64_t index_size = index_type == 5125 ? 4 : index_type == 5123 ? 2 : 1;
            const View iv = view(index_field(ij, "bufferView"));
            const View vv = view(index_field(vj, "bufferView"));
            const std::uint64_t io = size_field(ij, "byteOffset", 0), vo = size_field(vj, "byteOffset", 0);
            if (io > iv.length || changed * index_size > iv.length - io || vo > vv.length || changed * element_size > vv.length - vo) {
                bad("accessor " + std::to_string(index) + "'s sparse part runs past its bufferView");
            }
            std::uint64_t previous = 0;
            for (std::uint64_t j = 0; j < changed; ++j) {
                std::uint32_t at = 0;
                const std::uint8_t* q = iv.data + io + j * index_size;
                if (index_size == 4) {
                    std::memcpy(&at, q, 4);
                } else if (index_size == 2) {
                    std::uint16_t u;
                    std::memcpy(&u, q, 2);
                    at = u;
                } else {
                    at = *q;
                }
                if (at >= count || (j > 0 && at <= previous)) bad("accessor " + std::to_string(index) + "'s sparse indices must increase and stay in range");
                previous = at;
                decode(vv.data + vo + j * element_size, out.data() + static_cast<std::uint64_t>(at) * static_cast<std::uint64_t>(components));
            }
        }
        return out;
    }

    glm::mat4 local_matrix(const json& node) {
        if (node.contains("matrix")) {
            const json& m = node.at("matrix");
            if (!m.is_array() || m.size() != 16) bad("a node matrix must have 16 numbers");
            float values[16];
            for (std::size_t i = 0; i < 16; ++i) values[i] = number(m[i], 0.0f);
            return glm::make_mat4(values);
        }
        glm::vec3 t(0.0f), s(1.0f);
        glm::quat r(1.0f, 0.0f, 0.0f, 0.0f);
        const json tj = node.value("translation", json::array());
        const json rj = node.value("rotation", json::array());
        const json sj = node.value("scale", json::array());
        if (tj.is_array() && tj.size() == 3) t = {number(tj[0], 0), number(tj[1], 0), number(tj[2], 0)};
        if (rj.is_array() && rj.size() == 4) r = glm::quat(number(rj[3], 1), number(rj[0], 0), number(rj[1], 0), number(rj[2], 0));
        if (sj.is_array() && sj.size() == 3) s = {number(sj[0], 1), number(sj[1], 1), number(sj[2], 1)};
        if (glm::length(r) > 0.0f) r = glm::normalize(r);
        return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
    }

    // `parent_object`: the object made for the nearest node above that has one (SIZE_MAX: none),
    // which the objects of this node hang from.
    void visit(std::size_t index, std::size_t parent_node, const glm::mat4& parent, int depth, std::size_t parent_object) {
        if (depth > kMaxNodeDepth) bad("the node hierarchy is too deep or loops");
        const json& node = element(doc_, "nodes", index);
        const glm::mat4 local = local_matrix(node);
        const glm::mat4 world = parent * local;
        const bool first = !nodes_.count(index);
        if (first) {  // a node listed twice keeps its first place for bones and motion
            nodes_[index] = {parent_node, local, world};
            order_.push_back(index);
        }
        std::size_t own = SIZE_MAX;
        const std::string node_name = node.value("name", "");
        if (node.contains("mesh")) {
            const std::size_t mesh = index_field(node, "mesh");
            std::string name = node_name;
            if (name.empty()) name = element(doc_, "meshes", mesh).value("name", "");
            if (name.empty()) name = "Imported";
            const std::size_t skin = node.contains("skin") ? index_field(node, "skin") : SIZE_MAX;
            const std::vector<glm::mat4> copies = instances(node, index, skin);
            if (copies.empty()) {
                own = add_mesh(mesh, world, name, index, skin, parent_object);
            } else {
                // EXT_mesh_gpu_instancing: one object per copy, all sharing the mesh; what hangs from
                // the node hangs from the first.
                for (std::size_t k = 0; k < copies.size(); ++k) {
                    const std::size_t made = add_mesh(mesh, world * copies[k], k == 0 ? name : name + "." + std::to_string(k), index, skin, parent_object);
                    if (k == 0) own = made;
                }
            }
        }
        if (node.contains("camera")) {
            const std::size_t made = add_camera(index_field(node, "camera"), world, node_name, index, parent_object);
            if (own == SIZE_MAX) own = made;
        }
        if (const json ext = node.value("extensions", json::object()); ext.is_object() && ext.contains("KHR_lights_punctual")) {
            const json& use = ext.at("KHR_lights_punctual");
            if (!use.is_object()) bad("a node's KHR_lights_punctual must be an object");
            const std::size_t made = add_light(index_field(use, "light"), world, node, index, parent_object);
            if (own == SIZE_MAX) own = made;
        }
        // A node without anything of its own that holds two or more parts becomes a group, as an empty
        // does in Blender, unless it only turns the file upright (a root that leaves the world as it is).
        if (own == SIZE_MAX && first && !joints_.count(index) && branches(index, depth) >= 2 &&
            !(parent_node == SIZE_MAX && near_identity(world))) {
            own = add_group(world, node_name.empty() ? "Group" : node_name, index, parent_object);
        }
        // Objects under a joint stay in the world, moved by it as before.
        const std::size_t below = joints_.count(index) ? SIZE_MAX : own != SIZE_MAX ? own : parent_object;
        for (const json& c : node.value("children", json::array())) {
            if (!c.is_number_unsigned()) bad("node children must be integers");
            visit(c.get<std::size_t>(), index, world, depth + 1, below);
        }
    }

    // The copies a node's EXT_mesh_gpu_instancing places, each relative to the node (none: not
    // instanced, or instancing that cannot be used here, with a warning).
    std::vector<glm::mat4> instances(const json& node, std::size_t index, std::size_t skin) {
        constexpr std::size_t kMaxInstances = 20000;
        const json ext = node.value("extensions", json::object());
        if (!ext.is_object() || !ext.contains("EXT_mesh_gpu_instancing")) return {};
        const json& use = ext.at("EXT_mesh_gpu_instancing");
        const json attributes = use.is_object() ? use.value("attributes", json::object()) : json::object();
        if (!attributes.is_object() || attributes.empty()) bad("a node's EXT_mesh_gpu_instancing has no attributes");
        if (skin != SIZE_MAX) {
            warn_once("instanced copies of a skinned mesh are not made: only the first is imported");
            return {};
        }
        for (const json& a : doc_.value("animations", json::array())) {
            for (const json& c : a.is_object() ? a.value("channels", json::array()) : json::array()) {
                const json target = c.is_object() ? c.value("target", json::object()) : json::object();
                if (target.is_object() && target.contains("node") && target.at("node").is_number_unsigned() && target.at("node").get<std::size_t>() == index) {
                    warn_once("instanced copies of an animated node are not made: only the first is imported");
                    return {};
                }
            }
        }
        std::vector<float> t, r, s;
        if (attributes.contains("TRANSLATION")) t = read_accessor<float>(index_field(attributes, "TRANSLATION"), 3, {5126, 5120, 5122});
        if (attributes.contains("ROTATION")) r = read_accessor<float>(index_field(attributes, "ROTATION"), 4, {5126, 5120, 5122});
        if (attributes.contains("SCALE")) s = read_accessor<float>(index_field(attributes, "SCALE"), 3, {5126, 5120, 5122});
        const std::size_t count = std::max({t.size() / 3, r.size() / 4, s.size() / 3});
        if ((!t.empty() && t.size() / 3 != count) || (!r.empty() && r.size() / 4 != count) || (!s.empty() && s.size() / 3 != count)) {
            bad("a node's EXT_mesh_gpu_instancing attributes have different counts");
        }
        if (count > kMaxInstances) bad("a node places more than " + std::to_string(kMaxInstances) + " instanced copies");
        std::vector<glm::mat4> copies(count, glm::mat4(1.0f));
        for (std::size_t k = 0; k < count; ++k) {
            glm::vec3 move(0.0f), size(1.0f);
            glm::quat turn(1.0f, 0.0f, 0.0f, 0.0f);
            if (!t.empty()) move = {t[3 * k], t[3 * k + 1], t[3 * k + 2]};
            if (!r.empty()) turn = glm::quat(r[4 * k + 3], r[4 * k], r[4 * k + 1], r[4 * k + 2]);
            if (!s.empty()) size = {s[3 * k], s[3 * k + 1], s[3 * k + 2]};
            if (glm::length(turn) > 0.0f) turn = glm::normalize(turn);
            copies[k] = glm::translate(glm::mat4(1.0f), move) * glm::mat4_cast(turn) * glm::scale(glm::mat4(1.0f), size);
        }
        return copies;
    }

    static bool near_identity(const glm::mat4& m) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                if (std::abs(m[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-4f) return false;
            }
        }
        return true;
    }

    // Whether a node or anything below it becomes an object that can hang from a group: a mesh that
    // is not bent by a skin, a light or a camera, not under a joint.
    bool leads(std::size_t index, int depth) {
        if (depth > kMaxNodeDepth) bad("the node hierarchy is too deep or loops");
        if (const auto it = leads_.find(index); it != leads_.end()) return it->second;
        const json& node = element(doc_, "nodes", index);
        bool result = false;
        if (!joints_.count(index)) {
            const json ext = node.value("extensions", json::object());
            result = (node.contains("mesh") && !node.contains("skin")) || node.contains("camera") ||
                     (ext.is_object() && ext.contains("KHR_lights_punctual"));
            for (const json& c : node.value("children", json::array())) {
                if (result) break;
                if (c.is_number_unsigned()) result = leads(c.get<std::size_t>(), depth + 1);
            }
        }
        leads_[index] = result;
        return result;
    }

    int branches(std::size_t index, int depth) {
        int count = 0;
        for (const json& c : element(doc_, "nodes", index).value("children", json::array())) {
            if (c.is_number_unsigned() && leads(c.get<std::size_t>(), depth + 1)) ++count;
        }
        return count;
    }

    // Where an object made earlier is in the world at rest, as the scene will place it.
    glm::mat4 object_world(std::size_t object) const {
        return object == SIZE_MAX ? glm::mat4(1.0f) : object_world_.at(object);
    }

    // The same while an animation plays: the file's motion of its node, with only the location for
    // an object whose shear went into its mesh.
    glm::mat4 object_world_at(std::size_t object, float time) const {
        if (object == SIZE_MAX) return glm::mat4(1.0f);
        const Placed& p = placed_.at(object);
        const glm::mat4 world = world_at(p.node, time);
        if (p.exact) return world;
        return glm::translate(glm::mat4(1.0f), glm::vec3(world[3]));
    }

    // Records where an object ended up, for the objects that hang from it and for its keys.
    void record(std::size_t object, std::size_t node, bool exact, std::size_t parent_object) {
        const ImportedObject& o = result_.objects[object];
        const glm::mat4 own = exact ? o.transform.matrix() : glm::translate(glm::mat4(1.0f), o.transform.translation);
        object_world_[object] = object_world(parent_object) * own;
        placed_[object] = {node, exact, parent_object};
    }

    // A transform relative to `parent_object` for a light, camera or group: a light or camera keeps
    // only its place and turn (they are not scaled), and hangs from its parent only when that is
    // not scaled either. Returns whether the split was exact.
    bool place_rigid(ImportedObject& object, const glm::mat4& world, std::size_t& parent_object, bool scaled) {
        if (!scaled && parent_object != SIZE_MAX) {
            const glm::mat3 p(object_world(parent_object));
            for (int c = 0; c < 3; ++c) {
                if (std::abs(glm::length(p[c]) - 1.0f) > 1e-3f) parent_object = SIZE_MAX;
            }
        }
        const glm::mat4 relative = glm::inverse(object_world(parent_object)) * world;
        bool exact = true;
        object.transform = transform_from_matrix(relative, &exact);
        if (!scaled) {
            object.transform.scale = glm::vec3(1.0f);
            exact = true;
        } else if (!exact) {
            object.transform = Transform{};
            object.transform.translation = glm::vec3(relative[3]);
        }
        object.parent = parent_object;
        return exact;
    }

    std::size_t add_group(const glm::mat4& world, const std::string& name, std::size_t node, std::size_t parent_object) {
        ImportedObject object;
        object.name = name;
        object.group = true;
        const bool exact = place_rigid(object, world, parent_object, true);
        const std::size_t index = result_.objects.size();
        result_.objects.push_back(std::move(object));
        record(index, node, exact, parent_object);
        others_.push_back({index, node, SIZE_MAX, exact, nullptr, parent_object});
        return index;
    }

    std::size_t add_camera(std::size_t camera_index, const glm::mat4& world, const std::string& node_name, std::size_t node,
                           std::size_t parent_object) {
        const json& source = element(doc_, "cameras", camera_index);
        if (source.value("type", "") != "perspective" || !source.contains("perspective") || !source.at("perspective").is_object()) {
            warn_once("skipped orthographic cameras");
            return SIZE_MAX;
        }
        const json& p = source.at("perspective");
        const float yfov = std::clamp(number(p.value("yfov", json()), 0.8f), 0.01f, 3.1f);
        const float aspect = std::clamp(number(p.value("aspectRatio", json()), 16.0f / 9.0f), 0.1f, 10.0f);
        // The angle across the wider side of the picture, which the lens is measured on (36 mm).
        const float half_wide = aspect >= 1.0f ? std::atan(std::tan(yfov * 0.5f) * aspect) : yfov * 0.5f;
        ImportedObject object;
        object.type = ObjectType::Camera;
        object.name = !node_name.empty() ? node_name : source.value("name", "") != "" ? source.value("name", "") : "Camera";
        object.camera.lens = std::clamp(18.0f / std::tan(half_wide), 1.0f, 5000.0f);
        object.camera.clip_start = std::clamp(number(p.value("znear", json()), 0.1f), 1e-4f, 1e4f);
        object.camera.clip_end = std::clamp(number(p.value("zfar", json()), 1000.0f), object.camera.clip_start * 2.0f, 1e7f);
        const bool exact = place_rigid(object, world, parent_object, false);
        const std::size_t index = result_.objects.size();
        result_.objects.push_back(std::move(object));
        record(index, node, exact, parent_object);
        others_.push_back({index, node, SIZE_MAX, exact, nullptr, parent_object});
        return index;
    }

    std::size_t add_light(std::size_t light_index, const glm::mat4& world, const json& node, std::size_t node_index, std::size_t parent_object) {
        const json ext = doc_.value("extensions", json::object());
        const json all = ext.is_object() && ext.contains("KHR_lights_punctual") && ext.at("KHR_lights_punctual").is_object()
                             ? ext.at("KHR_lights_punctual").value("lights", json::array())
                             : json::array();
        if (!all.is_array() || light_index >= all.size() || !all.at(light_index).is_object()) bad("a node names a light that is not in the file");
        const json& source = all.at(light_index);
        const std::string type = source.value("type", "");
        glm::vec3 color(1.0f);
        if (const json c = source.value("color", json()); c.is_array() && c.size() == 3) {
            for (int i = 0; i < 3; ++i) color[i] = std::clamp(number(c[static_cast<std::size_t>(i)], 1.0f), 0.0f, 1e3f);
        }
        const float intensity = std::clamp(number(source.value("intensity", json()), 1.0f), 0.0f, 1e9f);
        std::string name = node.value("name", "");
        if (name.empty()) name = source.value("name", "");
        if (type == "directional") {
            if (result_.sun) {
                warn_once("kept only the first directional light, as the sun");
            } else {
                const glm::vec3 toward = glm::vec3(world[2]);  // it shines along its node's -Z axis
                result_.sun = ImportedSun{glm::length(toward) > 0.0f ? glm::normalize(toward) : glm::vec3(0, 0, 1), color, std::min(intensity, 1e3f)};
            }
            return SIZE_MAX;
        }
        if (type != "point" && type != "spot") {
            warn_once("skipped lights of unknown types");
            return SIZE_MAX;
        }
        ImportedObject object;
        object.type = ObjectType::Light;
        object.name = name.empty() ? "Light" : name;
        Light& light = object.light;
        light.color = color;
        // Candela to watts of radiant power, with 683 lm/W, spread over the whole sphere (as exported).
        light.power = std::min(intensity * 4.0f * glm::pi<float>() / 683.0f, 1e7f);
        light.type = LightType::Point;
        if (type == "spot") {
            light.type = LightType::Spot;
            const json spot = source.value("spot", json::object());
            const float outer = std::clamp(number(spot.is_object() ? spot.value("outerConeAngle", json()) : json(), glm::quarter_pi<float>()), 0.01f,
                                           glm::half_pi<float>());
            const float inner = std::clamp(number(spot.is_object() ? spot.value("innerConeAngle", json()) : json(), 0.0f), 0.0f, outer);
            light.spot_size = std::clamp(glm::degrees(2.0f * outer), 1.0f, 180.0f);
            light.spot_blend = std::clamp(1.0f - inner / outer, 0.0f, 1.0f);
        }
        // Shapeword's own area lights, written as spots with their real shape kept in extras.
        if (const json extras = node.value("extras", json::object()); extras.is_object() && extras.contains("shapeword_area_light")) {
            const json& area = extras.at("shapeword_area_light");
            if (area.is_object()) {
                light.type = LightType::Area;
                light.size_x = std::clamp(number(area.value("size_x", json()), 1.0f), 1e-3f, 1e3f);
                light.size_y = std::clamp(number(area.value("size_y", json()), 1.0f), 1e-3f, 1e3f);
                light.power = std::clamp(number(area.value("power", json()), light.power), 0.0f, 1e7f);
            }
        }
        const bool exact = place_rigid(object, world, parent_object, false);
        const std::size_t index = result_.objects.size();
        result_.objects.push_back(std::move(object));
        record(index, node_index, exact, parent_object);
        others_.push_back({index, node_index, SIZE_MAX, exact, nullptr, parent_object});
        return index;
    }

    // A texture reference (baseColorTexture, normalTexture, ...): its picture, with its texture transform
    // gathered so the coordinates can carry it. Null for references this importer cannot follow.
    // The texture transform of each set of texture coordinates (TEXCOORD_0 and TEXCOORD_1).
    using UvTransforms = std::array<std::optional<glm::mat3>, 2>;

    // Which set of texture coordinates a texture reference reads: its texCoord, or its texture
    // transform's, which overrides it. -1 for a set beyond the second.
    static int texture_set(const json& info) {
        int set = info.value("texCoord", json(0)).is_number_integer() ? info.value("texCoord", 0) : -1;
        if (const json ext = info.value("extensions", json::object()); ext.is_object() && ext.contains("KHR_texture_transform")) {
            const json& x = ext.at("KHR_texture_transform");
            if (x.is_object() && x.contains("texCoord")) set = x.at("texCoord").is_number_integer() ? x.at("texCoord").get<int>() : -1;
        }
        return set == 0 || set == 1 ? set : -1;
    }

    // A texture reference (see above); `set` receives the set of texture coordinates it reads.
    std::shared_ptr<const Image> map(const json& owner, const char* key, UvTransforms& transforms, bool& mixed, int* set_out = nullptr) {
        if (!owner.is_object() || !owner.contains(key)) return nullptr;
        const json& info = owner.at(key);
        if (!info.is_object()) bad(std::string("'") + key + "' must be an object");
        const int set = texture_set(info);
        if (set < 0) {
            warn_once("skipped textures that use a third or later set of texture coordinates");
            return nullptr;
        }
        std::optional<glm::mat3>& transform = transforms[static_cast<std::size_t>(set)];
        glm::mat3 t(1.0f);
        if (const json ext = info.value("extensions", json::object()); ext.is_object() && ext.contains("KHR_texture_transform")) {
            const json& x = ext.at("KHR_texture_transform");
            if (!x.is_object()) bad("a texture transform must be an object");
            const json offset = x.value("offset", json::array()), scale = x.value("scale", json::array());
            const glm::vec2 o = offset.is_array() && offset.size() == 2 ? glm::vec2(number(offset[0], 0), number(offset[1], 0)) : glm::vec2(0.0f);
            const glm::vec2 k = scale.is_array() && scale.size() == 2 ? glm::vec2(number(scale[0], 1), number(scale[1], 1)) : glm::vec2(1.0f);
            const float r = number(x.value("rotation", json(0.0)), 0.0f);
            // glTF: offset, then rotation, then scale, as 3x3 matrices on (u, v, 1); glm is column-major.
            const glm::mat3 translation(1, 0, 0, 0, 1, 0, o.x, o.y, 1);
            const glm::mat3 rotation(std::cos(r), -std::sin(r), 0, std::sin(r), std::cos(r), 0, 0, 0, 1);
            const glm::mat3 scaling(k.x, 0, 0, 0, k.y, 0, 0, 0, 1);
            t = translation * rotation * scaling;
            for (int c = 0; c < 3; ++c) {
                for (int row = 0; row < 3; ++row) {
                    if (!std::isfinite(t[c][row])) bad("a texture transform is not finite");
                }
            }
        }
        std::shared_ptr<const Image> image = texture_image(index_field(info, "index"));
        if (!image) return nullptr;
        if (set_out != nullptr) *set_out = set;
        if (!transform) {
            transform = t;
        } else if (*transform != t) {
            mixed = true;
        }
        return image;
    }

    float map_number(const json& owner, const char* key, const char* field, float fallback) {
        if (!owner.is_object() || !owner.contains(key) || !owner.at(key).is_object()) return fallback;
        return number(owner.at(key).value(field, json(fallback)), fallback);
    }

    Material material(const json& primitive, UvTransforms& uv_transform) {
        Material m;
        m.base_color = glm::vec3(0.6038f);  // Shapeword's default #cccccc
        if (!primitive.contains("material")) return m;
        const json& mat = element(doc_, "materials", index_field(primitive, "material"));
        const json pbr = mat.value("pbrMetallicRoughness", json::object());
        m.metallic = 1.0f;  // glTF defaults
        m.roughness = 1.0f;
        if (pbr.is_object()) {
            const json color = pbr.value("baseColorFactor", json::array());
            if (color.is_array() && color.size() >= 3) {
                m.base_color = glm::clamp(glm::vec3(number(color[0], 1), number(color[1], 1), number(color[2], 1)), 0.0f, 1.0f);
            } else {
                m.base_color = glm::vec3(1.0f);
            }
            m.metallic = std::clamp(number(pbr.value("metallicFactor", json(1.0)), 1.0f), 0.0f, 1.0f);
            m.roughness = std::clamp(number(pbr.value("roughnessFactor", json(1.0)), 1.0f), 0.0f, 1.0f);
        }
        bool mixed = false;
        int set = 0;
        const auto on_set = [&](std::uint8_t bits) {
            if (set == 1) m.second_uv_maps |= bits;
            set = 0;
        };
        if (pbr.is_object()) {
            if ((m.image = map(pbr, "baseColorTexture", uv_transform, mixed, &set))) {
                m.image_tint = m.base_color;  // the factor multiplies the picture
                m.image_wrap = wrap_of(pbr.at("baseColorTexture"));
            }
            on_set(Material::kImageMap);
            m.roughness_map = map(pbr, "metallicRoughnessTexture", uv_transform, mixed, &set);
            m.metallic_map = m.roughness_map;  // one picture: green roughness, blue metallic
            on_set(Material::kRoughnessMap | Material::kMetallicMap);
        }
        m.normal_map = map(mat, "normalTexture", uv_transform, mixed, &set);
        on_set(Material::kNormalMap);
        m.normal_strength = std::clamp(map_number(mat, "normalTexture", "scale", 1.0f), 0.0f, 10.0f);
        m.occlusion_map = map(mat, "occlusionTexture", uv_transform, mixed, &set);
        on_set(Material::kOcclusionMap);
        m.occlusion_strength = std::clamp(map_number(mat, "occlusionTexture", "strength", 1.0f), 0.0f, 1.0f);
        m.emission_map = map(mat, "emissiveTexture", uv_transform, mixed, &set);
        on_set(Material::kEmissionMap);
        if (mixed) {
            warn_once("textures of one material with different texture transforms all use the first one");
        }
        if (m.image || m.has_maps()) m.image_mapping = ImageMapping::UV;
        // See-through parts: the base color's alpha (factor and picture), cut out or blended.
        if (pbr.is_object()) {
            const json color = pbr.value("baseColorFactor", json::array());
            if (color.is_array() && color.size() >= 4) m.opacity = std::clamp(number(color[3], 1.0f), 0.0f, 1.0f);
        }
        const json alpha_mode = mat.value("alphaMode", json("OPAQUE"));
        if (alpha_mode == "MASK") {
            m.alpha_mode = AlphaMode::Mask;
            m.alpha_cutoff = std::clamp(number(mat.value("alphaCutoff", json(0.5)), 0.5f), 0.0f, 1.0f);
        } else if (alpha_mode == "BLEND") {
            m.alpha_mode = AlphaMode::Blend;
        }
        // Glow and glass, including the Khronos extensions for strength, transmission and IOR.
        if (const json emissive = mat.value("emissiveFactor", json::array()); emissive.is_array() && emissive.size() == 3) {
            m.emission = glm::clamp(glm::vec3(number(emissive[0], 0), number(emissive[1], 0), number(emissive[2], 0)), 0.0f, 1.0f);
        }
        const json extensions = mat.value("extensions", json::object());
        if (extensions.is_object()) {
            // Older files (KHR_materials_pbrSpecularGlossiness): turned into metal and roughness.
            const json spec_gloss = extensions.value("KHR_materials_pbrSpecularGlossiness", json::object());
            if (spec_gloss.is_object() && !spec_gloss.empty()) {
                spec_gloss_material(spec_gloss, m, uv_transform, mixed);
                m.metallic_map = m.roughness_map;
            }
            // Unlit (KHR_materials_unlit): shows its color whatever the light, so it glows with it.
            if (extensions.contains("KHR_materials_unlit")) {
                m.emission = m.base_color;
                m.emission_strength = 1.0f;
                if (m.image) {
                    m.emission_map = m.image;  // the picture still cuts out its see-through parts
                    m.image_tint = glm::vec3(0.0f);
                }
                m.base_color = glm::vec3(0.0f);
                m.metallic = 0.0f;
                m.roughness = 1.0f;
                m.image_mapping = m.image || m.has_maps() ? ImageMapping::UV : m.image_mapping;
                warn_once("unlit materials glow with their color, so they look the same in any light");
            }
            for (const char* lobe : {"KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_specular", "KHR_materials_iridescence",
                                     "KHR_materials_anisotropy", "KHR_materials_dispersion"}) {
                if (extensions.contains(lobe)) warn_once(std::string("materials with ") + lobe + " are imported without that layer");
            }
            const json strength = extensions.value("KHR_materials_emissive_strength", json::object());
            if (strength.is_object() && strength.contains("emissiveStrength")) {
                m.emission_strength = std::clamp(number(strength.at("emissiveStrength"), 1.0f), 0.0f, 1000.0f);
            }
            const json transmission = extensions.value("KHR_materials_transmission", json::object());
            if (transmission.is_object()) m.transmission = std::clamp(number(transmission.value("transmissionFactor", json(0.0)), 0.0f), 0.0f, 1.0f);
            const json ior = extensions.value("KHR_materials_ior", json::object());
            if (ior.is_object()) m.ior = std::clamp(number(ior.value("ior", json(1.5)), 1.5f), 1.0f, 3.0f);
            // Thick glass that colors the light it carries the farther it goes (KHR_materials_volume):
            // attenuationColor is what is left after attenuationDistance. Shapeword's glass tints by its
            // color once per piece, so the color becomes what is left across the typical thickness.
            const json volume = extensions.value("KHR_materials_volume", json::object());
            if (volume.is_object() && m.transmission > 0.0f) {
                const float thickness = std::clamp(number(volume.value("thicknessFactor", json(0.0)), 0.0f), 0.0f, 1e3f);
                const float distance = number(volume.value("attenuationDistance", json()), 0.0f);
                const json color = volume.value("attenuationColor", json::array());
                if (thickness > 0.0f && distance > 0.0f && std::isfinite(distance) && color.is_array() && color.size() == 3) {
                    const glm::vec3 left = glm::clamp(glm::vec3(number(color[0], 1), number(color[1], 1), number(color[2], 1)), 0.0f, 1.0f);
                    m.base_color *= glm::pow(left, glm::vec3(std::min(thickness / distance, 50.0f)));
                }
            }
        }
        // A Shapeword volume, written as a see-through stand-in: the volume again.
        if (const json extras = mat.value("extras", json::object()); extras.is_object() && extras.contains("shapeword_volume")) {
            const json v = extras.at("shapeword_volume");
            if (v.is_object()) {
                m.volume_density = std::clamp(number(v.value("density", json(0.0)), 0.0f), 0.0f, 1000.0f);
                m.volume_anisotropy = std::clamp(number(v.value("anisotropy", json(0.0)), 0.0f), -0.95f, 0.95f);
                m.volume_noise = std::clamp(number(v.value("noise", json(0.0)), 0.0f), 0.0f, 1.0f);
                m.volume_noise_size = std::clamp(number(v.value("noise_size", json(1.0)), 1.0f), 0.01f, 1000.0f);
                if (m.volume_only()) {
                    m.alpha_mode = AlphaMode::Opaque;
                    m.opacity = 1.0f;
                }
            }
        }
        return m;
    }

    // A specular-glossiness material as metal and roughness, the way Khronos' converter does it:
    // where the specular color is well above a dielectric's 4% the surface is a metal of that
    // color, elsewhere the diffuse color is the base color; roughness is 1 - glossiness. With
    // pictures the conversion is made per pixel, into a base color picture and a packed
    // roughness (green) / metallic (blue) picture.
    void spec_gloss_material(const json& sg, Material& m, UvTransforms& uv_transform, bool& mixed) {
        const auto factor = [&](const char* key, int size, float fallback) {
            std::vector<float> f(static_cast<std::size_t>(size), fallback);
            const json a = sg.value(key, json::array());
            if (a.is_array() && static_cast<int>(a.size()) >= size) {
                for (int i = 0; i < size; ++i) f[static_cast<std::size_t>(i)] = std::clamp(number(a[static_cast<std::size_t>(i)], fallback), 0.0f, 1.0f);
            }
            return f;
        };
        const std::vector<float> diffuse = factor("diffuseFactor", 4, 1.0f), specular = factor("specularFactor", 3, 1.0f);
        const float gloss = std::clamp(number(sg.value("glossinessFactor", json(1.0)), 1.0f), 0.0f, 1.0f);
        struct Converted {
            glm::vec3 base;
            float metallic, roughness;
        };
        const auto convert = [](glm::vec3 d, glm::vec3 s, float g) {
            constexpr float kDielectric = 0.04f;
            const auto brightness = [](const glm::vec3& c) { return std::sqrt(0.299f * c.r * c.r + 0.587f * c.g * c.g + 0.114f * c.b * c.b); };
            const float max_specular = std::max({s.r, s.g, s.b});
            const float pd = brightness(d), ps = brightness(s), rest = 1.0f - max_specular;
            float metallic = 0.0f;
            if (ps >= kDielectric) {
                const float a = kDielectric, b = pd * rest / (1.0f - kDielectric) + ps - 2.0f * kDielectric, c = kDielectric - ps;
                const float disc = std::max(b * b - 4.0f * a * c, 0.0f);
                metallic = std::clamp((-b + std::sqrt(disc)) / (2.0f * a), 0.0f, 1.0f);
            }
            const glm::vec3 from_diffuse = d * (rest / (1.0f - kDielectric) / std::max(1.0f - metallic, 1e-4f));
            const glm::vec3 from_specular = (s - glm::vec3(kDielectric * (1.0f - metallic))) / std::max(metallic, 1e-4f);
            const glm::vec3 base = glm::clamp(glm::mix(from_diffuse, from_specular, metallic * metallic), 0.0f, 1.0f);
            return Converted{base, metallic, std::clamp(1.0f - g, 0.0f, 1.0f)};
        };
        m.opacity = diffuse[3];
        int diffuse_set = 0, sg_set = 0;
        std::shared_ptr<const Image> diffuse_map = map(sg, "diffuseTexture", uv_transform, mixed, &diffuse_set);
        std::shared_ptr<const Image> sg_map = map(sg, "specularGlossinessTexture", uv_transform, mixed, &sg_set);
        // The two pictures are joined pixel by pixel, so they share one layout.
        if (diffuse_set == 1 || sg_set == 1) m.second_uv_maps |= Material::kImageMap | Material::kRoughnessMap | Material::kMetallicMap;
        const glm::vec3 kd(diffuse[0], diffuse[1], diffuse[2]), ks(specular[0], specular[1], specular[2]);
        if (!diffuse_map && !sg_map) {
            const Converted c = convert(kd, ks, gloss);
            m.base_color = c.base;
            m.metallic = c.metallic;
            m.roughness = c.roughness;
            return;
        }
        const Image& size_of = sg_map ? *sg_map : *diffuse_map;
        const int w = size_of.width, h = size_of.height;
        auto base = std::make_shared<Image>();
        auto packed = std::make_shared<Image>();
        base->width = packed->width = w;
        base->height = packed->height = h;
        base->rgba.resize(static_cast<std::size_t>(w) * h * 4);
        packed->rgba.resize(static_cast<std::size_t>(w) * h * 4);
        base->source = (diffuse_map ? diffuse_map->source : sg_map->source) + " (as base color)";
        packed->source = (sg_map ? sg_map->source : diffuse_map->source) + " (as roughness and metallic)";
        const auto texel = [](const Image& image, int x, int y, int w0, int h0) {
            const int sx = std::min(image.width - 1, x * image.width / std::max(w0, 1)), sy = std::min(image.height - 1, y * image.height / std::max(h0, 1));
            return &image.rgba[(static_cast<std::size_t>(sy) * image.width + sx) * 4];
        };
        // The sRGB curve both ways, as tables: pictures have millions of pixels.
        static const auto tables = [] {
            std::pair<std::array<float, 256>, std::array<std::uint8_t, 4097>> t;
            for (int v = 0; v < 256; ++v) {
                const float c = v / 255.0f;
                t.first[static_cast<std::size_t>(v)] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
            }
            for (int i = 0; i <= 4096; ++i) {
                const float c = i / 4096.0f;
                const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
                t.second[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(s * 255.0f));
            }
            return t;
        }();
        const auto linear = [](std::uint8_t v) { return tables.first[v]; };
        const auto encode = [](float c) { return tables.second[static_cast<std::size_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 4096.0f))]; };
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                glm::vec3 d = kd, s = ks;
                float g = gloss, alpha = 1.0f;
                if (diffuse_map) {
                    const std::uint8_t* p = texel(*diffuse_map, x, y, w, h);
                    d *= glm::vec3(linear(p[0]), linear(p[1]), linear(p[2]));
                    alpha = p[3] / 255.0f;
                }
                if (sg_map) {
                    const std::uint8_t* p = texel(*sg_map, x, y, w, h);
                    s *= glm::vec3(linear(p[0]), linear(p[1]), linear(p[2]));
                    g *= p[3] / 255.0f;
                }
                const Converted c = convert(d, s, g);
                std::uint8_t* b = &base->rgba[(static_cast<std::size_t>(y) * w + x) * 4];
                b[0] = encode(c.base.r);
                b[1] = encode(c.base.g);
                b[2] = encode(c.base.b);
                b[3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0f));
                std::uint8_t* q = &packed->rgba[(static_cast<std::size_t>(y) * w + x) * 4];
                q[0] = 0;
                q[1] = static_cast<std::uint8_t>(std::lround(c.roughness * 255.0f));
                q[2] = static_cast<std::uint8_t>(std::lround(c.metallic * 255.0f));
                q[3] = 255;
            }
        }
        m.image = base;
        m.image_tint = glm::vec3(1.0f);
        m.image_wrap = wrap_of(sg.contains("diffuseTexture") ? sg.at("diffuseTexture") : sg.at("specularGlossinessTexture"));
        m.base_color = glm::vec3(1.0f);
        m.roughness_map = packed;
        m.metallic = 1.0f;
        m.roughness = 1.0f;
        m.image_mapping = ImageMapping::UV;
    }

    // Decodes a texture's image once, however many materials use it. Returns null (with a warning)
    // for images that cannot be used; a broken picture does not stop the import.
    // The wrap mode of a texture reference's sampler (its S direction; Shapeword has one for both).
    ImageWrap wrap_of(const json& info) {
        if (!info.is_object() || !info.contains("index")) return ImageWrap::Repeat;
        const json& texture = element(doc_, "textures", index_field(info, "index"));
        if (!texture.contains("sampler")) return ImageWrap::Repeat;
        const json& sampler = element(doc_, "samplers", index_field(texture, "sampler"));
        const int s = static_cast<int>(size_field(sampler, "wrapS", 10497)), t = static_cast<int>(size_field(sampler, "wrapT", 10497));
        if (s != t) warn_once("textures that wrap differently across and down were given one wrap mode");
        return s == 33071 ? ImageWrap::Clamp : s == 33648 ? ImageWrap::Mirror : ImageWrap::Repeat;
    }

    std::shared_ptr<const Image> texture_image(std::size_t texture_index) {
        const json& texture = element(doc_, "textures", texture_index);
        if (!texture.contains("source")) {
            warn_once("skipped textures in formats other than PNG and JPEG");
            return nullptr;
        }
        const std::size_t index = index_field(texture, "source");
        if (auto it = images_.find(index); it != images_.end()) return it->second;
        const json& image = element(doc_, "images", index);
        std::shared_ptr<const Image> decoded;
        std::string label = image.value("name", "");
        try {
            Bytes bytes;
            if (image.contains("bufferView")) {
                const View v = view(index_field(image, "bufferView"));
                bytes.assign(v.data, v.data + v.length);
            } else {
                const std::string uri = image.value("uri", "");
                if (uri.rfind("data:", 0) == 0) {
                    const std::size_t comma = uri.find(',');
                    if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos) {
                        bad("only base64 data URIs are supported");
                    }
                    bytes = decode_base64(uri, comma + 1);
                } else {
                    if (!load_buffer_) bad("it refers to an external image '" + uri + "'");
                    if (label.empty()) label = uri;
                    bytes = load_buffer_(uri);
                }
            }
            if (label.empty()) label = "texture " + std::to_string(index);
            decoded = decode_image(std::move(bytes), label);
        } catch (const std::invalid_argument& e) {
            warn_once(std::string("skipped a texture: ") + e.what());
        }
        images_.emplace(index, decoded);
        return decoded;
    }

    void warn_once(const std::string& text) {
        for (const std::string& w : result_.warnings) {
            if (w == text) return;
        }
        result_.warnings.push_back(text);
    }

    struct Primitive {
        std::shared_ptr<const Mesh> mesh;
        Material material;
        std::shared_ptr<const SkinWeights> weights;  // JOINTS_n / WEIGHTS_n, if the primitive has them
        std::size_t max_joint = 0;                   // the highest joint index with any weight
        std::shared_ptr<const ShapeKeys> shapes;     // its morph targets, if any
    };

    // A primitive compressed with KHR_draco_mesh_compression: its triangles and attributes decoded and
    // kept for the accessors that name them (which have no data of their own). A file that also
    // carries the data uncompressed is read from that instead.
    void decode_draco(const json& primitive, const json& attributes) {
        const json extensions = primitive.value("extensions", json::object());
        if (!extensions.is_object() || !extensions.contains("KHR_draco_mesh_compression")) return;
        if (element(doc_, "accessors", index_field(attributes, "POSITION")).contains("bufferView")) return;
        const json& draco_info = extensions.at("KHR_draco_mesh_compression");
        if (!draco_info.is_object() || !draco_info.contains("attributes") || !draco_info.at("attributes").is_object()) {
            bad("a Draco-compressed primitive needs a bufferView and attributes");
        }
        if (!primitive.contains("indices")) bad("a Draco-compressed primitive needs indices");
        const View v = view(index_field(draco_info, "bufferView"));
        if (v.length > std::numeric_limits<std::uint32_t>::max() / 2) bad("a Draco-compressed primitive is too large");
        draco::DecoderBuffer buffer;
        buffer.Init(reinterpret_cast<const char*>(v.data), static_cast<std::size_t>(v.length));
        draco::Decoder decoder;
        auto decoded = decoder.DecodeMeshFromBuffer(&buffer);
        if (!decoded.ok() || decoded.value() == nullptr) {
            bad("a Draco-compressed primitive could not be decoded: its data is damaged or uses a newer encoding");
        }
        const std::unique_ptr<draco::Mesh> mesh = std::move(decoded).value();
        const std::uint64_t points = mesh->num_points(), faces = mesh->num_faces();
        if (points > max_vertices_ || faces > 2 * static_cast<std::uint64_t>(max_vertices_) + 16) bad("a Draco-compressed primitive is too large");
        DracoValues indices;
        indices.components = 1;
        indices.values.reserve(static_cast<std::size_t>(faces * 3));
        for (draco::FaceIndex f(0); f < mesh->num_faces(); ++f) {
            for (int k = 0; k < 3; ++k) indices.values.push_back(static_cast<double>(mesh->face(f)[k].value()));
        }
        draco_accessors_[index_field(primitive, "indices")] = std::move(indices);
        for (const auto& [name, id] : draco_info.at("attributes").items()) {
            if (!attributes.contains(name)) continue;  // compressed but not used by the primitive
            if (!id.is_number_unsigned()) bad("Draco attribute ids must be whole numbers");
            const draco::PointAttribute* attribute = mesh->GetAttributeByUniqueId(id.get<std::uint32_t>());
            if (attribute == nullptr) bad("a Draco-compressed primitive has no attribute " + id.dump() + " for " + name);
            const int components = attribute->num_components();
            if (components < 1 || components > 4) bad("a Draco attribute has " + std::to_string(components) + " components");
            DracoValues values;
            values.components = components;
            values.values.reserve(static_cast<std::size_t>(points) * static_cast<std::size_t>(components));
            float one[4] = {0, 0, 0, 0};
            for (draco::PointIndex p(0); p < mesh->num_points(); ++p) {
                if (!attribute->ConvertValue<float>(attribute->mapped_index(p), static_cast<std::int8_t>(components), one)) {
                    bad("a Draco attribute's values could not be read");
                }
                for (int c = 0; c < components; ++c) values.values.push_back(static_cast<double>(one[c]));
            }
            draco_accessors_[index_field(attributes, name.c_str())] = std::move(values);
        }
    }

    // The triangle lists of a glTF mesh, read once however many nodes use it: copies share them.
    const std::vector<Primitive>& primitives(std::size_t mesh_index) {
        const auto cached = primitives_.find(mesh_index);
        if (cached != primitives_.end()) return cached->second;
        std::vector<Primitive> list;
        const json& mesh = element(doc_, "meshes", mesh_index);
        for (const json& primitive : mesh.value("primitives", json::array())) {
            const int mode = static_cast<int>(size_field(primitive, "mode", 4));
            if (mode != 4) {
                warn_once("skipped primitives that are not triangle lists (points, lines or strips)");
                continue;
            }
            const json attributes = primitive.value("attributes", json::object());
            if (!attributes.is_object() || !attributes.contains("POSITION")) bad("a primitive has no POSITION attribute");
            decode_draco(primitive, attributes);
            Mesh out;
            // Floats, or whole or normalized integers (KHR_mesh_quantization; the node's scale sizes them).
            const std::vector<float> p = read_accessor<float>(index_field(attributes, "POSITION"), 3, {5126, 5120, 5121, 5122, 5123});
            const std::size_t vertices = p.size() / 3;
            total_vertices_ += vertices;
            if (total_vertices_ > max_vertices_) {
                throw std::invalid_argument("the file has more than " + std::to_string(max_vertices_) + " vertices");
            }
            for (std::size_t i = 0; i < vertices; ++i) {
                const glm::vec3 v(p[3 * i], p[3 * i + 1], p[3 * i + 2]);
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) bad("a position is not a finite number");
                out.positions.push_back(v);
            }
            if (primitive.contains("indices")) {
                out.indices = read_accessor<std::uint32_t>(index_field(primitive, "indices"), 1, {5121, 5123, 5125});
            } else {
                for (std::size_t i = 0; i < vertices; ++i) out.indices.push_back(static_cast<std::uint32_t>(i));
            }
            if (out.indices.size() % 3 != 0) bad("a triangle list's index count is not a multiple of 3");
            for (std::uint32_t i : out.indices) {
                if (i >= vertices) bad("an index points past the end of the vertex list");
            }
            if (out.indices.empty()) continue;

            bool have_normals = false;
            if (attributes.contains("NORMAL")) {
                try {
                    const std::vector<float> n = read_accessor<float>(index_field(attributes, "NORMAL"), 3, {5126, 5120, 5122});
                    if (n.size() == p.size()) {
                        for (std::size_t i = 0; i < vertices; ++i) {
                            glm::vec3 v(n[3 * i], n[3 * i + 1], n[3 * i + 2]);
                            out.normals.push_back(glm::length(v) > 0.0f && std::isfinite(v.x) ? glm::normalize(v) : glm::vec3(0, 0, 1));
                        }
                        have_normals = true;
                    }
                } catch (const std::invalid_argument&) {
                    out.normals.clear();
                }
            }
            if (attributes.contains("TEXCOORD_0")) {
                try {
                    const std::vector<float> t = read_accessor<float>(index_field(attributes, "TEXCOORD_0"), 2, {5126, 5120, 5121, 5122, 5123});
                    if (t.size() == vertices * 2) {
                        for (std::size_t i = 0; i < vertices; ++i) {
                            const glm::vec2 uv(t[2 * i], t[2 * i + 1]);
                            out.uvs.push_back(std::isfinite(uv.x) && std::isfinite(uv.y) ? uv : glm::vec2(0.0f));
                        }
                    }
                } catch (const std::invalid_argument&) {
                    out.uvs.clear();
                }
            }
            if (attributes.contains("TEXCOORD_1") && !out.uvs.empty()) {
                try {
                    const std::vector<float> t = read_accessor<float>(index_field(attributes, "TEXCOORD_1"), 2, {5126, 5120, 5121, 5122, 5123});
                    if (t.size() == vertices * 2) {
                        for (std::size_t i = 0; i < vertices; ++i) {
                            const glm::vec2 uv(t[2 * i], t[2 * i + 1]);
                            out.uvs2.push_back(std::isfinite(uv.x) && std::isfinite(uv.y) ? uv : glm::vec2(0.0f));
                        }
                    }
                } catch (const std::invalid_argument&) {
                    out.uvs2.clear();
                }
            }
            const bool skinnable = attributes.contains("JOINTS_0") && attributes.contains("WEIGHTS_0");
            const bool morphs = primitive.contains("targets");  // its vertices must stay as they are
            if (!have_normals && (!out.uvs.empty() || skinnable || morphs)) {
                // Smooth normals from the faces around each vertex, keeping the vertices (and uvs) as they are.
                out.normals.assign(vertices, glm::vec3(0.0f));
                for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3) {
                    const glm::vec3 &a = out.positions[out.indices[i]], &b = out.positions[out.indices[i + 1]],
                                    &c = out.positions[out.indices[i + 2]];
                    const glm::vec3 face = glm::cross(b - a, c - a);
                    for (int k = 0; k < 3; ++k) out.normals[out.indices[i + static_cast<std::size_t>(k)]] += face;
                }
                for (glm::vec3& n : out.normals) n = glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0, 0, 1);
            } else if (!have_normals) {
                out.normals.assign(vertices, glm::vec3(0, 0, 1));
                out = ops::with_auto_smooth_normals(ops::weld(out));
            }

            Primitive item;
            UvTransforms uv_transform;
            item.material = material(primitive, uv_transform);
            if (item.material.second_uv_maps != 0 && out.uvs2.empty()) {
                warn_once("textures that use a second set of texture coordinates the mesh does not have use the first");
                item.material.second_uv_maps = 0;
                if (!uv_transform[0]) uv_transform[0] = uv_transform[1];
            }
            if ((item.material.image || item.material.has_maps()) && out.uvs.empty()) {
                warn_once("skipped textures on meshes without texture coordinates");
                Material& m = item.material;
                m.image.reset();
                m.normal_map.reset();
                m.roughness_map.reset();
                m.metallic_map.reset();
                m.occlusion_map.reset();
                m.emission_map.reset();
            }
            if (uv_transform[0] && *uv_transform[0] != glm::mat3(1.0f)) {
                for (glm::vec2& uv : out.uvs) uv = glm::vec2(*uv_transform[0] * glm::vec3(uv, 1.0f));
            }
            if (uv_transform[1] && *uv_transform[1] != glm::mat3(1.0f)) {
                for (glm::vec2& uv : out.uvs2) uv = glm::vec2(*uv_transform[1] * glm::vec3(uv, 1.0f));
            }
            if (attributes.contains("COLOR_0")) vertex_colors(attributes, out, item.material, skinnable || morphs);
            item.mesh = std::make_shared<const Mesh>(std::move(out));
            if (skinnable) read_weights(attributes, item);
            if (morphs) read_targets(mesh, primitive, item);
            list.push_back(std::move(item));
        }
        return primitives_.emplace(mesh_index, std::move(list)).first->second;
    }

    // Returns the first object made, the one that the node's children hang from (SIZE_MAX for a skinned
    // mesh, which stays in the world).
    std::size_t add_mesh(std::size_t mesh_index, const glm::mat4& world, const std::string& name, std::size_t node, std::size_t skin,
                         std::size_t parent_object) {
        if (skin != SIZE_MAX) parent_object = SIZE_MAX;
        const glm::mat4 relative = glm::inverse(object_world(parent_object)) * world;
        std::size_t first = SIZE_MAX;
        for (const Primitive& primitive : primitives(mesh_index)) {
            ImportedObject object;
            object.name = name;
            object.material = primitive.material;
            object.parent = parent_object;
            // A skinned mesh is placed by its joints alone (glTF ignores its node's transform), but it
            // keeps the node's place as its own: binding takes it into account.
            bool shared = place(object, primitive.mesh, relative);
            if (!shared && skin != SIZE_MAX) shared = place(object, primitive.mesh, to_z_up_);  // weights need the file's vertices
            if (primitive.shapes) {
                object.shapes = shared ? primitive.shapes : reshaped(*primitive.shapes, *primitive.mesh, glm::mat3(relative));
                object.shape_values = rest_weights(element(doc_, "nodes", node), element(doc_, "meshes", mesh_index), primitive.shapes->keys.size());
            }
            if (!shared) {
                total_vertices_ += primitive.mesh->positions.size();  // a reshaped copy of its own
                if (total_vertices_ > max_vertices_) {
                    throw std::invalid_argument("the file has more than " + std::to_string(max_vertices_) + " vertices");
                }
            }
            const std::size_t index = result_.objects.size();
            meshes_.push_back({index, node, skin, shared, &primitive, parent_object});
            result_.objects.push_back(std::move(object));
            record(index, node, shared, parent_object);
            if (first == SIZE_MAX) first = index;
        }
        return skin != SIZE_MAX ? SIZE_MAX : first;
    }

    // Vertex colors (COLOR_0), which low-poly and scanned models carry instead of a texture. Shapeword
    // meshes have no colors of their own, so each face's color goes into a small palette picture laid
    // on with texture coordinates: a face whose corners differ gets their average. A mesh with a
    // texture already, or whose vertices must stay as they are (skins, shape keys), gets one color.
    void vertex_colors(const json& attributes, Mesh& mesh, Material& material, bool fixed_vertices) {
        std::vector<float> values;
        int width = 4;
        try {
            values = read_accessor<float>(index_field(attributes, "COLOR_0"), 4, {5126, 5121, 5123});
        } catch (const std::invalid_argument&) {
            width = 3;
            values = read_accessor<float>(index_field(attributes, "COLOR_0"), 3, {5126, 5121, 5123});
        }
        const std::size_t vertices = mesh.positions.size();
        if (values.size() != vertices * static_cast<std::size_t>(width)) bad("COLOR_0 has a different count than POSITION");
        const auto color = [&](std::uint32_t v) {
            const float* c = &values[static_cast<std::size_t>(v) * static_cast<std::size_t>(width)];
            const glm::vec3 rgb(c[0], c[1], c[2]);
            return std::isfinite(rgb.x) && std::isfinite(rgb.y) && std::isfinite(rgb.z) ? glm::clamp(rgb, 0.0f, 1.0f) : glm::vec3(1.0f);
        };
        const auto srgb8 = [](float linear) {
            const float c = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            return static_cast<std::uint32_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
        };
        const std::size_t triangles = mesh.indices.size() / 3;
        std::vector<glm::vec3> face(triangles);
        bool blended = false;
        glm::vec3 sum(0.0f);
        for (std::size_t t = 0; t < triangles; ++t) {
            const glm::vec3 a = color(mesh.indices[3 * t]), b = color(mesh.indices[3 * t + 1]), c = color(mesh.indices[3 * t + 2]);
            face[t] = (a + b + c) / 3.0f;
            sum += face[t];
            blended = blended || glm::length(a - b) > 0.01f || glm::length(b - c) > 0.01f;
        }
        if (blended) warn_once("vertex colors that blend across a face were given one color per face");
        if (material.image || material.has_maps() || fixed_vertices || triangles == 0) {
            if (triangles > 0) material.base_color *= sum / static_cast<float>(triangles);
            if (triangles > 0 && !material.image) warn_once("vertex colors of skinned or shape-keyed meshes were averaged into one color");
            return;
        }
        // The palette: each color a 4x4 block, read at its middle so no neighbor bleeds in.
        std::map<std::uint32_t, std::uint32_t> palette;
        std::vector<std::uint32_t> face_entry(triangles);
        for (std::size_t t = 0; t < triangles; ++t) {
            const std::uint32_t key = srgb8(face[t].r) << 16 | srgb8(face[t].g) << 8 | srgb8(face[t].b);
            face_entry[t] = palette.emplace(key, static_cast<std::uint32_t>(palette.size())).first->second;
        }
        if (palette.size() > 16384) {
            warn_once("vertex colors with more than 16384 different colors were averaged into one color");
            material.base_color *= sum / static_cast<float>(triangles);
            return;
        }
        const int cells = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(palette.size()))));
        auto picture = std::make_shared<Image>();
        picture->width = picture->height = cells * 4;
        picture->mime_type = "image/png";
        picture->source = "vertex colors";
        picture->rgba.assign(static_cast<std::size_t>(picture->width) * static_cast<std::size_t>(picture->height) * 4, 255);
        for (const auto& [key, entry] : palette) {
            const int cx = static_cast<int>(entry) % cells, cy = static_cast<int>(entry) / cells;
            for (int y = 0; y < 4; ++y) {
                for (int x = 0; x < 4; ++x) {
                    std::uint8_t* px = &picture->rgba[(static_cast<std::size_t>(cy * 4 + y) * static_cast<std::size_t>(picture->width) +
                                                       static_cast<std::size_t>(cx * 4 + x)) * 4];
                    px[0] = static_cast<std::uint8_t>(key >> 16);
                    px[1] = static_cast<std::uint8_t>(key >> 8);
                    px[2] = static_cast<std::uint8_t>(key);
                }
            }
        }
        // A vertex shared by faces of different colors is split, one copy per color.
        Mesh out;
        std::map<std::uint64_t, std::uint32_t> copies;
        const float size = static_cast<float>(picture->width);
        for (std::size_t t = 0; t < triangles; ++t) {
            const std::uint32_t entry = face_entry[t];
            const glm::vec2 uv((static_cast<float>(entry % static_cast<std::uint32_t>(cells)) * 4.0f + 2.0f) / size,
                               (static_cast<float>(entry / static_cast<std::uint32_t>(cells)) * 4.0f + 2.0f) / size);
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t v = mesh.indices[3 * t + static_cast<std::size_t>(k)];
                const auto [it, added] = copies.emplace(std::uint64_t{v} << 32 | entry, static_cast<std::uint32_t>(out.positions.size()));
                if (added) {
                    out.positions.push_back(mesh.positions[v]);
                    out.normals.push_back(mesh.normals[v]);
                    out.uvs.push_back(uv);
                }
                out.indices.push_back(it->second);
            }
        }
        total_vertices_ += out.positions.size() - vertices;
        if (total_vertices_ > max_vertices_) throw std::invalid_argument("the file has more than " + std::to_string(max_vertices_) + " vertices");
        mesh = std::move(out);
        material.image_tint = material.base_color;
        material.image = std::move(picture);
        material.image_mapping = ImageMapping::UV;
    }

    // A primitive's morph targets as shape keys, named after the mesh's extras.targetNames (the
    // common convention; Blender writes it) or numbered.
    void read_targets(const json& mesh, const json& primitive, Primitive& item) {
        const json& targets = primitive.at("targets");
        if (!targets.is_array() || targets.size() > kMaxTargets) bad("a primitive's morph targets must be a list of at most 1000");
        const std::size_t vertices = item.mesh->positions.size();
        const json names = mesh.contains("extras") && mesh.at("extras").is_object() ? mesh.at("extras").value("targetNames", json()) : json();
        auto keys = std::make_shared<ShapeKeys>();
        keys->vertices = vertices;
        for (std::size_t t = 0; t < targets.size(); ++t) {
            const json& target = targets[t];
            if (!target.is_object()) bad("a morph target is not an object");
            target_vertices_ += vertices;
            if (target_vertices_ > kMaxTargetVertices) throw std::invalid_argument("the file's morph targets move more than 16 million vertices in all");
            ShapeKey key;
            std::string name = names.is_array() && t < names.size() && names[t].is_string() ? names[t].get<std::string>() : std::string();
            if (name.empty() || name.size() > 200) name = "Key " + std::to_string(t + 1);
            key.name = name;
            for (int n = 1; keys->index_of(key.name) < keys->keys.size(); ++n) key.name = name + "." + std::to_string(n);
            const auto read = [&](const char* attribute, std::vector<glm::vec3>& to) {
                if (!target.contains(attribute)) return;
                const std::vector<float> d = read_accessor<float>(index_field(target, attribute), 3, {5126, 5120, 5122});
                if (d.size() != vertices * 3) bad(std::string("a morph target's ") + attribute + " does not have one value per vertex");
                to.resize(vertices);
                for (std::size_t v = 0; v < vertices; ++v) {
                    to[v] = {d[3 * v], d[3 * v + 1], d[3 * v + 2]};
                    if (!std::isfinite(to[v].x) || !std::isfinite(to[v].y) || !std::isfinite(to[v].z)) bad("a morph target has an invalid offset");
                }
            };
            read("POSITION", key.offsets);
            read("NORMAL", key.normal_offsets);
            if (key.offsets.empty()) key.offsets.assign(vertices, glm::vec3(0.0f));  // only normals (or tangents) change
            keys->keys.push_back(std::move(key));
        }
        if (!keys->keys.empty()) item.shapes = std::move(keys);
    }

    // The weights a mesh rests with: the node's, else the mesh's, else 0.
    static std::vector<float> rest_weights(const json& node, const json& mesh, std::size_t count) {
        for (const json* from : {&node, &mesh}) {
            const json w = from->value("weights", json());
            if (!w.is_array() || w.size() != count) continue;
            std::vector<float> out;
            for (const json& v : w) out.push_back(v.is_number() && std::isfinite(v.get<float>()) ? std::clamp(v.get<float>(), -10.0f, 10.0f) : 0.0f);
            return out;
        }
        return std::vector<float>(count, 0.0f);
    }

    // The joints and weights of a primitive: up to two sets of four, of which the four strongest
    // are kept, adding up to 1.
    void read_weights(const json& attributes, Primitive& item) {
        const std::size_t vertices = item.mesh->positions.size();
        std::vector<std::vector<std::uint32_t>> joint_sets;
        std::vector<std::vector<float>> weight_sets;
        for (int set = 0; set < 2; ++set) {
            const std::string j = "JOINTS_" + std::to_string(set), w = "WEIGHTS_" + std::to_string(set);
            if (!attributes.contains(j) || !attributes.contains(w)) break;
            joint_sets.push_back(read_accessor<std::uint32_t>(index_field(attributes, j.c_str()), 4, {5121, 5123}));
            weight_sets.push_back(read_accessor<float>(index_field(attributes, w.c_str()), 4, {5126, 5121, 5123}));
            if (joint_sets.back().size() != vertices * 4 || weight_sets.back().size() != vertices * 4) {
                bad("a primitive's joints or weights do not match its vertex count");
            }
        }
        if (attributes.contains("JOINTS_2")) warn_once("kept the strongest bones of vertices that more than eight bones move");
        SkinWeights out;
        out.joints.resize(vertices);
        out.weights.resize(vertices);
        bool unweighted = false;
        for (std::size_t v = 0; v < vertices; ++v) {
            std::array<std::pair<float, std::uint32_t>, 8> all{};
            std::size_t n = 0;
            for (std::size_t set = 0; set < joint_sets.size(); ++set) {
                for (std::size_t k = 0; k < 4; ++k) {
                    float weight = weight_sets[set][4 * v + k];
                    if (!std::isfinite(weight) || weight < 0.0f) weight = 0.0f;
                    all[n++] = {weight, joint_sets[set][4 * v + k]};
                }
            }
            std::partial_sort(all.begin(), all.begin() + 4, all.begin() + static_cast<std::ptrdiff_t>(n),
                              [](const auto& a, const auto& b) { return a.first > b.first; });
            float total = 0.0f;
            for (std::size_t k = 0; k < 4; ++k) total += all[k].first;
            if (!(total > 0.0f)) {
                unweighted = true;
                all[0].first = 1.0f;
                total = 1.0f;
            }
            for (std::size_t k = 0; k < 4; ++k) {
                const float weight = all[k].first / total;
                const std::uint32_t joint = weight > 0.0f ? all[k].second : 0;
                if (joint >= kMaxSkinBones) {
                    bad("a vertex is moved by joint " + std::to_string(joint) + "; a skin has at most " + std::to_string(kMaxSkinBones));
                }
                item.max_joint = std::max<std::size_t>(item.max_joint, joint);
                out.joints[v][k] = static_cast<std::uint16_t>(joint);
                out.weights[v][static_cast<glm::length_t>(k)] = weight;
            }
        }
        if (unweighted) warn_once("some vertices had no weights; they follow their skin's first bone");
        out.base = item.mesh;
        item.weights = std::make_shared<const SkinWeights>(std::move(out));
    }

    // ---- Animation ------------------------------------------------------------------------------

    struct Channel {
        enum Kind { Linear, Step, Cubic } kind = Linear;
        int width = 3;  // 3: translation or scale, 4: rotation (x, y, z, w)
        std::vector<float> times;
        std::vector<float> values;  // per key: the value, or for Cubic in-tangent, value, out-tangent

        glm::vec4 get(std::size_t key, int part) const {
            const std::size_t at = (key * (kind == Cubic ? 3u : 1u) + static_cast<std::size_t>(part)) * static_cast<std::size_t>(width);
            glm::vec4 v(0.0f);
            for (int c = 0; c < width; ++c) v[c] = values[at + static_cast<std::size_t>(c)];
            return v;
        }

        glm::vec4 at(float time) const {
            const int part = kind == Cubic ? 1 : 0;
            if (time <= times.front()) return get(0, part);
            if (time >= times.back()) return get(times.size() - 1, part);
            const std::size_t k = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), time) - times.begin()) - 1;
            const float dt = times[k + 1] - times[k];
            const float u = dt > 0.0f ? (time - times[k]) / dt : 0.0f;
            if (kind == Step) return get(k, 0);
            if (kind == Cubic) {
                const float u2 = u * u, u3 = u2 * u;
                const glm::vec4 v = (2 * u3 - 3 * u2 + 1) * get(k, 1) + (u3 - 2 * u2 + u) * dt * get(k, 2) +
                                    (-2 * u3 + 3 * u2) * get(k + 1, 1) + (u3 - u2) * dt * get(k + 1, 0);
                return width == 4 && glm::length(v) > 0.0f ? glm::normalize(v) : v;
            }
            const glm::vec4 a = get(k, 0), b = get(k + 1, 0);
            if (width != 4) return glm::mix(a, b, u);
            const glm::quat qa(a.w, a.x, a.y, a.z), qb(b.w, b.x, b.y, b.z);
            const glm::quat q = glm::slerp(qa, glm::dot(qa, qb) < 0.0f ? -qb : qb, u);
            return {q.x, q.y, q.z, q.w};
        }
    };

    // Morph target weights: `width` (the targets) per key.
    struct WeightChannel {
        Channel::Kind kind = Channel::Linear;
        std::size_t width = 0;
        std::vector<float> times;
        std::vector<float> values;  // per key: the weights, or for Cubic in-tangents, weights, out-tangents

        float get(std::size_t key, int part, std::size_t target) const {
            return values[(key * (kind == Channel::Cubic ? 3u : 1u) + static_cast<std::size_t>(part)) * width + target];
        }
        float at(float time, std::size_t target) const {
            const int part = kind == Channel::Cubic ? 1 : 0;
            if (time <= times.front()) return get(0, part, target);
            if (time >= times.back()) return get(times.size() - 1, part, target);
            const std::size_t k = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), time) - times.begin()) - 1;
            const float dt = times[k + 1] - times[k];
            const float u = dt > 0.0f ? (time - times[k]) / dt : 0.0f;
            if (kind == Channel::Step) return get(k, 0, target);
            if (kind == Channel::Cubic) {
                const float u2 = u * u, u3 = u2 * u;
                return (2 * u3 - 3 * u2 + 1) * get(k, 1, target) + (u3 - 2 * u2 + u) * dt * get(k, 2, target) +
                       (-2 * u3 + 3 * u2) * get(k + 1, 1, target) + (u3 - u2) * dt * get(k + 1, 0, target);
            }
            return get(k, 0, target) + (get(k + 1, 0, target) - get(k, 0, target)) * u;
        }
    };

    struct NodeChannels {
        std::optional<Channel> translation, rotation, scale;
        std::optional<WeightChannel> weights;
    };

    // Every animation of the file becomes a clip; `animation_choice_` picks the one to play.
    void read_animations() {
        const json animations = doc_.value("animations", json::array());
        if (!animations.is_array() || animations.empty()) {
            if (!animation_choice_.empty() && animation_choice_ != "none") throw std::invalid_argument("the file has no animations");
            return;
        }
        for (std::size_t i = 0; i < animations.size(); ++i) {
            const std::string name = animations[i].is_object() ? animations[i].value("name", "") : "";
            result_.animations.push_back(name.empty() ? std::to_string(i) : name);
        }
        std::size_t chosen = 0;
        if (animation_choice_ == "none") {
            chosen = SIZE_MAX;
        } else if (!animation_choice_.empty()) {
            chosen = SIZE_MAX;
            for (std::size_t i = 0; i < result_.animations.size() && chosen == SIZE_MAX; ++i) {
                if (result_.animations[i] == animation_choice_) chosen = i;
            }
            if (chosen == SIZE_MAX && animation_choice_.size() < 9 &&
                animation_choice_.find_first_not_of("0123456789") == std::string::npos && std::stoul(animation_choice_) < animations.size()) {
                chosen = std::stoul(animation_choice_);
            }
            if (chosen == SIZE_MAX) {
                std::string list;
                for (const std::string& n : result_.animations) list += (list.empty() ? "'" : ", '") + n + "'";
                throw std::invalid_argument("the file has no animation '" + animation_choice_ + "'; it has " + list);
            }
        }
        for (std::size_t i = 0; i < animations.size(); ++i) {
            channels_.clear();
            const float length = read_channels(animations[i]);
            ImportedClip clip;
            clip.name = result_.animations[i];
            clip.length = length;
            animate(clip);
            if (clip.tracks.empty()) continue;
            if (i == chosen) result_.play = result_.clips.size();
            result_.clips.push_back(std::move(clip));
        }
        channels_.clear();
    }

    // Reads one animation's channels into channels_; returns the time of its last key.
    float read_channels(const json& animation) {
        if (!animation.is_object()) bad("an animation is not an object");
        std::size_t keys = 0;
        float length = 0.0f;
        for (const json& channel : animation.value("channels", json::array())) {
            const json target = channel.is_object() ? channel.value("target", json::object()) : json::object();
            if (!target.is_object() || !target.contains("node")) continue;
            const std::string path = target.value("path", "");
            if (path == "weights") {
                const std::size_t node = index_field(target, "node");
                const json& n = element(doc_, "nodes", node);
                std::size_t width = 0;
                if (n.contains("mesh")) {
                    for (const Primitive& p : primitives(index_field(n, "mesh"))) width = std::max(width, p.shapes ? p.shapes->keys.size() : 0);
                }
                if (width == 0) {
                    warn_once("skipped weight animation of a node whose mesh has no morph targets");
                    continue;
                }
                const json& sampler = element(animation, "samplers", index_field(channel, "sampler"));
                WeightChannel c;
                c.width = width;
                const std::string interpolation = sampler.value("interpolation", "LINEAR");
                c.kind = interpolation == "STEP" ? Channel::Step : interpolation == "CUBICSPLINE" ? Channel::Cubic : Channel::Linear;
                c.times = read_accessor<float>(index_field(sampler, "input"), 1, {5126});
                c.values = read_accessor<float>(index_field(sampler, "output"), 1, {5126, 5120, 5121, 5122, 5123});
                if (c.times.empty()) bad("an animation sampler has no keys");
                for (std::size_t k = 0; k < c.times.size(); ++k) {
                    if (!std::isfinite(c.times[k]) || c.times[k] < 0.0f || c.times[k] > 3600.0f || (k > 0 && c.times[k] < c.times[k - 1])) {
                        bad("an animation's key times must be increasing numbers of seconds, up to an hour");
                    }
                }
                if (c.values.size() != c.times.size() * width * (c.kind == Channel::Cubic ? 3u : 1u)) {
                    bad("a weights sampler's values do not match its key times and the mesh's morph targets");
                }
                for (float v : c.values) {
                    if (!std::isfinite(v)) bad("an animation value is not a finite number");
                }
                keys += c.times.size();
                if (keys > kMaxKeys) throw std::invalid_argument("the animation has more than " + std::to_string(kMaxKeys) + " keys");
                length = std::max(length, c.times.back());
                channels_[node].weights = std::move(c);
                continue;
            }
            if (path != "translation" && path != "rotation" && path != "scale") {
                warn_once("skipped animation of '" + path + "'");
                continue;
            }
            const std::size_t node = index_field(target, "node");
            element(doc_, "nodes", node);
            const json& sampler = element(animation, "samplers", index_field(channel, "sampler"));
            Channel c;
            c.width = path == "rotation" ? 4 : 3;
            const std::string interpolation = sampler.value("interpolation", "LINEAR");
            c.kind = interpolation == "STEP" ? Channel::Step : interpolation == "CUBICSPLINE" ? Channel::Cubic : Channel::Linear;
            c.times = read_accessor<float>(index_field(sampler, "input"), 1, {5126});
            c.values = read_accessor<float>(index_field(sampler, "output"), c.width,
                                            c.width == 4 ? std::set<int>{5126, 5120, 5121, 5122, 5123} : std::set<int>{5126});
            if (c.times.empty()) bad("an animation sampler has no keys");
            for (std::size_t k = 0; k < c.times.size(); ++k) {
                if (!std::isfinite(c.times[k]) || c.times[k] < 0.0f || c.times[k] > 3600.0f || (k > 0 && c.times[k] < c.times[k - 1])) {
                    bad("an animation's key times must be increasing numbers of seconds, up to an hour");
                }
            }
            if (c.values.size() != c.times.size() * static_cast<std::size_t>(c.width) * (c.kind == Channel::Cubic ? 3u : 1u)) {
                bad("an animation sampler's values do not match its key times");
            }
            for (float v : c.values) {
                if (!std::isfinite(v)) bad("an animation value is not a finite number");
            }
            keys += c.times.size();
            if (keys > kMaxKeys) throw std::invalid_argument("the animation has more than " + std::to_string(kMaxKeys) + " keys");
            length = std::max(length, c.times.back());
            NodeChannels& slot = channels_[node];
            (path == "translation" ? slot.translation : path == "rotation" ? slot.rotation : slot.scale) = std::move(c);
        }
        return length;
    }

    // A node's transform relative to its parent at `time`: its rest transform with the animated parts replaced.
    glm::mat4 local_at(std::size_t node, float time) const {
        const NodeInfo& info = nodes_.at(node);
        const auto it = channels_.find(node);
        if (it == channels_.end()) return info.local;
        // Split the rest matrix (glTF allows no animation on nodes given as a matrix, but be lenient).
        glm::vec3 t(info.local[3]);
        const glm::mat3 linear(info.local);
        glm::vec3 s(glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2]));
        if (glm::determinant(linear) < 0.0f) s.x = -s.x;
        glm::quat r(1.0f, 0.0f, 0.0f, 0.0f);
        if (s.x != 0.0f && s.y != 0.0f && s.z != 0.0f) {
            r = glm::normalize(glm::quat_cast(glm::mat3(linear[0] / s.x, linear[1] / s.y, linear[2] / s.z)));
        }
        const NodeChannels& c = it->second;
        if (c.translation) t = glm::vec3(c.translation->at(time));
        if (c.rotation) {
            const glm::vec4 q = c.rotation->at(time);
            r = glm::quat(q.w, q.x, q.y, q.z);
            r = glm::length(r) > 0.0f ? glm::normalize(r) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        }
        if (c.scale) s = glm::vec3(c.scale->at(time));
        return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
    }

    glm::mat4 world_at(std::size_t node, float time) const {
        const NodeInfo& info = nodes_.at(node);
        return (info.parent == SIZE_MAX ? to_z_up_ : world_at(info.parent, time)) * local_at(node, time);
    }

    // ---- Skeletons ------------------------------------------------------------------------------

    // The rotation in a matrix, without its scale.
    static glm::mat4 rotation_of(const glm::mat4& m) {
        glm::mat3 l(m);
        for (int c = 0; c < 3; ++c) {
            if (!(glm::length(l[c]) > 1e-12f)) return glm::mat4(1.0f);
            l[c] = glm::normalize(l[c]);
        }
        if (glm::determinant(l) < 0.0f) l[0] = -l[0];
        return glm::mat4_cast(glm::normalize(glm::quat_cast(l)));
    }

    // A bone's frame: its joint's, turned back so that the bone has no rotation of its own at rest.
    glm::mat4 bone_world_at(std::size_t node, float time) const { return world_at(node, time) * glm::inverse(bone_rest_.at(node)); }
    glm::mat4 rest_frame(std::size_t node) const { return nodes_.at(node).world * glm::inverse(bone_rest_.at(node)); }

    std::size_t parent_joint(std::size_t node) const {
        std::size_t p = nodes_.at(node).parent;
        while (p != SIZE_MAX && !bone_object_.count(p)) p = nodes_.at(p).parent;
        return p;
    }

    void make_bones() {
        std::set<std::size_t> joints;
        for (const auto& [node, bone] : rig_match_) joints.insert(node);
        for (const MeshUse& use : meshes_) {
            if (use.skin == SIZE_MAX) continue;
            const json& skin = element(doc_, "skins", use.skin);
            for (const json& j : skin.value("joints", json::array())) {
                if (!j.is_number_unsigned()) bad("skin joints must be node indices");
                if (nodes_.count(j.get<std::size_t>())) joints.insert(j.get<std::size_t>());
            }
        }
        std::map<std::size_t, std::vector<std::size_t>> children;  // child joints, in file order
        for (const std::size_t node : order_) {
            if (!joints.count(node)) continue;
            ImportedObject bone;
            bone.type = ObjectType::Bone;
            bone.name = element(doc_, "nodes", node).value("name", "");
            if (bone.name.empty()) bone.name = "Bone";
            bone_rest_[node] = rotation_of(nodes_.at(node).world);
            const std::size_t parent = parent_joint(node);
            glm::mat4 local = rest_frame(node);
            if (parent != SIZE_MAX) {
                bone.parent = bone_object_.at(parent);
                local = glm::inverse(rest_frame(parent)) * local;
                children[parent].push_back(node);
            }
            bone.transform = transform_from_matrix(local);
            if (rig_) {
                // Keys are put onto the rig's rest: rig rest * (file rest)^-1 * the file's placement.
                const RigBone& target = (*rig_)[rig_match_.at(node)];
                bone.rig_bone = rig_match_.at(node);
                rig_shift_[node] = target.rest * glm::inverse(local);
                bone.transform = transform_from_matrix(target.rest);
            }
            bone_object_[node] = result_.objects.size();
            result_.objects.push_back(std::move(bone));
        }
        // Tails: the file's own (from Shapeword), else toward the child joint that lies most along
        // the joint's +Y (the convention of Blender and most tools). A bone at the end of a chain
        // (a toe, a hand, the top of a head) reaches to the middle of the part of the mesh it moves
        // most, so it stays inside the body; one that moves nothing carries on its parent's line.
        const std::map<std::size_t, glm::vec3> moved = moved_centers();
        std::map<std::size_t, float> lengths;
        std::map<std::size_t, glm::vec3> directions;
        for (const std::size_t node : order_) {
            const auto it = bone_object_.find(node);
            if (it == bone_object_.end()) continue;
            const glm::mat4& world = nodes_.at(node).world;
            const glm::vec3 head(world[3]);
            const glm::vec3 axis = glm::normalize(glm::vec3(bone_rest_.at(node) * glm::vec4(0, 1, 0, 0)));
            std::optional<glm::vec3> tail_world;
            const json extras = element(doc_, "nodes", node).value("extras", json::object());
            if (extras.is_object() && extras.contains("shapeword_bone") && extras.at("shapeword_bone").is_object()) {
                const json tail = extras.at("shapeword_bone").value("tail", json::array());
                if (tail.is_array() && tail.size() == 3) {
                    const glm::vec3 t(number(tail[0], 0), number(tail[1], 0), number(tail[2], 0));
                    tail_world = glm::vec3(world * glm::vec4(t, 1.0f));
                }
            }
            if (!tail_world) {
                float best = -2.0f;
                for (const std::size_t child : children[node]) {
                    const glm::vec3 to = glm::vec3(nodes_.at(child).world[3]) - head;
                    if (!(glm::length(to) > 1e-6f)) continue;
                    const float along = glm::dot(glm::normalize(to), axis);
                    if (along > best) {
                        best = along;
                        tail_world = head + to;
                    }
                }
            }
            if (!tail_world) {
                if (const auto center = moved.find(node); center != moved.end() && glm::length(center->second - head) > 1e-6f) {
                    tail_world = center->second;
                }
            }
            if (!tail_world) {
                const std::size_t parent = parent_joint(node);
                const bool along_parent = parent != SIZE_MAX && directions.count(parent);
                const float length = parent != SIZE_MAX && lengths.count(parent) ? lengths.at(parent) * 0.5f : 0.1f;
                tail_world = head + (along_parent ? directions.at(parent) : axis) * length;
            }
            lengths[node] = glm::length(*tail_world - head);
            if (lengths[node] > 1e-6f) directions[node] = (*tail_world - head) / lengths[node];
            glm::vec3 tail(glm::inverse(rest_frame(node)) * glm::vec4(*tail_world, 1.0f));
            if (!(glm::length(tail) > 1e-6f) || !std::isfinite(tail.x + tail.y + tail.z)) tail = {0.0f, 0.0f, 0.1f};
            result_.objects[it->second].bone.tail = tail;
        }
    }

    // For each joint, the middle (at rest, in the world) of the skinned vertices it moves most.
    std::map<std::size_t, glm::vec3> moved_centers() {
        std::map<std::size_t, std::pair<glm::dvec3, std::size_t>> sums;
        for (const MeshUse& use : meshes_) {
            if (use.skin == SIZE_MAX || !use.primitive->weights) continue;
            const json& skin = element(doc_, "skins", use.skin);
            std::vector<std::size_t> joints;
            for (const json& j : skin.value("joints", json::array())) joints.push_back(j.get<std::size_t>());
            if (joints.empty() || use.primitive->max_joint >= joints.size()) continue;
            std::vector<float> inverse_binds;
            if (skin.contains("inverseBindMatrices")) {
                inverse_binds = read_accessor<float>(index_field(skin, "inverseBindMatrices"), 16, {5126});
                if (inverse_binds.size() < joints.size() * 16) continue;  // reported when binding
            }
            std::vector<glm::mat4> to_world(joints.size(), glm::mat4(1.0f));
            for (std::size_t j = 0; j < joints.size(); ++j) {
                if (!nodes_.count(joints[j])) continue;
                const glm::mat4 inverse_bind = inverse_binds.empty() ? glm::mat4(1.0f) : glm::make_mat4(inverse_binds.data() + 16 * j);
                to_world[j] = nodes_.at(joints[j]).world * inverse_bind;
            }
            const SkinWeights& w = *use.primitive->weights;
            const std::vector<glm::vec3>& positions = use.primitive->mesh->positions;
            for (std::size_t v = 0; v < positions.size(); ++v) {
                const std::size_t j = w.joints[v][0];  // the strongest comes first
                if (!nodes_.count(joints[j])) continue;
                const glm::vec3 p(to_world[j] * glm::vec4(positions[v], 1.0f));
                if (!std::isfinite(p.x + p.y + p.z)) continue;
                auto& [sum, count] = sums[joints[j]];
                sum += glm::dvec3(p);
                ++count;
            }
        }
        std::map<std::size_t, glm::vec3> centers;
        for (const auto& [joint, s] : sums) centers[joint] = glm::vec3(s.first / static_cast<double>(s.second));
        return centers;
    }

    // A character moves as one. Its skeleton's root bone goes under the mesh it bends (or under the
    // group that holds all the meshes it bends), so moving, keying or sending along a path what the
    // file calls the character takes its bones, and so its skin, along. Only where nothing moves by
    // it: the holder sits unturned and unscaled at the origin, as characters are exported.
    void carry_skeletons() {
        auto& objects = result_.objects;
        const auto world = [&](std::size_t i) {
            glm::mat4 m(1.0f);
            for (; i != SIZE_MAX; i = objects[i].parent) m = objects[i].transform.matrix() * m;
            return m;
        };
        std::map<std::size_t, std::vector<std::size_t>> users;  // root bone -> the meshes it bends
        for (std::size_t i = 0; i < objects.size(); ++i) {
            std::set<std::size_t> roots;
            for (std::size_t b : objects[i].skin.bones) {
                while (objects[b].parent != SIZE_MAX && objects[objects[b].parent].type == ObjectType::Bone) b = objects[b].parent;
                if (objects[b].parent == SIZE_MAX) roots.insert(b);
            }
            for (const std::size_t r : roots) users[r].push_back(i);
        }
        for (const auto& [root, meshes] : users) {
            // The nearest object holding every mesh (itself, when there is one).
            std::size_t holder = meshes.front();
            const auto holds = [&](std::size_t h, std::size_t i) {
                for (; i != SIZE_MAX; i = objects[i].parent) {
                    if (i == h) return true;
                }
                return false;
            };
            while (holder != SIZE_MAX && !std::all_of(meshes.begin(), meshes.end(), [&](std::size_t m) { return holds(holder, m); })) {
                holder = objects[holder].parent;
            }
            if (holder == SIZE_MAX) {
                // A character in parts (body, arms, helmet...) side by side at the top: a group at the
                // origin holds them and the skeleton, named after the file.
                if (meshes.size() < 2 || std::any_of(meshes.begin(), meshes.end(), [&](std::size_t m) { return objects[m].parent != SIZE_MAX; })) {
                    continue;
                }
                ImportedObject group;
                group.name = "Character";
                group.group = true;
                group.character = true;
                const std::size_t index = objects.size();
                objects.push_back(std::move(group));
                for (const std::size_t m : meshes) objects[m].parent = index;
                objects[root].parent = index;
                continue;
            }
            if (objects[holder].type == ObjectType::Bone) continue;
            const glm::mat4 m = world(holder);
            float off = 0.0f;
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) off = std::max(off, std::abs(m[c][r] - (c == r ? 1.0f : 0.0f)));
            }
            if (off > 1e-5f && !settle_skinned(holder)) continue;
            objects[root].parent = holder;
        }
    }

    // A skinned mesh at the top whose node is turned (glTF's Y-up), moved or evenly scaled: its
    // placement does nothing to the skin, which follows the bones alone, so it goes into the
    // vertices and the object is left at the origin, unturned. The skin comes out the same:
    // bones * inverse(bind) * placement * vertex either way.
    bool settle_skinned(std::size_t index) {
        ImportedObject& o = result_.objects[index];
        if (o.parent != SIZE_MAX || !o.mesh || !o.skin.weights || o.skin.weights->base != o.mesh) return false;
        for (std::size_t i = 0; i < result_.objects.size(); ++i) {
            if (i != index && result_.objects[i].mesh == o.mesh) return false;  // shared with another object
        }
        for (const ImportedClip& clip : result_.clips) {
            for (const auto& [object, track] : clip.tracks) {
                if (object == index) return false;  // the file moves it
            }
        }
        const glm::mat4 m = o.transform.matrix();
        const glm::mat3 linear(m);
        if (glm::determinant(linear) <= 0.0f) return false;  // a mirror would turn the triangles inside out
        const float scale = glm::length(linear[0]);
        const glm::mat3 turn = linear / scale;
        const glm::mat3 check = glm::transpose(turn) * turn;
        for (int c = 0; c < 3; ++c) {
            for (int r = 0; r < 3; ++r) {
                if (std::abs(check[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-4f) return false;  // sheared or unevenly scaled
            }
        }
        auto mesh = std::make_shared<Mesh>(*o.mesh);
        for (glm::vec3& p : mesh->positions) p = glm::vec3(m * glm::vec4(p, 1.0f));
        for (glm::vec3& n : mesh->normals) n = turn * n;
        if (o.shapes) {
            auto shapes = std::make_shared<ShapeKeys>(*o.shapes);
            for (ShapeKey& key : shapes->keys) {
                for (glm::vec3& d : key.offsets) d = linear * d;
                for (glm::vec3& d : key.normal_offsets) d = turn * d;
            }
            o.shapes = std::move(shapes);
        }
        auto weights = std::make_shared<SkinWeights>(*o.skin.weights);
        weights->base = mesh;
        o.skin.weights = std::move(weights);
        o.mesh = std::move(mesh);
        o.skin.bind_mesh = glm::mat4(1.0f);
        o.transform = Transform{};
        return true;
    }

    void bind_skins() {
        for (const MeshUse& use : meshes_) {
            if (use.skin == SIZE_MAX) continue;
            ImportedObject& object = result_.objects[use.object];
            const json& skin = element(doc_, "skins", use.skin);
            std::vector<std::size_t> joints;
            for (const json& j : skin.value("joints", json::array())) joints.push_back(j.get<std::size_t>());
            const auto skip = [&](const std::string& why) { warn_once("'" + object.name + "' is not bound to its bones: " + why); };
            if (joints.empty()) {
                skip("its skin has no joints");
                continue;
            }
            if (joints.size() > kMaxSkinBones) {
                skip("its skin has more than " + std::to_string(kMaxSkinBones) + " joints");
                continue;
            }
            if (!use.primitive->weights) {
                skip("it has no joints and weights");
                continue;
            }
            if (use.primitive->max_joint >= joints.size()) bad("a vertex weight refers to a joint its skin does not have");
            if (std::any_of(joints.begin(), joints.end(), [&](std::size_t j) { return !bone_object_.count(j); })) {
                skip("one of its joints is not in the scene");
                continue;
            }
            std::vector<float> inverse_binds;
            if (skin.contains("inverseBindMatrices")) {
                inverse_binds = read_accessor<float>(index_field(skin, "inverseBindMatrices"), 16, {5126});
                if (inverse_binds.size() < joints.size() * 16) bad("a skin has fewer inverse bind matrices than joints");
            }
            ImportedSkin out;
            out.bind_mesh = object.transform.matrix();
            bool finite = true;
            for (std::size_t j = 0; j < joints.size(); ++j) {
                const glm::mat4 inverse_bind = inverse_binds.empty() ? glm::mat4(1.0f) : glm::make_mat4(inverse_binds.data() + 16 * j);
                // The bone's world matrix when bound, such that bone * inverse(bind) * mesh is glTF's
                // joint * inverseBind: the bone frame is the joint's turned back by its rest rotation.
                const glm::mat4 bind = out.bind_mesh * glm::inverse(bone_rest_.at(joints[j]) * inverse_bind);
                for (int c = 0; c < 4; ++c) finite = finite && std::isfinite(bind[c][0] + bind[c][1] + bind[c][2] + bind[c][3]);
                out.bones.push_back(bone_object_.at(joints[j]));
                out.bind_bones.push_back(bind);
            }
            if (!finite) {
                skip("an inverse bind matrix cannot be inverted");
                continue;
            }
            out.weights = use.primitive->weights;
            object.skin = std::move(out);
        }
    }

    // Keys for every object the animation moves: sampled from the file's motion, relative to the
    // object's parent, at the file's key times and at least kSampleRate times a second between them
    // where it interpolates, then thinned where straight lines between keys give the same motion.
    void animate(ImportedClip& clip) {
        if (channels_.empty()) return;
        std::size_t& keys = sampled_keys_;
        const auto too_long = [] {
            throw std::invalid_argument("the animations are too long to import (more than " + std::to_string(kMaxKeys) + " keys)");
        };
        const auto key_object = [&](std::size_t index, std::size_t node, std::size_t stop, bool location_only,
                                    const std::function<glm::mat4(float)>& placement) {
            const ImportedObject& object = result_.objects[index];
            std::vector<float> times;
            bool step = true;
            for (std::size_t n = node; n != SIZE_MAX && n != stop; n = nodes_.at(n).parent) {
                const auto it = channels_.find(n);
                if (it == channels_.end()) continue;
                for (const std::optional<Channel>* c : {&it->second.translation, &it->second.rotation, &it->second.scale}) {
                    if (!*c) continue;
                    times.insert(times.end(), (*c)->times.begin(), (*c)->times.end());
                    step = step && (*c)->kind == Channel::Step;
                }
            }
            if (times.empty()) return;
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end(), [](float a, float b) { return b - a < 1e-5f; }), times.end());
            if (!step) {
                std::vector<float> filled{times.front()};
                for (std::size_t i = 1; i < times.size(); ++i) {
                    const float gap = times[i] - times[i - 1];
                    const auto steps = static_cast<std::size_t>(std::max(1.0f, std::ceil(gap * kSampleRate - 1e-3f)));
                    if (keys + filled.size() + steps > kMaxKeys) too_long();
                    for (std::size_t k = 1; k < steps; ++k) filled.push_back(times[i - 1] + gap * static_cast<float>(k) / static_cast<float>(steps));
                    filled.push_back(times[i]);
                }
                times = std::move(filled);
            }
            if (keys + times.size() > kMaxKeys) too_long();
            std::vector<glm::mat4> placements;
            for (const float t : times) placements.push_back(placement(t));
            if (!step) {
                // Keys are turned between as Euler angles, which only follow the file's shortest-way
                // turn (slerp) closely over small steps: more samples where the object turns fast.
                std::vector<float> finer{times.front()};
                std::vector<glm::mat4> finer_placements{placements.front()};
                for (std::size_t i = 1; i < times.size(); ++i) {
                    const glm::quat a = glm::quat_cast(glm::mat3(rotation_of(placements[i - 1])));
                    const glm::quat b = glm::quat_cast(glm::mat3(rotation_of(placements[i])));
                    const float angle = glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a, b)))));
                    const auto steps = static_cast<std::size_t>(std::ceil(angle / kMaxTurnPerSample - 1e-3f));
                    if (keys + finer.size() + steps > kMaxKeys) too_long();
                    for (std::size_t k = 1; k < steps; ++k) {
                        finer.push_back(times[i - 1] + (times[i] - times[i - 1]) * static_cast<float>(k) / static_cast<float>(steps));
                        finer_placements.push_back(placement(finer.back()));
                    }
                    finer.push_back(times[i]);
                    finer_placements.push_back(placements[i]);
                }
                times = std::move(finer);
                placements = std::move(finer_placements);
            }
            std::vector<glm::vec3> location, rotation, scale;
            glm::vec3 previous = object.transform.rotation;
            for (const glm::mat4& m : placements) {
                const Transform x = transform_from_matrix(m);
                location.push_back(x.translation);
                previous = nearest_angles(x.rotation, previous);
                rotation.push_back(previous);
                scale.push_back(x.scale);
            }
            const Interpolation interpolation = step ? Interpolation::Step : Interpolation::Linear;
            ClipTrack track;
            keys += add_keys(track.location, times, location, interpolation, 1e-5f);
            if (!location_only) {
                keys += add_keys(track.rotation, times, rotation, interpolation, 1e-3f, false);
                keys += add_keys(track.scale, times, scale, interpolation, 1e-5f);
            }
            if (keys > kMaxKeys) too_long();
            clip.tracks.emplace_back(index, std::move(track));
        };
        bool sheared = false;
        for (const std::vector<MeshUse>* list : {&meshes_, &others_}) {
            for (const MeshUse& use : *list) {
                if (result_.objects[use.object].skin.weights) continue;  // bent by its bones instead
                const std::size_t before = clip.tracks.size();
                const ImportedObject& object = result_.objects[use.object];
                const bool rigid = object.type == ObjectType::Light || object.type == ObjectType::Camera;
                const std::size_t stop = use.parent_object == SIZE_MAX ? SIZE_MAX : placed_.at(use.parent_object).node;
                key_object(use.object, use.node, stop, !use.shared, [&](float t) {
                    glm::mat4 m = glm::inverse(object_world_at(use.parent_object, t)) * world_at(use.node, t);
                    if (rigid) {  // lights and cameras are turned, never scaled
                        for (int c = 0; c < 3; ++c) m[c] = glm::vec4(glm::normalize(glm::vec3(m[c])), 0.0f);
                    }
                    return m;
                });
                sheared = sheared || (!use.shared && clip.tracks.size() > before);
            }
        }
        for (const auto& [joint, index] : bone_object_) {
            const std::size_t node = joint;
            const std::size_t parent = parent_joint(node);
            const glm::mat4 shift = rig_ ? rig_shift_.at(node) : glm::mat4(1.0f);
            key_object(index, node, parent, false, [&, node, parent, shift](float t) {
                const glm::mat4 own = bone_world_at(node, t);
                return shift * (parent == SIZE_MAX ? own : glm::inverse(bone_world_at(parent, t)) * own);
            });
        }
        if (retarget_) {
            frame_.time = -1.0f;  // a new clip: nothing remembered holds
            for (std::size_t b = 0; b < retarget_->object.size(); ++b) {
                if (retarget_->object[b] == SIZE_MAX) continue;
                key_object(retarget_->object[b], retarget_->source[b], SIZE_MAX, false, [this, b](float t) { return retarget_local(b, t); });
            }
        }
        if (sheared) warn_once("objects whose placement has shear are moved, but not turned or scaled, by the animation");

        // Morph target weights: at the file's keys and at least 30 times a second between them.
        for (const MeshUse& use : meshes_) {
            const ImportedObject& object = result_.objects[use.object];
            const auto it = channels_.find(use.node);
            if (!object.shapes || it == channels_.end() || !it->second.weights) continue;
            const WeightChannel& c = *it->second.weights;
            std::vector<float> times{c.times.front()};
            for (std::size_t i = 1; i < c.times.size(); ++i) {
                const float gap = c.times[i] - c.times[i - 1];
                const auto steps = c.kind == Channel::Step ? 1u : static_cast<std::size_t>(std::max(1.0f, std::ceil(gap * kSampleRate - 1e-3f)));
                if (keys + times.size() + steps > kMaxKeys) too_long();
                for (std::size_t k = 1; k < steps; ++k) times.push_back(c.times[i - 1] + gap * static_cast<float>(k) / static_cast<float>(steps));
                times.push_back(c.times[i]);
            }
            ClipTrack weights;
            const Interpolation interpolation = c.kind == Channel::Step ? Interpolation::Step : Interpolation::Linear;
            for (std::size_t t = 0; t < object.shapes->keys.size() && t < c.width; ++t) {
                std::vector<glm::vec3> values;
                for (const float time : times) values.emplace_back(c.at(time, t), 0.0f, 0.0f);
                keys += add_keys(weights.shapes[object.shapes->keys[t].name], times, values, interpolation, 1e-4f, false);
            }
            if (keys > kMaxKeys) too_long();
            const auto track = std::find_if(clip.tracks.begin(), clip.tracks.end(), [&](const auto& e) { return e.first == use.object; });
            if (track != clip.tracks.end()) {
                track->second.shapes = std::move(weights.shapes);
            } else {
                clip.tracks.emplace_back(use.object, std::move(weights));
            }
        }
    }

    // Adds the keys of one channel: one if it holds still (a clip still sets it, so a clip played
    // after another puts it back), else all but those that the straight line between their
    // neighbors reproduces (or, for steps, that repeat the value before). Returns the number added.
    static std::size_t add_keys(std::vector<Keyframe>& out, const std::vector<float>& times, const std::vector<glm::vec3>& values,
                                Interpolation interpolation, float tolerance, bool relative = true) {
        // Lengths and sizes within a fraction of their size; angles within a fixed amount (a bone
        // chain adds up its errors at its far end).
        const auto close = [&](const glm::vec3& a, const glm::vec3& b) {
            const glm::vec3 d = glm::abs(a - b);
            const float scale = relative ? 1.0f + std::max({std::abs(b.x), std::abs(b.y), std::abs(b.z)}) : 1.0f;
            return std::max({d.x, d.y, d.z}) <= tolerance * scale;
        };
        if (std::all_of(values.begin(), values.end(), [&](const glm::vec3& v) { return close(v, values.front()); })) {
            out.push_back({times.front(), values.front(), interpolation});
            return 1;
        }
        std::vector<std::size_t> kept{0};
        for (std::size_t i = 1; i + 1 < values.size(); ++i) {
            const std::size_t anchor = kept.back();
            bool redundant = i - anchor < 256;
            if (interpolation == Interpolation::Step) {
                redundant = close(values[i], values[anchor]);
            } else {
                for (std::size_t j = anchor + 1; j <= i && redundant; ++j) {
                    const float u = (times[j] - times[anchor]) / (times[i + 1] - times[anchor]);
                    redundant = close(values[j], glm::mix(values[anchor], values[i + 1], u));
                }
            }
            if (!redundant) kept.push_back(i);
        }
        if (values.size() > 1 && !(interpolation == Interpolation::Step && close(values.back(), values[kept.back()]))) {
            kept.push_back(values.size() - 1);
        }
        for (const std::size_t i : kept) out.push_back({times[i], values[i], interpolation});
        return kept.size();
    }


    // Splits the world matrix into location / rotation / scale when it is a plain TRS, sharing the
    // mesh; otherwise (shear) bakes the linear part into a copy and keeps only the location.
    // Returns whether the mesh is shared.
    // Shape keys for a mesh baked through `linear` (a placement with shear): offsets move with it,
    // and normal offsets so that each shaped normal turns as the mesh's normals do.
    static std::shared_ptr<const ShapeKeys> reshaped(const ShapeKeys& keys, const Mesh& mesh, const glm::mat3& linear) {
        auto out = std::make_shared<ShapeKeys>(keys);
        const glm::mat3 normal_matrix = glm::transpose(glm::inverse(linear));
        const auto turned = [&](const glm::vec3& n) {
            const glm::vec3 m = normal_matrix * n;
            const float length = glm::length(m);
            return length > 1e-20f ? m / length : glm::vec3(0.0f);
        };
        for (ShapeKey& key : out->keys) {
            for (glm::vec3& d : key.offsets) d = linear * d;
            for (std::size_t v = 0; v < key.normal_offsets.size() && v < mesh.normals.size(); ++v) {
                key.normal_offsets[v] = turned(mesh.normals[v] + key.normal_offsets[v]) - turned(mesh.normals[v]);
            }
        }
        return out;
    }

    static bool place(ImportedObject& object, const std::shared_ptr<const Mesh>& mesh, const glm::mat4& world) {
        const glm::vec3 translation(world[3]);
        const glm::mat3 linear(world);
        glm::vec3 scale(glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2]));
        if (glm::determinant(linear) < 0.0f) scale.x = -scale.x;
        bool trs = scale.x != 0.0f && scale.y != 0.0f && scale.z != 0.0f;
        glm::mat3 rotation(1.0f);
        glm::vec3 euler(0.0f);
        if (trs) {
            rotation = glm::mat3(linear[0] / scale.x, linear[1] / scale.y, linear[2] / scale.z);
            const glm::mat3 should_be_identity = glm::transpose(rotation) * rotation;
            for (int c = 0; c < 3 && trs; ++c) {
                for (int r = 0; r < 3; ++r) {
                    if (std::abs(should_be_identity[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-3f) trs = false;
                }
            }
        }
        if (trs) {
            const glm::quat q = glm::normalize(glm::quat_cast(rotation));
            euler = glm::eulerAngles(q);
            const glm::quat back(euler);
            if (std::abs(glm::dot(back, q)) < 0.9999f) trs = false;  // Euler round trip failed (near gimbal lock)
        }
        if (trs) {
            object.transform.translation = translation;
            object.transform.rotation = glm::degrees(euler);
            object.transform.scale = scale;
            object.mesh = mesh;
            return true;
        }
        object.transform.translation = translation;
        object.mesh = std::make_shared<const Mesh>(ops::transformed(*mesh, glm::mat4(linear)));
        return false;
    }

    struct NodeInfo {
        std::size_t parent;  // SIZE_MAX for a root
        glm::mat4 local;     // at rest
        glm::mat4 world;     // at rest, in Shapeword's Z-up world
    };
    struct MeshUse {
        std::size_t object;  // index into result_.objects
        std::size_t node;
        std::size_t skin;    // SIZE_MAX: none
        bool shared;         // false: the node's shear is baked into a copy of the mesh
        const Primitive* primitive;    // null for a light, camera or group
        std::size_t parent_object = SIZE_MAX;
    };
    struct Placed {
        std::size_t node;
        bool exact;  // false: only its location follows the node
        std::size_t parent_object;
    };

    // glTF is Y-up; Shapeword is Z-up.
    const glm::mat4 to_z_up_ = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0));
    std::string animation_choice_;
    std::map<std::size_t, NodeInfo> nodes_;  // the nodes of the scene, by index
    std::vector<std::size_t> order_;         // the same, parents before children
    std::vector<MeshUse> meshes_;
    std::vector<MeshUse> others_;                     // lights, cameras and groups
    std::set<std::size_t> joints_;                    // nodes that are joints of a skin
    std::map<std::size_t, bool> leads_;               // see leads()
    std::map<std::size_t, glm::mat4> object_world_;   // object -> where it is at rest
    std::map<std::size_t, Placed> placed_;            // object -> its node
    std::map<std::size_t, NodeChannels> channels_;    // the animation being read, by node
    std::size_t sampled_keys_ = 0;                    // keys made for all the clips
    std::map<std::size_t, glm::mat4> bone_rest_;      // each joint's rotation at rest
    std::map<std::size_t, std::size_t> bone_object_;  // joint node -> index into result_.objects
    const std::vector<RigBone>* rig_ = nullptr;       // loading only animations, for these bones
    std::map<std::size_t, std::size_t> rig_match_;    // node -> the rig's bone it is
    std::map<std::size_t, glm::mat4> rig_shift_;      // node -> from the file's rest to the rig's
    const RigOptions* rig_options_ = nullptr;
    // Retargeting (see run_retarget), by rig bone.
    struct Retarget {
        std::vector<std::size_t> source;   // the file's node it follows, or SIZE_MAX
        std::vector<std::size_t> above;    // the nearest paired bone above it, or SIZE_MAX
        std::vector<glm::mat4> rest;       // where it is at rest, in the world
        std::vector<glm::mat3> correct;    // a paired bone's turn from the rig's rest onto the file's
        std::vector<std::size_t> object;   // index into result_.objects, or SIZE_MAX
        std::size_t travels = SIZE_MAX;    // the bone that carries the file's travel (the hips)
        glm::mat3 face{1.0f};              // turns the file to face as the rig does
        float scale = 1.0f;                // the rig's size against the file's
    };
    std::optional<Retarget> retarget_;
    struct RetargetFrame {
        float time = -1.0f;
        std::map<std::size_t, glm::mat4> source;
        std::vector<std::optional<glm::mat4>> world;
    };
    mutable RetargetFrame frame_;
    json doc_;
    std::optional<Bytes> glb_bin_;
    std::vector<std::optional<Bytes>> buffers_;
    struct DecodedView {
        Bytes bytes;
        std::uint64_t stride = 0;
        const std::uint8_t* data() const { return bytes.data(); }
        std::uint64_t size() const { return bytes.size(); }
    };
    std::map<std::size_t, DecodedView> decoded_views_;  // meshopt-compressed buffer views, by index
    struct DracoValues {
        std::vector<double> values;
        int components = 0;
    };
    std::map<std::size_t, DracoValues> draco_accessors_;  // decoded by KHR_draco_mesh_compression, by accessor index
    BufferLoader load_buffer_;
    std::size_t max_vertices_;
    std::size_t total_vertices_ = 0;
    std::size_t target_vertices_ = 0;  // vertices of all morph targets
    ImportResult result_;
    std::map<std::size_t, std::shared_ptr<const Image>> images_;  // decoded textures by image index
    std::map<std::size_t, std::vector<Primitive>> primitives_;    // read meshes by mesh index
};

}  // namespace

ImportResult import_gltf(const std::vector<std::uint8_t>& file, const BufferLoader& load_buffer, std::size_t max_vertices,
                         const std::string& animation, const std::vector<RigBone>* rig, const RigOptions* rig_options) {
    try {
        return Reader(file, load_buffer, max_vertices, animation, rig, rig_options).run();
    } catch (const json::exception& e) {
        // A field of the wrong JSON type somewhere the reader's checks did not look.
        throw std::invalid_argument(std::string("not a valid glTF file: a value has the wrong type (") + e.what() + ")");
    }
}

}  // namespace shapeword::io
