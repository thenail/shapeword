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
    double scroll = 0.0;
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
        glfwSetKeyCallback(window.get(), on_key);
        glfwGetCursorPos(window.get(), &last_x, &last_y);
        renderer = std::make_unique<detail::Renderer>();
    }

    ViewerOptions options;
    GlfwSession glfw;  // declared first: destroyed last
    WindowPtr window;
    std::unique_ptr<detail::Renderer> renderer;  // destroyed first, while the context exists
    detail::OrbitCamera camera;
    InputState input;
    double last_x = 0.0;
    double last_y = 0.0;
    bool follow_scene = true;  // reframe automatically until the user moves the camera
    bool through_camera = false;  // looking through the scene's active camera (C)
    Bounds last_bounds;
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

void Viewer::update(const Scene& scene) {
    Impl& m = *impl_;
    GLFWwindow* w = m.window.get();
    glfwPollEvents();

    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(w, &x, &y);
    const auto dx = static_cast<float>(x - m.last_x);
    const auto dy = static_cast<float>(y - m.last_y);
    m.last_x = x;
    m.last_y = y;

    int win_width = 0;
    int win_height = 0;
    glfwGetWindowSize(w, &win_width, &win_height);
    const bool shift =
        glfwGetKey(w, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(w, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool orbit_button = pressed(w, GLFW_MOUSE_BUTTON_LEFT) || pressed(w, GLFW_MOUSE_BUTTON_MIDDLE);
    const bool moving = dx != 0.0f || dy != 0.0f;
    if (m.input.camera_toggled) {
        m.input.camera_toggled = false;
        m.through_camera = !m.through_camera && scene.active_camera() != nullptr;
    }
    if (m.through_camera && ((orbit_button && moving) || m.input.scroll != 0.0 || m.input.frame_requested)) {
        m.through_camera = false;  // touching the view takes it back from the camera
    }
    if (pressed(w, GLFW_MOUSE_BUTTON_RIGHT) || (orbit_button && shift)) {
        m.camera.pan(dx, dy, static_cast<float>(win_height));
        m.follow_scene = m.follow_scene && !moving;
    } else if (orbit_button) {
        m.camera.orbit(dx, dy);
        m.follow_scene = m.follow_scene && !moving;
    }
    if (m.input.scroll != 0.0) {
        m.camera.zoom(static_cast<float>(m.input.scroll));
        m.input.scroll = 0.0;
        m.follow_scene = false;
    }

    int fb_width = 0;
    int fb_height = 0;
    glfwGetFramebufferSize(w, &fb_width, &fb_height);
    const Bounds bounds = scene.world_bounds();
    const bool frame_now = m.input.frame_requested;
    if (frame_now) {
        m.input.frame_requested = false;
        m.follow_scene = true;
    }
    if (m.follow_scene && (frame_now || !same_bounds(bounds, m.last_bounds)) && fb_height > 0) {
        m.camera.frame(bounds, aspect_of(fb_width, fb_height));
    }
    m.last_bounds = bounds;

    if (fb_width == 0 || fb_height == 0) {
        return;  // minimized
    }
    gl::BindFramebuffer(gl::FRAMEBUFFER, 0);
    const float aspect = aspect_of(fb_width, fb_height);
    // Animation: show the scene's time, or loop through it while playing.
    const float end = scene.animation_end();
    if (m.input.play_toggled) {
        m.input.play_toggled = false;
        m.playing = !m.playing && end > 0.0f;
        m.play_started = glfwGetTime() - scene.time();
    }
    m.playing = m.playing && end > 0.0f;
    std::optional<Scene> posed_scene;
    if (end > 0.0f) {
        const float time =
            m.playing ? static_cast<float>(std::fmod(glfwGetTime() - m.play_started, static_cast<double>(end))) : scene.time();
        posed_scene = posed(scene, time);
    }
    const Scene& shown = posed_scene ? *posed_scene : scene;

    if (std::exchange(m.input.shading_cycled, false)) {
        m.shading = m.shading == detail::Shading::Solid       ? detail::Shading::Wireframe
                    : m.shading == detail::Shading::Wireframe ? detail::Shading::XRay
                                                              : detail::Shading::Solid;
    }
    const Object* camera = m.through_camera ? shown.active_camera() : nullptr;
    m.through_camera = camera != nullptr;
    if (camera != nullptr) {
        m.renderer->draw(shown, camera_view(shown, *camera, aspect), fb_width, fb_height, {.grid = false, .helpers = false, .shading = m.shading});
    } else {
        m.renderer->draw(shown, orbit_view(m.camera, aspect), fb_width, fb_height, {.shading = m.shading});
    }
    glfwSwapBuffers(w);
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
