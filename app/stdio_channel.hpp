#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace shapeword::app {

// Puts stdin and stdout in binary mode so line endings and UTF-8 pass through untouched.
void use_binary_stdio();

// Writes one line to stdout and flushes it. stdout carries only protocol messages;
// everything else must go to stderr.
void write_stdout_line(const std::string& line);

// Reads stdin line by line on a background thread, so the main thread can keep drawing.
class StdinLines {
public:
    // `on_line` sees every line as it arrives, on the reading thread, also while the main thread is busy.
    // What it uses must live until the process ends or stop_listening() is called.
    explicit StdinLines(std::function<void(const std::string&)> on_line = {});
    ~StdinLines();
    StdinLines(const StdinLines&) = delete;
    StdinLines& operator=(const StdinLines&) = delete;

    // Waits up to `timeout` for input, then returns every complete line received so far.
    std::vector<std::string> take(std::chrono::milliseconds timeout);

    // After this `on_line` is not called again.
    void stop_listening();

    // True once stdin has ended and every line has been taken.
    bool finished() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace shapeword::app
