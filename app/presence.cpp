#include "presence.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#elif !defined(__EMSCRIPTEN__)
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/ps/IOPowerSources.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace shapeword::app {

#ifdef _WIN32

namespace {

// A program fills the screen: people watch films without touching anything.
bool screen_filled() {
    QUERY_USER_NOTIFICATION_STATE state{};
    if (FAILED(SHQueryUserNotificationState(&state))) return false;
    return state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE;
}

}  // namespace

std::optional<double> seconds_unused() {
    LASTINPUTINFO last{};
    last.cbSize = sizeof last;
    if (!GetLastInputInfo(&last)) return std::nullopt;
    const double seconds = static_cast<double>(GetTickCount() - last.dwTime) / 1000.0;  // right across the 49-day wrap
    return seconds < 3.0 * 3600.0 && screen_filled() ? 0.0 : seconds;
}

bool on_battery() {
    SYSTEM_POWER_STATUS power{};
    return GetSystemPowerStatus(&power) && power.ACLineStatus == 0;
}

void keep_awake(bool on) {
    SetThreadExecutionState(on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
}

void yield_to_others() {
    SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
}

bool start_detached(const std::filesystem::path& program, const std::vector<std::string>& args) {
    std::wstring line = L"\"" + program.wstring() + L"\"";
    for (const std::string& arg : args) line += L" " + std::wstring(arg.begin(), arg.end());  // our own options: plain ASCII
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    constexpr DWORD kFlags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | IDLE_PRIORITY_CLASS;
    // An AI app may end what it started, with all that started from there; where it allows it, this gets away.
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, kFlags | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &startup, &process) &&
        !CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, kFlags, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

#elif defined(__EMSCRIPTEN__)

// The tests are built for the browser too, where there is no such thing.
std::optional<double> seconds_unused() { return std::nullopt; }
bool on_battery() { return false; }
void keep_awake(bool) {}
void yield_to_others() {}
bool start_detached(const std::filesystem::path&, const std::vector<std::string>&) { return false; }

#else

namespace {

// A program that runs as long as keep_awake is on.
pid_t awake_helper = -1;

void run_awake_helper() {
    const std::string self = std::to_string(static_cast<long>(::getpid()));
#ifdef __APPLE__
    const std::vector<std::string> words = {"caffeinate", "-i", "-w", self};
#else
    // Holds the lock until this process ends or it is stopped.
    const std::string until = "--pid=" + self;
    const std::vector<std::string> words = {"systemd-inhibit", "--what=idle", "--who=Shapeword", "--why=Rendering", "tail", until, "-f", "/dev/null"};
#endif
    std::vector<char*> argv;
    for (const std::string& word : words) argv.push_back(const_cast<char*>(word.c_str()));
    argv.push_back(nullptr);
    const pid_t child = ::fork();
    if (child == 0) {
        ::setpgid(0, 0);
        if (const int nothing = ::open("/dev/null", O_RDWR); nothing >= 0) {
            for (const int fd : {0, 1, 2}) ::dup2(nothing, fd);
        }
        ::execvp(argv[0], argv.data());
        ::_exit(127);  // not installed: the computer may fall asleep
    }
    if (child > 0) {
        ::setpgid(child, child);
        awake_helper = child;
    }
}

#ifndef __APPLE__

std::string output_of(const char* command) {
    std::string text;
    if (FILE* pipe = ::popen(command, "r")) {
        char buffer[256];
        while (std::fgets(buffer, sizeof buffer, pipe) != nullptr) text += buffer;
        ::pclose(pipe);
    }
    return text;
}

// GNOME tells it on X11 and Wayland alike: "(uint64 5021,)", in milliseconds.
std::optional<double> gnome_unused() {
    const std::string text = output_of(
        "gdbus call --session --timeout 2 --dest org.gnome.Mutter.IdleMonitor --object-path /org/gnome/Mutter/IdleMonitor/Core "
        "--method org.gnome.Mutter.IdleMonitor.GetIdletime 2>/dev/null");
    const std::size_t at = text.find("uint64 ");
    if (at == std::string::npos) return std::nullopt;
    return std::strtod(text.c_str() + at + 7, nullptr) / 1000.0;
}

// The X server's screen saver extension, if its library is there. Under Wayland it would only see part of the input.
std::optional<double> x11_unused() {
    if (std::getenv("DISPLAY") == nullptr || std::getenv("WAYLAND_DISPLAY") != nullptr) return std::nullopt;
    struct Info {  // XScreenSaverInfo
        unsigned long window;
        int state;
        int kind;
        unsigned long til_or_since;
        unsigned long idle;
        unsigned long event_mask;
    };
    static void* const x11 = ::dlopen("libX11.so.6", RTLD_NOW);
    static void* const xss = ::dlopen("libXss.so.1", RTLD_NOW);
    if (x11 == nullptr || xss == nullptr) return std::nullopt;
    static const auto open = reinterpret_cast<void* (*)(const char*)>(::dlsym(x11, "XOpenDisplay"));
    static const auto root = reinterpret_cast<unsigned long (*)(void*)>(::dlsym(x11, "XDefaultRootWindow"));
    static const auto extension = reinterpret_cast<int (*)(void*, int*, int*)>(::dlsym(xss, "XScreenSaverQueryExtension"));
    static const auto query = reinterpret_cast<int (*)(void*, unsigned long, Info*)>(::dlsym(xss, "XScreenSaverQueryInfo"));
    if (open == nullptr || root == nullptr || extension == nullptr || query == nullptr) return std::nullopt;
    static void* const display = open(nullptr);
    int first_event = 0, first_error = 0;
    if (display == nullptr || extension(display, &first_event, &first_error) == 0) return std::nullopt;
    Info info{};
    if (query(display, root(display), &info) == 0) return std::nullopt;
    return static_cast<double>(info.idle) / 1000.0;
}

#endif

}  // namespace

#ifdef __APPLE__

std::optional<double> seconds_unused() {
    const double seconds = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
    if (!(seconds >= 0.0)) return std::nullopt;
    return seconds;
}

bool on_battery() {
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (info == nullptr) return false;
    const CFStringRef kind = IOPSGetProvidingPowerSourceType(info);
    const bool battery = kind != nullptr && CFStringCompare(kind, CFSTR("Battery Power"), 0) == kCFCompareEqualTo;
    CFRelease(info);
    return battery;
}

#else

std::optional<double> seconds_unused() {
    if (const auto x11 = x11_unused()) return x11;
    return gnome_unused();
}

bool on_battery() {
    std::error_code error;
    bool battery = false;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", error)) {
        std::string type, online, status;
        std::ifstream(entry.path() / "type") >> type;
        std::ifstream(entry.path() / "online") >> online;
        std::ifstream(entry.path() / "status") >> status;
        if ((type == "Mains" || type == "USB") && online == "1") return false;
        battery = battery || (type == "Battery" && status == "Discharging");
    }
    return battery;
}

#endif

void keep_awake(bool on) {
    if (on && awake_helper < 0) run_awake_helper();
    if (!on && awake_helper > 0) {
        ::kill(-awake_helper, SIGTERM);
        ::waitpid(awake_helper, nullptr, 0);
        awake_helper = -1;
    }
}

void yield_to_others() {
    [[maybe_unused]] const int now = ::nice(19);
}

bool start_detached(const std::filesystem::path& program, const std::vector<std::string>& args) {
    // All memory first: between fork and exec only plain system calls are safe.
    std::vector<std::string> words = {program.string()};
    words.insert(words.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (std::string& word : words) argv.push_back(word.data());
    argv.push_back(nullptr);
    const long most = std::min(::sysconf(_SC_OPEN_MAX), 4096L);
    const pid_t child = ::fork();
    if (child < 0) return false;
    if (child == 0) {
        // Twice, so that it belongs to nobody here.
        ::setsid();
        if (::fork() != 0) ::_exit(0);
        if (const int nothing = ::open("/dev/null", O_RDWR); nothing >= 0) {
            for (const int fd : {0, 1, 2}) ::dup2(nothing, fd);
        }
        for (int fd = 3; fd < most; ++fd) ::close(fd);  // the pipes to the AI app above all
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::waitpid(child, nullptr, 0);
    return true;
}

#endif

}  // namespace shapeword::app
