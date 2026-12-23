#include "stdio_channel.hpp"

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <iostream>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace shapeword::app {

void use_binary_stdio() {
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ios::sync_with_stdio(true);
}

void write_stdout_line(const std::string& line) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

struct StdinLines::State {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::string> lines;
    bool eof = false;
    std::mutex listening;  // held while on_line runs
    std::function<void(const std::string&)> on_line;
};

StdinLines::StdinLines(std::function<void(const std::string&)> on_line) : state_(std::make_shared<State>()) {
    state_->on_line = std::move(on_line);
    // The thread owns a reference to the state, so it may outlive this object safely.
    std::thread([state = state_] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            {
                std::lock_guard lock(state->listening);
                if (state->on_line) state->on_line(line);
            }
            std::lock_guard lock(state->mutex);
            state->lines.push_back(std::move(line));
            state->ready.notify_one();
        }
        std::lock_guard lock(state->mutex);
        state->eof = true;
        state->ready.notify_one();
    }).detach();  // blocked in getline at shutdown; the process exit ends it
}

StdinLines::~StdinLines() { stop_listening(); }

void StdinLines::stop_listening() {
    std::lock_guard lock(state_->listening);
    state_->on_line = nullptr;
}

std::vector<std::string> StdinLines::take(std::chrono::milliseconds timeout) {
    std::unique_lock lock(state_->mutex);
    if (timeout.count() > 0) {
        state_->ready.wait_for(lock, timeout, [&] { return !state_->lines.empty() || state_->eof; });
    }
    std::vector<std::string> result(std::make_move_iterator(state_->lines.begin()),
                                    std::make_move_iterator(state_->lines.end()));
    state_->lines.clear();
    return result;
}

bool StdinLines::finished() const {
    std::lock_guard lock(state_->mutex);
    return state_->eof && state_->lines.empty();
}

}  // namespace shapeword::app
