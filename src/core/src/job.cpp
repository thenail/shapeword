#include "shapeword/core/job.hpp"

#include <algorithm>
#include <atomic>
#include <utility>

namespace shapeword::job {
namespace {

std::atomic<bool> stop{false};
Reporter report;
double part_from = 0.0;
double part_to = 1.0;

}  // namespace

void begin() { stop = false; }
void cancel() { stop = true; }
bool cancelled() { return stop.load(std::memory_order_relaxed); }

void check() {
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
