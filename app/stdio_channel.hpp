#pragma once

#include <chrono>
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
    StdinLines();
    ~StdinLines();
    StdinLines(const StdinLines&) = delete;
    StdinLines& operator=(const StdinLines&) = delete;

    // Waits up to `timeout` for input, then returns every complete line received so far.
    std::vector<std::string> take(std::chrono::milliseconds timeout);

    // True once stdin has ended and every line has been taken.
    bool finished() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace shapeword::app
