#include "render_queue.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#include "client_setup.hpp"
#include "live_link.hpp"
#include "presence.hpp"
#include "shapeword/core/job.hpp"
#include "shapeword/io/scene_file.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <appmodel.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace shapeword::app {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

constexpr std::size_t kMostWaiting = 100;
constexpr std::size_t kFinishedKept = 30;
constexpr int kMostInterruptions = 5;  // without a new frame in between: then something is wrong with it
constexpr std::uint64_t kHour = 3'600'000;

std::string utf8(const fs::path& path) { return path_text(path); }
fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::vector<std::uint8_t> read_bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Another process may replace the file at this moment: look again before giving up.
json read_json(const fs::path& file) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        const std::vector<std::uint8_t> bytes = read_bytes(file);
        json value = json::parse(bytes.begin(), bytes.end(), nullptr, false);
        if (value.is_object()) return value;
        std::error_code error;
        if (!fs::exists(file, error)) return nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return nullptr;
}

// Whole or not at all: written beside its place and moved there.
bool write_file(const fs::path& file, const void* data, std::size_t size) {
    fs::path beside = file;
    beside += ".new";
    {
        std::ofstream out(beside, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.close();
        if (!out) return false;
    }
    std::error_code error;
    for (int attempt = 0; attempt < 20; ++attempt) {
        fs::rename(beside, file, error);
        if (!error) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));  // on Windows not while somebody reads it
    }
    fs::remove(beside, error);
    return false;
}

bool write_json(const fs::path& file, const json& value) {
    const std::string text = value.dump(2, ' ', false, json::error_handler_t::replace);
    return write_file(file, text.data(), text.size());
}

std::string clock_text(std::uint64_t ms, const char* format = "%H:%M") {
    const auto seconds = static_cast<std::time_t>(ms / 1000);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char text[64];
    return std::strftime(text, sizeof text, format, &local) > 0 ? text : "";
}

// The next time the clock shows this, "22:00" or "7:30". Nothing if it is no time.
std::optional<std::uint64_t> next_time(const std::string& text, std::uint64_t now_ms) {
    if (text.size() < 4 || text.size() > 5 || text[text.size() - 3] != ':') return std::nullopt;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i != text.size() - 3 && (text[i] < '0' || text[i] > '9')) return std::nullopt;
    }
    const int hour = std::atoi(text.c_str()), minute = std::atoi(text.c_str() + text.size() - 2);
    if (hour > 23 || minute > 59) return std::nullopt;
    const auto seconds = static_cast<std::time_t>(now_ms / 1000);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    const bool tomorrow = local.tm_hour * 60 + local.tm_min >= hour * 60 + minute;
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_mday += tomorrow ? 1 : 0;
    local.tm_isdst = -1;
    const std::time_t then = std::mktime(&local);
    if (then == static_cast<std::time_t>(-1)) return std::nullopt;
    return static_cast<std::uint64_t>(then) * 1000;
}

std::string minutes_text(double minutes) {
    const long n = std::lround(minutes);
    return n == 1 ? "1 minute" : std::to_string(n) + " minutes";
}

double number(const json& from, const char* key, double fallback) {
    const auto it = from.find(key);
    return it != from.end() && it->is_number() ? it->get<double>() : fallback;
}

std::string text_of(const json& from, const char* key) {
    const auto it = from.find(key);
    return it != from.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::uint64_t time_of(const json& from, const char* key) {
    return static_cast<std::uint64_t>(std::clamp(number(from, key, 0.0), 0.0, 1e15));
}

int percent(double fraction) { return static_cast<int>(std::floor(std::clamp(fraction, 0.0, 1.0) * 100.0)); }

}  // namespace

Surroundings look_around() { return {seconds_unused(), on_battery(), now_ms()}; }

// ---- one render ----

std::string QueuedRender::status() const {
    const std::string known = text_of(state, "status");
    if (known == "done" || known == "failed" || known == "cancelled") return known;
    if (cancel_asked) return "cancelled";
    return known.empty() ? "waiting" : known;
}

bool QueuedRender::finished() const {
    const std::string s = status();
    return s == "done" || s == "failed" || s == "cancelled";
}

std::string QueuedRender::title() const {
    const auto frames = static_cast<long>(number(job, "frames", 1.0));
    const std::string name = text_of(job, "name");
    if (frames > 1) return name + ", " + std::to_string(frames) + " frames";
    return name + ", " + std::to_string(static_cast<long>(number(job, "width", 0.0))) + " x " + std::to_string(static_cast<long>(number(job, "height", 0.0)));
}

std::string QueuedRender::blocked_by(const Surroundings& now) const {
    if (const std::uint64_t after = time_of(job, "after_ms"); after > now.now_ms) return "waits until " + clock_text(after);
    const double minutes = number(job, "idle_minutes", 10.0);
    if (minutes <= 0.0) return {};
    if (now.battery) return "waits until the computer is plugged in";
    if (!now.unused_seconds) return "cannot tell whether somebody uses this computer";
    if (*now.unused_seconds < minutes * 60.0) return "waits until nobody has used the computer for " + minutes_text(minutes);
    return {};
}

std::string QueuedRender::waits_for(std::uint64_t now) const {
    const double minutes = number(job, "idle_minutes", 10.0);
    std::string text;
    if (const std::uint64_t after = time_of(job, "after_ms"); after > now) text = "waits until " + clock_text(after);
    if (minutes > 0.0) text += (text.empty() ? "waits until " : " and ") + std::string("nobody has used the computer for ") + minutes_text(minutes);
    return text.empty() ? "next in line" : text;
}

// ---- the queue on disk ----

fs::path RenderQueue::default_folder() {
#ifdef _WIN32
    const auto variable = [](const wchar_t* name) -> fs::path {
        std::wstring value(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
        value.resize(GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size())));
        return value;
    };
    if (const fs::path own = variable(L"SHAPEWORD_QUEUE"); !own.empty()) return own;
    const fs::path local = variable(L"LOCALAPPDATA");
    // From the Microsoft Store a new folder in there would become a private copy that nobody finds by this name:
    // then the package's own, which goes when the package does.
    UINT32 length = 0;
    if (!local.empty() && GetCurrentPackageFamilyName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER) {
        std::wstring family(length, L'\0');
        if (GetCurrentPackageFamilyName(&length, family.data()) == ERROR_SUCCESS) {
            family.resize(length > 0 ? length - 1 : 0);  // it counts the zero at the end
            return local / "Packages" / family / "LocalCache" / "Local" / "Shapeword" / "renders";
        }
    }
    if (!local.empty()) return local / "Shapeword" / "renders";
#else
    const auto variable = [](const char* name) -> fs::path {
        const char* value = std::getenv(name);
        return value != nullptr ? fs::path(value) : fs::path();
    };
    if (const fs::path own = variable("SHAPEWORD_QUEUE"); !own.empty()) return own;
    const fs::path home = variable("HOME");
#ifdef __APPLE__
    if (!home.empty()) return home / "Library" / "Application Support" / "Shapeword" / "renders";
#else
    if (const fs::path data = variable("XDG_DATA_HOME"); data.is_absolute()) return data / "shapeword" / "renders";
    if (!home.empty()) return home / ".local" / "share" / "shapeword" / "renders";
#endif
#endif
    std::error_code error;
    return fs::temp_directory_path(error) / "shapeword-renders";
}

RenderQueue::RenderQueue(fs::path folder) : folder_(std::move(folder)) {}

int RenderQueue::add(json job, const std::vector<std::uint8_t>& scene) const {
    const auto fail = [&](const std::string& why) { return std::runtime_error("the render queue in '" + utf8(folder_) + "' " + why); };
    std::error_code error;
    fs::create_directories(folder_, error);
    if (!fs::is_directory(folder_, error)) throw fail("cannot be made");
#ifndef _WIN32
    ::chmod(folder_.c_str(), 0700);  // scenes are nobody else's business
#endif
    const std::vector<QueuedRender> known = list();
    if (std::count_if(known.begin(), known.end(), [](const auto& r) { return !r.finished(); }) >= static_cast<std::ptrdiff_t>(kMostWaiting)) {
        throw fail("is full: " + std::to_string(kMostWaiting) + " renders wait already");
    }
    int id = 1;
    for (const auto& entry : fs::directory_iterator(folder_, error)) id = std::max(id, std::atoi(utf8(entry.path().filename()).c_str()) + 1);
    // Another session may take the number at the same moment: only one of the two makes the folder.
    while (!fs::create_directory(folder_ / std::to_string(id), error)) {
        if (error) throw fail("cannot be written to: " + error.message());
        ++id;
    }
    const fs::path own = folder_ / std::to_string(id);
    job["queued_ms"] = now_ms();
    if (!write_file(own / "scene.shapeword", scene.data(), scene.size()) || !write_json(own / "job.json", job)) {
        fs::remove_all(own, error);
        throw fail("cannot be written to; is the disk full?");
    }
    return id;
}

std::optional<QueuedRender> RenderQueue::find(int id) const {
    QueuedRender render;
    render.id = id;
    render.folder = folder_ / std::to_string(id);
    std::error_code error;
    if (id <= 0 || !fs::exists(render.folder / "job.json", error)) return std::nullopt;
    render.job = read_json(render.folder / "job.json");
    if (!render.job.is_object() || !render.job.contains("render") || !render.job["render"].is_object()) return std::nullopt;
    render.state = read_json(render.folder / "state.json");
    if (!render.state.is_object()) render.state = json::object();
    render.cancel_asked = fs::exists(render.folder / "cancel", error);
    return render;
}

std::vector<QueuedRender> RenderQueue::list() const {
    std::vector<int> ids;
    std::error_code error;
    for (auto it = fs::directory_iterator(folder_, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = utf8(it->path().filename());
        if (!name.empty() && name.size() < 10 && name.find_first_not_of("0123456789") == std::string::npos) ids.push_back(std::atoi(name.c_str()));
    }
    std::sort(ids.begin(), ids.end());
    std::vector<QueuedRender> out;
    for (const int id : ids) {
        if (auto render = find(id)) out.push_back(std::move(*render));
    }
    return out;
}

bool RenderQueue::waiting() const {
    const std::vector<QueuedRender> all = list();
    return std::any_of(all.begin(), all.end(), [](const auto& r) { return !r.finished(); });
}

bool RenderQueue::cancel(int id) const {
    const auto render = find(id);
    if (!render || render->finished()) return false;
    if (!write_file(render->folder / "cancel", "", 0)) throw std::runtime_error("render " + std::to_string(id) + " could not be cancelled: its folder cannot be written to");
    if (const auto held = lock()) tidy();  // no worker: nobody else would
    return true;
}

void RenderQueue::set_state(const QueuedRender& render, const json& state) const {
    json written = state;
    written["updated_ms"] = now_ms();
    if (!write_json(render.folder / "state.json", written)) std::fprintf(stderr, "shapeword: could not write the state of render %d\n", render.id);
}

void RenderQueue::tidy() const {
    std::vector<QueuedRender> all = list();
    std::erase_if(all, [](const auto& r) { return !r.finished(); });
    std::error_code error;
    for (std::size_t i = 0; i < all.size(); ++i) {
        fs::remove(all[i].folder / "scene.shapeword", error);
        if (all[i].status() == "cancelled") fs::remove_all(all[i].folder / "out", error);
        // Pictures that could not be moved to their place stay until the user takes them.
        const bool holds_pictures = fs::exists(all[i].folder / "out", error) && !fs::is_empty(all[i].folder / "out", error);
        if (i + kFinishedKept < all.size() && !holds_pictures) fs::remove_all(all[i].folder, error);
    }
}

struct RenderQueue::Lock {
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    ~Lock() {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
#else
    int file = -1;
    ~Lock() {
        if (file >= 0) ::close(file);
    }
#endif
    Lock() = default;
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

std::shared_ptr<RenderQueue::Lock> RenderQueue::lock() const {
    std::error_code error;
    if (!fs::is_directory(folder_, error)) return nullptr;
    auto held = std::make_shared<Lock>();
    // The system lets go of it whatever happens to the process.
#ifdef _WIN32
    held->file = CreateFileW((folder_ / "worker.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return held->file != INVALID_HANDLE_VALUE ? held : nullptr;
#else
    held->file = ::open((folder_ / "worker.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    return held->file >= 0 && ::flock(held->file, LOCK_EX | LOCK_NB) == 0 ? held : nullptr;
#endif
}

bool RenderQueue::worker_running() const {
    std::error_code error;
    if (!fs::exists(folder_ / "worker.lock", error)) return false;
    // Another process may be asking the same at this moment, and hold it for that long.
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (lock() != nullptr) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return true;
}

json RenderQueue::describe(std::uint64_t now) const {
    const bool running = worker_running();
    json renders = json::array();
    bool unfinished = false;
    for (const QueuedRender& r : list()) {
        const std::string status = r.status();
        json entry = {{"id", r.id}, {"name", text_of(r.job, "name")}, {"status", status}, {"size", {r.job.value("width", json()), r.job.value("height", json())}},
                      {"folder", text_of(r.job, "folder")}};
        const json files = r.job.value("files", json::array());
        if (files.size() == 1) entry["file"] = files.front();
        if (files.size() > 1) entry["files"] = {{"count", files.size()}, {"first", files.front()}, {"last", files.back()}};
        if (const auto frames = static_cast<int>(number(r.job, "frames", 1.0)); frames > 1) entry["frames"] = frames;
        if (!r.finished()) {
            unfinished = true;
            if (status == "waiting") entry["waits_for"] = r.waits_for(now);
            if (r.state.contains("progress")) entry["percent"] = percent(number(r.state, "progress", 0.0));
            for (const char* key : {"doing", "reason"}) {
                if (const std::string text = text_of(r.state, key); !text.empty() && status != "waiting") entry[key] = text;
            }
            if (!running && status != "waiting") entry["status"] = "interrupted";
        } else {
            for (const char* key : {"error", "note", "seconds", "samples", "device", "warnings"}) {
                if (r.state.contains(key)) entry[key] = r.state[key];
            }
            if (const std::uint64_t at = time_of(r.state, "finished_ms"); at > 0) entry["finished"] = clock_text(at, "%Y-%m-%d %H:%M");
        }
        renders.push_back(std::move(entry));
    }
    json out = {{"renders", renders}, {"worker_running", running}};
    if (renders.empty()) out["note"] = "nothing is queued";
    if (unfinished && !running) out["note"] = "nothing renders at the moment; it goes on when an AI app starts Shapeword or its window is opened";
    return out;
}

std::vector<std::string> RenderQueue::lines(std::uint64_t now, std::size_t most) const {
    std::vector<QueuedRender> all = list();
    std::erase_if(all, [&](const QueuedRender& r) {
        if (r.status() == "cancelled") return true;
        return r.finished() && time_of(r.state, "finished_ms") + 12 * kHour < now;
    });
    if (all.empty()) return {};
    // What is being done and what waits matter more than what is done.
    std::stable_partition(all.begin(), all.end(), [](const auto& r) { return !r.finished(); });
    const std::size_t left_out = all.size() > most ? all.size() - most : 0;
    all.resize(all.size() - left_out);
    std::vector<std::string> out;
    for (const QueuedRender& r : all) {
        const std::string status = r.status();
        const std::string share = std::to_string(percent(number(r.state, "progress", 0.0))) + "%";
        std::string line = r.title() + ": ";
        if (status == "waiting") line += r.waits_for(now) + (r.state.contains("progress") ? " (" + share + " done)" : "");
        else if (status == "rendering") line += "rendering, " + share;
        else if (status == "paused") line += "paused at " + share + ", " + text_of(r.state, "reason");
        else if (status == "failed") line += "failed: " + text_of(r.state, "error");
        else line += "done at " + clock_text(time_of(r.state, "finished_ms"));
        out.push_back(std::move(line));
    }
    if (left_out > 0) out.push_back("and " + std::to_string(left_out) + " more");
    return out;
}

// ---- the worker ----

namespace {

std::size_t pictures_in(const fs::path& folder) {
    std::error_code error;
    std::size_t count = 0;
    for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        if (it->path().extension() == ".png") ++count;
    }
    return count;
}

// Moves the pictures to where they were asked for. Returns what to tell when they could not all go there.
std::string deliver(const QueuedRender& render) {
    const fs::path from = render.folder / "out", to = from_utf8(text_of(render.job, "folder"));
    const std::string stay = "; the pictures are in '" + utf8(from) + "'";
    const bool overwrite = render.job.contains("overwrite") && render.job["overwrite"] == true;
    std::error_code error;
    fs::create_directories(to, error);
    if (!fs::is_directory(to, error)) return "the folder '" + utf8(to) + "' cannot be written to" + stay;
    std::vector<fs::path> names;
    for (const json& file : render.job.value("files", json::array())) {
        if (file.is_string()) names.push_back(from_utf8(file.get<std::string>()).filename());
    }
    if (!overwrite) {
        for (const fs::path& name : names) {
            if (fs::exists(to / name, error)) return "'" + utf8(to / name) + "' was made by something else in the meantime" + stay;
        }
    }
    for (const fs::path& name : names) {
        fs::rename(from / name, to / name, error);
        if (!error) continue;
        // On another drive, or open somewhere.
        fs::copy_file(from / name, to / name, fs::copy_options::overwrite_existing, error);
        if (error) return "'" + utf8(to / name) + "' could not be written (" + error.message() + "); what is left of the pictures is in '" + utf8(from) + "'";
        fs::remove(from / name, error);
    }
    fs::remove_all(from, error);  // empty, or with what an interrupted video left
    return {};
}

// Renders one, as far as it is let.
void render_one(const RenderQueue& queue, const QueuedRender& render, const WorkerOptions& options) {
    const fs::path out = render.folder / "out";
    std::error_code error;
    fs::create_directories(out, error);
    json state = render.state;
    const std::size_t had = pictures_in(out);
    // Left while it rendered: the computer was turned off, or this very render brings the program down.
    if (const std::string left = text_of(state, "status"); left == "rendering" || left == "paused") {
        const bool got_on = had > static_cast<std::size_t>(number(state, "pictures", 0.0));
        state["interruptions"] = got_on ? 1 : static_cast<int>(number(state, "interruptions", 0.0)) + 1;
    }
    state["pictures"] = had;
    const auto finish = [&](const char* status) {
        state["status"] = status;
        state["finished_ms"] = now_ms();
        for (const char* key : {"doing", "reason", "pictures", "interruptions"}) state.erase(key);
        queue.set_state(render, state);
    };
    if (number(state, "interruptions", 0.0) > kMostInterruptions) {
        state["error"] = "it was interrupted " + std::to_string(kMostInterruptions + 1) + " times without getting any further";
        return finish("failed");
    }
    state["status"] = "rendering";
    state.erase("reason");
    queue.set_state(render, state);

    CommandProcessor processor;
    processor.set_rendering(CommandProcessor::Rendering::Unattended);
    if (const CommandResult opened = processor.execute("open_scene", {{"path", utf8(render.folder / "scene.shapeword")}}); !opened.ok) {
        state["error"] = opened.data.value("error", std::string("its scene could not be read"));
        return finish("failed");
    }
    json args = render.job["render"];
    args["path"] = utf8(out / from_utf8(text_of(args, "path")).filename());
    args.erase("overwrite");
    if (args.contains("frame_start") || args.contains("frame_end")) args["skip_existing"] = true;  // those from before it was interrupted
    else args["overwrite"] = true;

    // While this thread renders, another looks who needs the computer, and writes how far it is.
    std::mutex mutex;
    std::condition_variable wake;
    bool over = false, asked = false, yielded = false;
    double progress = number(state, "progress", 0.0);
    std::string doing;
    job::begin();
    job::set_reporter([&](double fraction, const std::string& what) {
        const std::lock_guard lock(mutex);
        progress = fraction;
        if (!what.empty()) doing = what;
    });
    std::thread watch([&] {
        json written = state;
        bool awake = false;
        const auto stay_awake = [&](bool on) {
            if (on != awake && options.keep_awake) options.keep_awake(on);
            awake = on;
        };
        for (std::unique_lock lock(mutex); !over;) {
            json next = written;
            next["progress"] = progress;
            if (!doing.empty()) next["doing"] = doing;
            lock.unlock();
            const auto fresh = queue.find(render.id);
            const std::string reason = render.blocked_by(options.look());
            const bool cancelled = !fresh || fresh->cancel_asked;
            const bool leave = options.stop && options.stop();
            bool other = false;
            if (!reason.empty()) {
                // Another that need not wait goes first; the frames of this one so far are kept.
                const Surroundings now = options.look();
                const std::vector<QueuedRender> all = queue.list();
                other = std::any_of(all.begin(), all.end(), [&](const auto& r) { return r.id != render.id && !r.finished() && r.blocked_by(now).empty(); });
            }
            if (cancelled || leave || other) {
                {
                    const std::lock_guard again(mutex);
                    asked = cancelled;
                    yielded = !cancelled;
                }
                job::cancel();
                break;
            }
            if (reason.empty()) job::resume();
            else job::pause();
            stay_awake(reason.empty());
            next["status"] = reason.empty() ? "rendering" : "paused";
            if (reason.empty()) next.erase("reason");
            else next["reason"] = reason;
            if (next != written) {
                queue.set_state(render, next);
                written = std::move(next);
            }
            lock.lock();
            wake.wait_for(lock, options.look_every, [&] { return over; });
        }
        stay_awake(false);
    });
    CommandResult result = processor.execute("render_image", args);
    {
        const std::lock_guard lock(mutex);
        over = true;
    }
    wake.notify_all();
    watch.join();
    job::set_reporter({});
    job::begin();

    if (!result.ok && asked) return finish("cancelled");
    if (!result.ok && yielded) {
        state["status"] = "waiting";
        state.erase("reason");
        // A still picture starts over, an animation goes on after its last frame.
        const double frames = std::max(1.0, number(render.job, "frames", 1.0));
        state["progress"] = std::min(1.0, static_cast<double>(pictures_in(out)) / frames);
        if (state["progress"] == 0.0) state.erase("progress");
        return queue.set_state(render, state);
    }
    if (!result.ok) {
        state["error"] = result.data.value("error", std::string("it failed"));
        return finish("failed");
    }
    if (!result.images.empty()) write_file(render.folder / "preview.png", result.images.front().bytes.data(), result.images.front().bytes.size());
    for (const char* key : {"seconds", "samples", "device", "gpu_note", "denoiser", "warnings"}) {
        if (result.data.contains(key)) state[key] = result.data[key];
    }
    state["progress"] = 1.0;
    if (const std::string note = deliver(render); !note.empty()) state["note"] = note;
    finish("done");
}

}  // namespace

void work_off(const RenderQueue& queue, const WorkerOptions& options) {
    while (!(options.stop && options.stop())) {
        const std::vector<QueuedRender> all = queue.list();
        const Surroundings now = options.look();
        const QueuedRender* next = nullptr;
        bool any = false;
        for (const QueuedRender& r : all) {
            if (r.finished()) continue;
            any = true;
            if (next == nullptr && r.blocked_by(now).empty()) next = &r;
        }
        if (!any) return queue.tidy();
        if (next == nullptr) {
            std::this_thread::sleep_for(options.rest);
            continue;
        }
        try {
            render_one(queue, *next, options);
        } catch (const std::exception& e) {
            json state = next->state;
            state["status"] = "failed";
            state["error"] = e.what();
            state["finished_ms"] = now_ms();
            queue.set_state(*next, state);
        }
        queue.tidy();
    }
}

int run_render_worker() {
    const RenderQueue queue(RenderQueue::default_folder());
    std::error_code error;
    // Away from the project's folder, so that it can be moved or deleted meanwhile.
    fs::current_path(queue.folder(), error);
    if (error) return 0;  // no queue
    for (int attempt = 0; attempt < 30 && queue.waiting(); ++attempt) {
        if (const auto held = queue.lock()) {
            yield_to_others();
#ifdef _WIN32
            std::FILE* log = nullptr;
            _wfreopen_s(&log, L"worker.log", L"w", stderr);
#else
            [[maybe_unused]] std::FILE* log = std::freopen("worker.log", "w", stderr);
#endif
            WorkerOptions options;
            options.keep_awake = keep_awake;
#ifdef __linux__
            options.look_every = std::chrono::milliseconds(2000);  // under GNOME each look starts a program
#endif
            work_off(queue, options);
            attempt = -1;  // one more look: something may have been queued just as this ended
            continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));  // another worker, perhaps about to end
    }
    return 0;
}

void start_render_worker(const RenderQueue& queue) {
    if (!queue.waiting() || queue.worker_running()) return;
    if (!start_detached(executable_path(), {"--render-queue"})) std::fprintf(stderr, "[shapeword] the render queue could not be started\n");
}

// ---- the tools ----

namespace {

CommandResult check_render(CommandProcessor& processor, const json& args) {
    const CommandProcessor::Rendering before = processor.rendering();
    processor.set_rendering(CommandProcessor::Rendering::Check);
    CommandResult plan = processor.execute("render_image", args);  // reports what goes wrong, never throws
    processor.set_rendering(before);
    return plan;
}

}  // namespace

void add_queue_commands(CommandProcessor& processor, const RenderQueue& queue, std::function<void()> start, std::function<Surroundings()> look) {
    CommandSpec c;
    c.name = "queue_render";
    c.description =
        "Queue a render to be made when nobody uses the computer: large pictures, many samples and animations, for \"render this tonight\". "
        "Keeps a copy of the scene as it is now, so the work can go on, and returns at once. By default it starts when keyboard and mouse have rested for "
        "10 minutes and the computer is plugged in, pauses as soon as somebody is back, and goes on when they leave again; the AI app may be "
        "closed. 'render' takes render_image's arguments with a 'path' to save to; max_seconds may be up to 36000 here (default 3600, for each "
        "picture) and device is auto unless given (cpu with now). Look at a small render_image first: a mistake shows only in the morning. "
        "See how far it is, the finished picture, or stop it with render_queue. The computer must stay on (the queue keeps it from falling asleep only while it "
        "renders); after a restart it goes on when an AI app starts Shapeword or its window is opened.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "render": {"type": "object", "description": "render_image's arguments, such as {\"path\": \"renders/final.png\", \"width\": 3840, \"height\": 2160, \"samples\": 512} or {\"path\": \"renders/walk_####.png\", \"frame_start\": 0, \"frame_end\": 239, \"video\": true}."},
            "name": {"type": "string", "description": "What to call it in the list. Default: the file's name."},
            "when": {"type": "string", "enum": ["unused", "now"], "description": "unused (default): while nobody uses the computer. now: at once, in the background, also while it is used and on battery."},
            "unused_minutes": {"type": "number", "minimum": 1, "maximum": 240, "description": "How long nobody must have touched keyboard and mouse. Default 10."},
            "after": {"type": "string", "description": "Not before this time of day on the user's clock, \"22:00\"."}
        },
        "required": ["render"],
        "additionalProperties": false
    })");
    c.read_only = true;
    c.run = [&processor, &queue, start = std::move(start), look](Scene& scene, const json& args) {
        const std::string when = args.contains("when") ? text_of(args, "when") : "unused";
        if (when != "unused" && when != "now") throw std::invalid_argument("'when' must be unused or now");
        double minutes = number(args, "unused_minutes", 10.0);
        if (!(minutes >= 1.0 && minutes <= 240.0)) throw std::invalid_argument("'unused_minutes' must be between 1 and 240");
        const Surroundings now = look();
        if (when == "now") {
            if (args.contains("unused_minutes")) throw std::invalid_argument("'unused_minutes' does not go with when: now");
            minutes = 0.0;
        } else if (!now.unused_seconds) {
            throw std::invalid_argument("this computer does not tell whether somebody uses it (on Linux it takes X11 or GNOME): give when: \"now\", with 'after' such as \"22:00\" for the night");
        }
        std::uint64_t after = 0;
        if (args.contains("after")) {
            const auto at = next_time(text_of(args, "after"), now.now_ms);
            if (!at) throw std::invalid_argument("'after' must be a time of day such as \"22:00\"");
            after = *at;
        }
        if (!args.contains("render") || !args["render"].is_object()) throw std::invalid_argument("'render' must be an object with render_image's arguments");
        json render = args["render"];
        if (render.contains("skip_existing")) throw std::invalid_argument("'skip_existing' does not go with a queued render: it keeps its own frames when it is interrupted");
        if (!render.contains("max_seconds")) render["max_seconds"] = 3600;
        if (!render.contains("device")) render["device"] = when == "now" ? "cpu" : "auto";

        // What render_image has to say about its arguments and about the scene, it says now, not in the night.
        const CommandResult plan = check_render(processor, render);
        if (!plan.ok) return plan;
        // Two renders must not write the same files.
        const json files = plan.data["files"];
        int ahead = 0;
        for (const QueuedRender& r : queue.list()) {
            if (r.finished()) continue;
            ++ahead;
            if (text_of(r.job, "folder") != text_of(plan.data, "folder")) continue;
            for (const json& file : r.job.value("files", json::array())) {
                if (std::find(files.begin(), files.end(), file) != files.end()) {
                    throw std::invalid_argument("render " + std::to_string(r.id) + " in the queue already writes '" + file.get<std::string>() + "' there: give another path, or cancel that one with render_queue");
                }
            }
        }
        std::string name = text_of(args, "name");
        if (name.empty()) name = utf8(from_utf8(text_of(render, "path")).stem());
        name.erase(std::remove(name.begin(), name.end(), '#'), name.end());
        while (!name.empty() && (name.back() == '_' || name.back() == '-' || name.back() == ' ')) name.pop_back();
        if (name.empty()) name = "Render";
        if (name.size() > 80) throw std::invalid_argument("'name' is too long: 80 characters at most");
        const json job = {{"name", name}, {"render", render}, {"idle_minutes", minutes}, {"after_ms", after}, {"frames", plan.data["frames"]},
                          {"width", plan.data["width"]}, {"height", plan.data["height"]}, {"folder", plan.data["folder"]}, {"files", files},
                          {"overwrite", plan.data["overwrite"]}};
        const int id = queue.add(job, io::save_scene(scene, "Shapeword"));
        if (start) start();
        QueuedRender queued;
        queued.job = job;
        json result = {{"queued", id}, {"name", name}, {"ahead", ahead}, {"folder", plan.data["folder"]}, {"file", files.front()}, {"starts", queued.waits_for(now.now_ms)}};
        if (files.size() > 1) result["files"] = files.size();
        if (plan.data.contains("warnings")) result["warnings"] = plan.data["warnings"];
        return CommandResult::success(result);
    };
    processor.add(std::move(c));

    CommandSpec q;
    q.name = "render_queue";
    q.description =
        "The renders queued with queue_render: which wait and for what, how far the one being made is, and which are done and where they are. "
        "'show' returns a finished one's picture (an animation's contact sheet); 'cancel' stops one or all that are not finished. "
        "The user sees the same list in the Shapeword window.";
    q.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "show": {"type": "integer", "minimum": 1, "description": "The number of a finished render, to look at it."},
            "cancel": {"description": "The number of a render to stop and take out, or \"all\"."}
        },
        "additionalProperties": false
    })");
    q.read_only = true;
    q.run = [&queue](Scene&, const json& args) {
        CommandResult result = CommandResult::success(json::object());
        json cancelled = json::array();
        if (args.contains("cancel")) {
            const json& which = args["cancel"];
            if (which.is_number_integer()) {
                const int id = which.get<int>();
                if (!queue.find(id)) throw std::invalid_argument("there is no render " + std::to_string(id) + " in the queue");
                if (!queue.cancel(id)) throw std::invalid_argument("render " + std::to_string(id) + " is finished already");
                cancelled.push_back(id);
            } else if (which == "all") {
                for (const QueuedRender& r : queue.list()) {
                    if (queue.cancel(r.id)) cancelled.push_back(r.id);
                }
            } else {
                throw std::invalid_argument("'cancel' must be a render's number or \"all\"");
            }
        }
        std::optional<ImageResult> picture;
        if (args.contains("show")) {
            if (!args["show"].is_number_integer()) throw std::invalid_argument("'show' must be a render's number");
            const int id = args["show"].get<int>();
            const auto render = queue.find(id);
            if (!render) throw std::invalid_argument("there is no render " + std::to_string(id) + " in the queue");
            if (render->status() != "done") throw std::invalid_argument("render " + std::to_string(id) + " has no picture to show: it is " + render->status());
            std::vector<std::uint8_t> png = read_bytes(render->folder / "preview.png");
            if (png.empty()) throw std::invalid_argument("the picture of render " + std::to_string(id) + " is no longer there; its files are in '" + text_of(render->job, "folder") + "'");
            picture = ImageResult{"image/png", std::move(png)};
        }
        result.data = queue.describe(now_ms());
        if (!cancelled.empty()) result.data["cancelled"] = cancelled;
        if (picture) result.images.push_back(std::move(*picture));
        return result;
    };
    processor.add(std::move(q));
}

}  // namespace shapeword::app
