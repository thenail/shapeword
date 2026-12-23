#include "shapeword/viewer/viewer.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>

#include "camera.hpp"
#include "gl.hpp"
#include "shapeword/io/png.hpp"
#include "renderer.hpp"

namespace shapeword {
namespace {

struct InputState {
    double last_x = 0.0;  // where the cursor was at the last look, to tell how far it was dragged
    double last_y = 0.0;
    double scroll = 0.0;
    bool redraw = false;  // the window's content was lost (uncovered, resized)
    bool frame_requested = false;
    bool camera_toggled = false;
    bool play_toggled = false;
    bool switch_requested = false;
    bool shading_cycled = false;
};

class GlfwSession {
public:
    GlfwSession() {
        glfwSetErrorCallback([](int code, const char* message) {
            std::fprintf(stderr, "GLFW error %d: %s\n", code, message);
        });
        if (!glfwInit()) {
            throw std::runtime_error("could not initialise GLFW");
        }
    }
    ~GlfwSession() { glfwTerminate(); }
    GlfwSession(const GlfwSession&) = delete;
    GlfwSession& operator=(const GlfwSession&) = delete;
};

using WindowPtr = std::unique_ptr<GLFWwindow, void (*)(GLFWwindow*)>;

WindowPtr create_window(const ViewerOptions& options) {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SAMPLES, 4);
    glfwWindowHint(GLFW_VISIBLE, options.visible ? GLFW_TRUE : GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(options.width, options.height, options.title.c_str(), nullptr, nullptr);
    if (window == nullptr) {
        throw std::runtime_error("could not create a window with an OpenGL 3.3 context");
    }
    return WindowPtr(window, glfwDestroyWindow);
}

InputState& input_of(GLFWwindow* window) {
    return *static_cast<InputState*>(glfwGetWindowUserPointer(window));
}

void on_scroll(GLFWwindow* window, double /*dx*/, double dy) {
    input_of(window).scroll += dy;
}

void on_button(GLFWwindow* window, int /*button*/, int action, int /*mods*/) {
    // A drag starts here: what the cursor moved before, while nobody looked, is not part of it.
    if (action == GLFW_PRESS) glfwGetCursorPos(window, &input_of(window).last_x, &input_of(window).last_y);
}

void on_refresh(GLFWwindow* window) {
    input_of(window).redraw = true;
}

void on_key(GLFWwindow* window, int key, int /*scancode*/, int action, int /*mods*/) {
    if (action != GLFW_PRESS) {
        return;
    }
    if (key == GLFW_KEY_ESCAPE) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    } else if (key == GLFW_KEY_F || key == GLFW_KEY_HOME) {
        input_of(window).frame_requested = true;
    } else if (key == GLFW_KEY_C) {
        input_of(window).camera_toggled = true;
    } else if (key == GLFW_KEY_SPACE) {
        input_of(window).play_toggled = true;
    } else if (key == GLFW_KEY_TAB) {
        input_of(window).switch_requested = true;
    } else if (key == GLFW_KEY_Z) {
        input_of(window).shading_cycled = true;
    }
}

bool pressed(GLFWwindow* window, int button) {
    return glfwGetMouseButton(window, button) == GLFW_PRESS;
}

float aspect_of(int width, int height) {
    return height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
}

detail::RenderView orbit_view(const detail::OrbitCamera& camera, float aspect) {
    return {camera.view(), camera.projection(aspect), camera.eye(), camera.distance};
}

// The view through a scene camera; its scale is ignored.
detail::RenderView camera_view(const Scene& scene, const Object& camera, float aspect) {
    glm::mat4 world = scene.world_matrix(camera);
    for (int axis = 0; axis < 3; ++axis) {
        const float length = glm::length(glm::vec3(world[axis]));
        if (length > 0.0f) world[axis] /= length;
    }
    const Camera& lens = camera.camera;
    // How far away what it looks at is, so the sun's shadows there get their own sharp map as in the
    // orbit view: the camera's focus, else the middle of the scene along its view.
    const glm::vec3 eye(world[3]), forward = -glm::normalize(glm::vec3(world[2]));
    float focus = 0.0f;
    if (const Object* target = lens.focus_object != 0 ? scene.find(lens.focus_object) : nullptr) {
        focus = glm::dot(glm::vec3(scene.world_matrix(*target)[3]) - eye, forward);
    } else if (lens.focus_distance > 0.0f) {
        focus = lens.focus_distance;
    }
    if (!(focus > lens.clip_start)) {
        const Bounds bounds = scene.world_bounds();
        if (!bounds.empty) {
            focus = glm::dot(bounds.center() - eye, forward);
            if (!(focus > lens.clip_start)) focus = 0.5f * glm::length(bounds.size());
        }
    }
    return {glm::inverse(world), glm::perspective(vertical_fov(lens, aspect), aspect, lens.clip_start, lens.clip_end), eye,
            std::max(focus, 0.0f)};
}

// Longer than this for a frame is a computer that cannot keep up: a refresh and a half, 25 ms at least.
double slow_frame_seconds() {
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    const GLFWvidmode* mode = monitor != nullptr ? glfwGetVideoMode(monitor) : nullptr;
    return std::max(0.025, mode != nullptr && mode->refreshRate > 0 ? 1.5 / mode->refreshRate : 0.0);
}

constexpr double kStillAfter = 0.2;  // seconds without a movement until the view counts as still
constexpr int kSlowFrames = 3;       // slow frames in a row before the effects get lighter

// Everything a picture in the window depends on: the same again needs no drawing.
struct Drawn {
    std::uint64_t version = 0;
    glm::vec3 target{0.0f};
    glm::vec3 angles{0.0f};  // yaw, pitch, distance
    int width = 0;
    int height = 0;
    detail::Shading shading = detail::Shading::Solid;
    bool through_camera = false;
    bool playing = false;
    bool light = false;  // drawn with lighter effects, to be drawn again in full
    bool operator==(const Drawn&) const = default;
};

bool same_bounds(const Bounds& a, const Bounds& b) {
    return a.empty == b.empty && a.min == b.min && a.max == b.max;
}

// Multisampled off-screen framebuffer plus a single-sample one to resolve into.
class OffscreenTarget {
public:
    OffscreenTarget(int width, int height) : width_(width), height_(height) {
        try {
            gl::GenFramebuffers(1, &msaa_fbo_);
            gl::BindFramebuffer(gl::FRAMEBUFFER, msaa_fbo_);
            msaa_color_ = attach(gl::COLOR_ATTACHMENT0, gl::RGBA8, 4);
            msaa_depth_ = attach(gl::DEPTH_ATTACHMENT, gl::DEPTH_COMPONENT24, 4);
            check("multisampled");

            gl::GenFramebuffers(1, &resolve_fbo_);
            gl::BindFramebuffer(gl::FRAMEBUFFER, resolve_fbo_);
            resolve_color_ = attach(gl::COLOR_ATTACHMENT0, gl::RGBA8, 0);
            check("resolve");

            gl::BindFramebuffer(gl::FRAMEBUFFER, msaa_fbo_);
        } catch (...) {
            release();
            throw;
        }
    }
    ~OffscreenTarget() { release(); }
    OffscreenTarget(const OffscreenTarget&) = delete;
    OffscreenTarget& operator=(const OffscreenTarget&) = delete;

    // Resolves the multisampled image and returns RGB pixels, top row first.
    std::vector<std::uint8_t> read_rgb() {
        gl::BindFramebuffer(gl::READ_FRAMEBUFFER, msaa_fbo_);
        gl::BindFramebuffer(gl::DRAW_FRAMEBUFFER, resolve_fbo_);
        gl::BlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, gl::COLOR_BUFFER_BIT, gl::NEAREST);
        gl::BindFramebuffer(gl::READ_FRAMEBUFFER, resolve_fbo_);

        const std::size_t row = static_cast<std::size_t>(width_) * 3;
        std::vector<std::uint8_t> pixels(row * static_cast<std::size_t>(height_));
        gl::PixelStorei(gl::PACK_ALIGNMENT, 1);
        gl::ReadPixels(0, 0, width_, height_, gl::RGB, gl::UNSIGNED_BYTE, pixels.data());

        std::vector<std::uint8_t> flipped(pixels.size());  // OpenGL starts at the bottom row
        for (int y = 0; y < height_; ++y) {
            std::memcpy(flipped.data() + row * static_cast<std::size_t>(y),
                        pixels.data() + row * static_cast<std::size_t>(height_ - 1 - y), row);
        }
        return flipped;
    }

private:
    gl::GLuint attach(gl::GLenum attachment, gl::GLenum format, int samples) {
        gl::GLuint buffer = 0;
        gl::GenRenderbuffers(1, &buffer);
        gl::BindRenderbuffer(gl::RENDERBUFFER, buffer);
        if (samples > 0) {
            gl::RenderbufferStorageMultisample(gl::RENDERBUFFER, samples, format, width_, height_);
        } else {
            gl::RenderbufferStorage(gl::RENDERBUFFER, format, width_, height_);
        }
        gl::FramebufferRenderbuffer(gl::FRAMEBUFFER, attachment, gl::RENDERBUFFER, buffer);
        return buffer;
    }

    static void check(const char* which) {
        if (gl::CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) {
            throw std::runtime_error(std::string("could not create the ") + which + " off-screen framebuffer");
        }
    }

    void release() {
        gl::BindFramebuffer(gl::FRAMEBUFFER, 0);
        const gl::GLuint buffers[] = {msaa_color_, msaa_depth_, resolve_color_};
        gl::DeleteRenderbuffers(3, buffers);
        const gl::GLuint framebuffers[] = {msaa_fbo_, resolve_fbo_};
        gl::DeleteFramebuffers(2, framebuffers);
        msaa_color_ = msaa_depth_ = resolve_color_ = msaa_fbo_ = resolve_fbo_ = 0;
    }

    int width_;
    int height_;
    gl::GLuint msaa_fbo_ = 0;
    gl::GLuint msaa_color_ = 0;
    gl::GLuint msaa_depth_ = 0;
    gl::GLuint resolve_fbo_ = 0;
    gl::GLuint resolve_color_ = 0;
};

}  // namespace

bool parse_view_preset(std::string_view text, ViewPreset& preset) {
    static constexpr std::pair<std::string_view, ViewPreset> kNames[] = {
        {"current", ViewPreset::Current}, {"perspective", ViewPreset::Perspective},
        {"front", ViewPreset::Front},     {"back", ViewPreset::Back},
        {"left", ViewPreset::Left},       {"right", ViewPreset::Right},
        {"top", ViewPreset::Top},         {"bottom", ViewPreset::Bottom},
    };
    for (const auto& [name, value] : kNames) {
        if (name == text) {
            preset = value;
            return true;
        }
    }
    return false;
}

struct Viewer::Impl {
    explicit Impl(const ViewerOptions& opts) : options(opts), window(create_window(opts)) {
        glfwMakeContextCurrent(window.get());
        glfwSwapInterval(1);
        if (const char* missing = gl::load(&glfwGetProcAddress)) {
            throw std::runtime_error(std::string("OpenGL function not available: ") + missing);
        }
        glfwSetWindowUserPointer(window.get(), &input);
        glfwSetScrollCallback(window.get(), on_scroll);
        glfwSetMouseButtonCallback(window.get(), on_button);
        glfwSetKeyCallback(window.get(), on_key);
        glfwSetWindowRefreshCallback(window.get(), on_refresh);
        glfwSetFramebufferSizeCallback(window.get(), [](GLFWwindow* w, int, int) { on_refresh(w); });
        glfwGetCursorPos(window.get(), &input.last_x, &input.last_y);
        renderer = std::make_unique<detail::Renderer>();
    }

    ViewerOptions options;
    GlfwSession glfw;  // declared first: destroyed last
    WindowPtr window;
    std::unique_ptr<detail::Renderer> renderer;  // destroyed first, while the context exists
    detail::OrbitCamera camera;
    InputState input;
    bool follow_scene = true;  // reframe automatically until the user moves the camera
    bool through_camera = false;  // looking through the scene's active camera (C)
    Bounds last_bounds;
    std::optional<std::uint64_t> bounds_version;  // the scene last_bounds is of
    std::optional<glm::vec3> zoom_point;          // what the last scroll went toward, still under the cursor
    double zoom_x = 0.0;                          // where the cursor was then
    double zoom_y = 0.0;
    std::optional<Drawn> drawn;                   // what the window shows
    bool hidden = false;                          // minimized: nothing to draw
    double moved_at = -1.0;                       // glfwGetTime() when the view last moved
    int slow_frames = 0;                          // in a row, while the view moved

    // Whether something has come in that update() must act on. A button held without moving is nothing.
    bool input_waiting() const {
        GLFWwindow* w = window.get();
        if (input.scroll != 0.0 || input.redraw || input.frame_requested || input.camera_toggled || input.play_toggled ||
            input.shading_cycled || glfwWindowShouldClose(w) != 0 || is_hidden() != hidden) {
            return true;
        }
        if (!pressed(w, GLFW_MOUSE_BUTTON_LEFT) && !pressed(w, GLFW_MOUSE_BUTTON_MIDDLE) && !pressed(w, GLFW_MOUSE_BUTTON_RIGHT)) return false;
        double x = 0.0;
        double y = 0.0;
        glfwGetCursorPos(w, &x, &y);
        return x != input.last_x || y != input.last_y;
    }

    // Takes the window's events, sleeping up to `seconds` for something to do.
    void wait_for_input(double seconds) {
        const double until = glfwGetTime() + seconds;
        for (double left = seconds; left > 0.0; left = until - glfwGetTime()) {
            glfwWaitEventsTimeout(left);
            if (input_waiting()) return;
        }
    }

    bool is_hidden() const {
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window.get(), &width, &height);
        return width == 0 || height == 0 || glfwGetWindowAttrib(window.get(), GLFW_ICONIFIED) != 0;
    }
    detail::Shading shading = detail::Shading::Solid;  // Z: solid, wireframe, x-ray
    bool playing = false;       // looping the scene's animation (Space)
    double play_started = 0.0;  // glfwGetTime() when playback last started at time 0
};

Viewer::Viewer(const ViewerOptions& options) : impl_(std::make_unique<Impl>(options)) {}

Viewer::~Viewer() = default;

bool Viewer::visible() const {
    return impl_->options.visible;
}

bool Viewer::should_close() const {
    return glfwWindowShouldClose(impl_->window.get()) != 0;
}

void Viewer::set_title(const std::string& title) {
    glfwSetWindowTitle(impl_->window.get(), title.c_str());
}

std::string Viewer::renderer_name() const {
    const auto* version = reinterpret_cast<const char*>(gl::GetString(gl::VERSION));
    const auto* renderer = reinterpret_cast<const char*>(gl::GetString(gl::RENDERER));
    return std::string("OpenGL ") + (version ? version : "?") + " on " + (renderer ? renderer : "?");
}

bool Viewer::take_switch_request() {
    return std::exchange(impl_->input.switch_requested, false);
}

void Viewer::update(const Scene& scene, std::uint64_t version, double idle_seconds) {
    Impl& m = *impl_;
    GLFWwindow* w = m.window.get();
    glfwPollEvents();
    const bool due = !m.drawn || m.drawn->version != version || m.playing || m.input_waiting();
    if ((m.hidden && m.is_hidden()) || !due) {
        // After a light picture, look back soon: the full one follows when the view is still.
        m.wait_for_input(!m.hidden && m.drawn && m.drawn->light ? std::min(idle_seconds, 0.05) : idle_seconds);
    }

    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(w, &x, &y);
    const auto dx = static_cast<float>(x - m.input.last_x);
    const auto dy = static_cast<float>(y - m.input.last_y);
    m.input.last_x = x;
    m.input.last_y = y;
    m.hidden = m.is_hidden();
    if (m.hidden) return;  // minimized

    int win_width = 0;
    int win_height = 0;
    glfwGetWindowSize(w, &win_width, &win_height);
    const bool shift =
        glfwGetKey(w, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(w, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool pan_button = pressed(w, GLFW_MOUSE_BUTTON_LEFT) || pressed(w, GLFW_MOUSE_BUTTON_MIDDLE);
    const bool orbit_button = pressed(w, GLFW_MOUSE_BUTTON_RIGHT) || (pan_button && shift);
    const bool moving = dx != 0.0f || dy != 0.0f;
    if (m.input.camera_toggled) {
        m.input.camera_toggled = false;
        m.through_camera = !m.through_camera && scene.active_camera() != nullptr;
    }
    const bool from_camera = m.through_camera;
    if (m.through_camera && (((orbit_button || pan_button) && moving) || m.input.scroll != 0.0 || m.input.frame_requested)) {
        m.through_camera = false;  // touching the view takes it back from the camera
    }
    int fb_width = 0;
    int fb_height = 0;
    glfwGetFramebufferSize(w, &fb_width, &fb_height);
    if (orbit_button) {
        m.camera.orbit(dx, dy);
        m.follow_scene = m.follow_scene && !moving;
    } else if (pan_button) {
        m.camera.pan(dx, dy, static_cast<float>(win_height));
        m.follow_scene = m.follow_scene && !moving;
    }
    if (moving || x != m.zoom_x || y != m.zoom_y || m.bounds_version != version) m.zoom_point.reset();
    m.zoom_x = x;
    m.zoom_y = y;
    if (m.input.scroll != 0.0) {
        // Toward the surface under the cursor, or beside the objects what is there at the target's depth.
        // Scrolling on goes toward the same point: it stays under the cursor.
        const float across = static_cast<float>(x) / static_cast<float>(std::max(win_width, 1));
        const float down = static_cast<float>(y) / static_cast<float>(std::max(win_height, 1));
        const float aspect = aspect_of(fb_width, fb_height);
        if (from_camera || across < 0.0f || across > 1.0f || down < 0.0f || down > 1.0f) {
            m.zoom_point = m.camera.target;  // the cursor pointed at another picture, or at none
        } else if (!m.zoom_point) {
            m.zoom_point = m.renderer->surface_at(orbit_view(m.camera, aspect), fb_width, fb_height,
                                                  static_cast<int>(across * static_cast<float>(fb_width)),
                                                  static_cast<int>((1.0f - down) * static_cast<float>(fb_height)));
            if (!m.zoom_point) m.zoom_point = m.camera.point_at({2.0f * across - 1.0f, 1.0f - 2.0f * down}, aspect);
        }
        m.camera.zoom(static_cast<float>(m.input.scroll), *m.zoom_point);
        if (from_camera) m.zoom_point.reset();
        m.input.scroll = 0.0;
        m.follow_scene = false;
    }

    const Bounds bounds = m.bounds_version == version ? m.last_bounds : scene.world_bounds();
    m.bounds_version = version;
    const bool frame_now = m.input.frame_requested;
    if (frame_now) {
        m.input.frame_requested = false;
        m.follow_scene = true;
        m.zoom_point.reset();
    }
    if (m.follow_scene && (frame_now || !same_bounds(bounds, m.last_bounds)) && fb_height > 0) {
        m.camera.frame(bounds, aspect_of(fb_width, fb_height));
    }
    m.last_bounds = bounds;

    const float aspect = aspect_of(fb_width, fb_height);
    // Animation: show the scene's time, or loop through it while playing.
    const float end = scene.animation_end();
    if (m.input.play_toggled) {
        m.input.play_toggled = false;
        m.playing = !m.playing && end > 0.0f;
        m.play_started = glfwGetTime() - scene.time();
    }
    m.playing = m.playing && end > 0.0f;
    if (std::exchange(m.input.shading_cycled, false)) {
        m.shading = m.shading == detail::Shading::Solid       ? detail::Shading::Wireframe
                    : m.shading == detail::Shading::Wireframe ? detail::Shading::XRay
                                                              : detail::Shading::Solid;
    }
    m.through_camera = m.through_camera && scene.active_camera() != nullptr;

    Drawn next{version, m.camera.target, {m.camera.yaw, m.camera.pitch, m.camera.distance}, fb_width, fb_height,
               m.shading, m.through_camera, m.playing, false};
    const double now = glfwGetTime();
    if (m.playing || (m.drawn && (m.drawn->target != next.target || m.drawn->angles != next.angles))) m.moved_at = now;
    if (m.drawn && (m.drawn->version != version || m.drawn->width != fb_width || m.drawn->height != fb_height)) m.slow_frames = 0;
    const bool in_motion = m.moved_at >= 0.0 && now - m.moved_at < kStillAfter;
    next.light = in_motion && m.slow_frames >= kSlowFrames;
    if (!std::exchange(m.input.redraw, false) && !m.playing && m.drawn == next) return;  // the window shows it already

    std::optional<Scene> posed_scene;
    if (end > 0.0f) {
        const float time =
            m.playing ? static_cast<float>(std::fmod(glfwGetTime() - m.play_started, static_cast<double>(end))) : scene.time();
        posed_scene = posed(scene, time);
    }
    const Scene& shown = posed_scene ? *posed_scene : scene;

    gl::BindFramebuffer(gl::FRAMEBUFFER, 0);
    // Shadows are kept between pictures of the same scene, but not while its animation plays.
    const std::uint64_t scene_version = m.playing ? 0 : version + 1;
    const Object* camera = m.through_camera ? shown.active_camera() : nullptr;
    if (camera != nullptr) {
        m.renderer->draw(shown, camera_view(shown, *camera, aspect), fb_width, fb_height,
                         {.grid = false, .helpers = false, .shading = m.shading, .corner_shading = !next.light, .scene_version = scene_version});
    } else {
        m.renderer->draw(shown, orbit_view(m.camera, aspect), fb_width, fb_height,
                         {.shading = m.shading, .corner_shading = !next.light, .scene_version = scene_version});
    }
    glfwSwapBuffers(w);
    m.drawn = next;
    if (in_motion && !next.light) m.slow_frames = glfwGetTime() - now > slow_frame_seconds() ? m.slow_frames + 1 : 0;
}

std::vector<std::uint8_t> Viewer::capture_png(const Scene& rest_scene, const CaptureOptions& options, std::vector<std::uint8_t>* rgb) {
    std::vector<std::uint8_t> pixels = capture_rgb(rest_scene, options);
    std::vector<std::uint8_t> png = io::encode_png_rgb(std::clamp(options.width, 64, 2048), std::clamp(options.height, 64, 2048), pixels.data());
    if (rgb != nullptr) *rgb = std::move(pixels);
    return png;
}

std::vector<std::uint8_t> Viewer::capture_rgb(const Scene& rest_scene, const CaptureOptions& options) {
    Impl& m = *impl_;
    const Scene scene = posed(rest_scene, options.time.value_or(rest_scene.time()));
    const int width = std::clamp(options.width, 64, 2048);
    const int height = std::clamp(options.height, 64, 2048);

    OffscreenTarget target(width, height);
    const detail::Shading shading = options.shading == ViewShading::Wireframe ? detail::Shading::Wireframe
                                    : options.shading == ViewShading::XRay    ? detail::Shading::XRay
                                                                              : detail::Shading::Solid;
    const Object* scene_camera = options.camera ? scene.find(*options.camera) : nullptr;
    if (options.camera && (scene_camera == nullptr || scene_camera->type != ObjectType::Camera)) {
        throw std::invalid_argument("the capture camera is not a camera in this scene");
    }
    if (scene_camera != nullptr) {
        m.renderer->draw(scene, camera_view(scene, *scene_camera, aspect_of(width, height)), width, height,
                         {.grid = false, .helpers = false, .shading = shading});
    } else {
        detail::OrbitCamera camera = m.camera;
        if (options.view != ViewPreset::Current || !m.options.visible || options.focus) {
            // A hidden viewer has no camera of its own worth keeping: always frame the scene.
            camera.set_direction(options.view);
            camera.frame(options.focus ? *options.focus : scene.world_bounds(), aspect_of(width, height));
        }
        m.renderer->draw(scene, orbit_view(camera, aspect_of(width, height)), width, height, {.shading = shading});
    }
    return target.read_rgb();
}

}  // namespace shapeword
