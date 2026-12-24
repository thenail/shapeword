#include "shapeword/core/job.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>

namespace shapeword::job {
namespace {

std::atomic<bool> stop{false};
Reporter report;
double part_from = 0.0;
double part_to = 1.0;

std::mutex pause_mutex;
std::condition_variable pause_over;
std::atomic<bool> on_hold{false};
std::chrono::steady_clock::time_point held_at;
double held_seconds = 0.0;  // in pauses that are over

double seconds_since(std::chrono::steady_clock::time_point then) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - then).count();
}

}  // namespace

void begin() {
    {
        const std::lock_guard lock(pause_mutex);
        stop = false;
        on_hold = false;
        held_seconds = 0.0;
    }
    pause_over.notify_all();
}

void cancel() {
    {
        const std::lock_guard lock(pause_mutex);  // so that no thread misses it on its way into the wait
        stop = true;
    }
    pause_over.notify_all();
}
bool cancelled() { return stop.load(std::memory_order_relaxed); }

void pause() {
    const std::lock_guard lock(pause_mutex);
    if (on_hold) return;
    held_at = std::chrono::steady_clock::now();
    on_hold = true;
}

void resume() {
    {
        const std::lock_guard lock(pause_mutex);
        if (!on_hold) return;
        held_seconds += seconds_since(held_at);
        on_hold = false;
    }
    pause_over.notify_all();
}

bool paused() { return on_hold.load(std::memory_order_relaxed); }

void wait_while_paused() {
    if (!paused()) return;
    std::unique_lock lock(pause_mutex);
    pause_over.wait(lock, [] { return !on_hold || stop; });
}

double paused_seconds() {
    const std::lock_guard lock(pause_mutex);
    return held_seconds + (on_hold ? seconds_since(held_at) : 0.0);
}

void check() {
    wait_while_paused();
    if (cancelled()) throw Cancelled();
}

void set_reporter(Reporter reporter) { report = std::move(reporter); }

void progress(double fraction, const std::string& what) {
    if (report) report(part_from + (part_to - part_from) * std::clamp(fraction, 0.0, 1.0), what);
}

Part::Part(double from, double to) : from_(part_from), to_(part_to) {
    const double size = part_to - part_from;
    part_to = part_from + size * std::clamp(to, 0.0, 1.0);
    part_from += size * std::clamp(from, 0.0, 1.0);
}

Part::~Part() {
    part_from = from_;
    part_to = to_;
}

}  // namespace shapeword::job
