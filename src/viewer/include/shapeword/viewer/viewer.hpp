#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "shapeword/core/scene.hpp"
#include "shapeword/ops/pointing.hpp"

namespace shapeword {

struct ViewerOptions {
    std::string title = "Shapeword";
    int width = 1280;
    int height = 720;
    bool visible = true;  // false: no window on screen, but off-screen capture still works
    // The view goes to what each change of the scene builds, instead of keeping the whole scene in it.
    bool follow_changes = false;
};

enum class ViewPreset { Current, Perspective, Front, Back, Left, Right, Top, Bottom };

// How surfaces are drawn: lit (solid), as edges only (wireframe, those behind faint) or see-through
// with every edge over them (x-ray), as Blender's viewport shading.
enum class ViewShading { Solid, Wireframe, XRay };

// Parses "current", "perspective", "front", "back", "left", "right", "top" or "bottom".
bool parse_view_preset(std::string_view text, ViewPreset& preset);

struct CaptureOptions {
    int width = 1024;
    int height = 768;
    // Current uses the viewer's camera; the others look from that side and frame the whole scene.
    ViewPreset view = ViewPreset::Current;
    // Frame this region instead of the whole scene (keeps the view direction).
    std::optional<Bounds> focus;
    // Render through this scene camera instead, like a final image: no grid or helper markers.
    std::optional<ObjectId> camera;
    // The moment of the animation to show, in seconds. Default: the scene's time.
    std::optional<float> time;
    ViewShading shading = ViewShading::Solid;
};

// A window with an OpenGL view of a scene. All calls must come from the thread that created it.
class Viewer {
public:
    // Throws std::runtime_error if no window with an OpenGL 3.3 context can be created.
    explicit Viewer(const ViewerOptions& options = {});
    ~Viewer();
    Viewer(const Viewer&) = delete;
    Viewer& operator=(const Viewer&) = delete;

    bool visible() const;
    bool should_close() const;
    void set_title(const std::string& title);
    std::string renderer_name() const;
    // Lines of text in the lower left corner of the window, until others take their place; none: no panel.
    // R hides and shows them. Not in captures.
    void set_note(std::vector<std::string> lines);

    // Processes input and draws a frame if the picture has changed: the scene (then `version` must
    // differ from last time), the view, the window or an animation playing. Otherwise it sleeps until
    // something happens in the window, `idle_seconds` at most, and leaves the picture as it is.
    // The camera follows the scene as it changes until the user moves it; F frames it again and follows on,
    // C toggles looking through the scene's active camera, Space plays the animation in a loop.
    void update(const Scene& scene, std::uint64_t version, double idle_seconds);

    // Whether Tab was pressed since the last call (the watch window switches sessions with it).
    bool take_switch_request();

    // What the user points at has changed since the last call: a click chooses one thing, Shift+click adds
    // one, and a click on nothing clears it. The things pointed at stay marked in the window.
    std::optional<std::vector<PointedAt>> take_pointed();
    // Something is pointed at or taken apart: the user is busy with this scene.
    bool engaged() const;
    // Forgets them: another scene is shown.
    void clear_pointed();

    // Renders the scene off-screen and returns PNG file bytes. Sizes are clamped to 64..2048.
    // `rgb`, if given, also receives the picture's pixels (8-bit sRGB rows, top row first).
    std::vector<std::uint8_t> capture_png(const Scene& scene, const CaptureOptions& options = {}, std::vector<std::uint8_t>* rgb = nullptr);
    // The same picture's pixels only (8-bit sRGB rows, top row first), for frames of a preview.
    std::vector<std::uint8_t> capture_rgb(const Scene& scene, const CaptureOptions& options = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace shapeword
