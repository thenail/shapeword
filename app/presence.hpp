#pragma once

// What the render queue must know about the computer and ask of it: whether somebody uses it, whether it
// runs on its battery, that it does not fall asleep in the middle, and a process of its own.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace shapeword::app {

// Seconds since the keyboard or the mouse was last touched. Nothing where that cannot be told (Linux without
// X11 or GNOME). A program that fills the screen (a film, a game, a presentation) counts as use for three hours.
std::optional<double> seconds_unused();

// Whether it runs on its battery now. False for a computer without one.
bool on_battery();

// Keeps the computer from falling asleep by itself, or stops doing so. The screen may turn off. Call it from one
// thread; it ends with that thread or the process at the latest.
void keep_awake(bool on);

// This process gets the processor only when nothing else wants it.
void yield_to_others();

// Starts a program that outlives this one: no console, no shared input or output. False if it did not start.
bool start_detached(const std::filesystem::path& program, const std::vector<std::string>& args);

}  // namespace shapeword::app
