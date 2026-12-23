#pragma once

// Long work that can be stopped and says how far it is: a render, a cloth simulation, a pile falling.
// One job runs at a time, on the thread that runs commands. Any thread may cancel it.

#include <functional>
#include <stdexcept>
#include <string>

namespace shapeword::job {

// Thrown by check() once the job was cancelled.
class Cancelled : public std::runtime_error {
public:
    Cancelled() : std::runtime_error("cancelled: the work was stopped, and the scene is as it was before") {}
};

// A new job starts: forgets an earlier cancel().
void begin();
// Asks the running job to stop soon. From any thread.
void cancel();
// Whether it was asked to. Cheap, from any thread: worker threads leave their loops with it.
bool cancelled();
// Throws Cancelled when it was asked to. On the job's own thread only.
void check();

// Who hears how far the job is (0 to 1, and what is being done); empty for nobody. Set it, and report
// progress, on the job's own thread.
using Reporter = std::function<void(double fraction, const std::string& what)>;
void set_reporter(Reporter reporter);
void progress(double fraction, const std::string& what = {});

// While it lives, progress from 0 to 1 counts as `from` to `to` of what is around it: a frame of an animation.
class Part {
public:
    Part(double from, double to);
    ~Part();
    Part(const Part&) = delete;
    Part& operator=(const Part&) = delete;

private:
    double from_;
    double to_;
};

}  // namespace shapeword::job
