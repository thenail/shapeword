#include "client_setup.hpp"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <appmodel.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace shapeword::app {

using nlohmann::json;

namespace {

constexpr const char* kServerName = "shapeword";

std::string utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return {s.begin(), s.end()};
}

std::filesystem::path environment_path(const char* name) {
#ifdef _WIN32
    std::wstring wide(name, name + std::char_traits<char>::length(name));
    const DWORD size = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(wide.c_str(), value.data(), size));
    return value;
#else
    const char* value = std::getenv(name);
    return value ? std::filesystem::path(value) : std::filesystem::path();
#endif
}

}  // namespace

json desktop_entry(const ServerEntry& entry) {
    return {{"command", utf8(entry.command)}, {"args", entry.args}};
}

bool update_desktop_config(json& config, const ServerEntry& entry, bool remove) {
    if (config.is_null()) config = json::object();
    if (!config.is_object()) throw std::invalid_argument("the config is not a JSON object");
    if (config.contains("mcpServers") && !config["mcpServers"].is_object()) {
        throw std::invalid_argument("\"mcpServers\" in the config is not a JSON object");
    }
    if (remove) {
        if (!config.contains("mcpServers") || !config["mcpServers"].contains(kServerName)) return false;
        config["mcpServers"].erase(kServerName);
        return true;
    }
    const json wanted = desktop_entry(entry);
    json& servers = config["mcpServers"];
    if (servers.is_null()) servers = json::object();
    if (servers.contains(kServerName) && servers[kServerName] == wanted) return false;
    servers[kServerName] = wanted;
    return true;
}

SetupReport setup_desktop(const std::filesystem::path& config_path, const ServerEntry& entry, bool remove, bool dry_run) {
    SetupReport report;
    report.config = config_path;
    std::error_code ec;
    report.existed = std::filesystem::exists(config_path, ec);
    json config = json::object();
    if (report.existed) {
        std::ifstream in(config_path, std::ios::binary);
        if (!in) throw std::runtime_error("could not read " + utf8(config_path));
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.find_first_not_of(" \t\r\n") != std::string::npos) {
            try {
                config = json::parse(text);
            } catch (const json::exception&) {
                throw std::runtime_error(utf8(config_path) + " is not valid JSON; fix or move it first (it was not changed)");
            }
        }
    }
    try {
        report.changed = update_desktop_config(config, entry, remove);
    } catch (const std::invalid_argument& e) {
        throw std::runtime_error(utf8(config_path) + ": " + e.what() + " (it was not changed)");
    }
    report.text = config.dump(2) + "\n";
    if (dry_run || !report.changed) return report;

    std::filesystem::create_directories(config_path.parent_path(), ec);
    std::filesystem::path temporary = config_path;
    temporary += ".shapeword-new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << report.text;
        out.close();
        if (!out) throw std::runtime_error("could not write " + utf8(temporary));
    }
    if (report.existed) {
        report.backup = config_path;
        report.backup += ".bak";
        std::filesystem::copy_file(config_path, report.backup, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            std::filesystem::remove(temporary, ec);
            throw std::runtime_error("could not back up " + utf8(config_path) + " (it was not changed)");
        }
    }
    std::filesystem::rename(temporary, config_path, ec);  // replaces the old file in one step
    if (ec) {
        std::filesystem::remove(temporary, ec);
        throw std::runtime_error("could not replace " + utf8(config_path) + " (it was not changed)");
    }
    return report;
}

std::filesystem::path default_desktop_config() {
#if defined(__APPLE__)
    const std::filesystem::path home = environment_path("HOME");
    if (home.empty()) return {};
    return home / "Library" / "Application Support" / "Claude" / "claude_desktop_config.json";
#elif !defined(_WIN32)
    // Linux: $XDG_CONFIG_HOME/Claude, by default ~/.config/Claude.
    std::filesystem::path config = environment_path("XDG_CONFIG_HOME");
    if (config.empty() || !config.is_absolute()) {
        const std::filesystem::path home = environment_path("HOME");
        if (home.empty()) return {};
        config = home / ".config";
    }
    return config / "Claude" / "claude_desktop_config.json";
#else
    const std::filesystem::path appdata = environment_path("APPDATA");
    if (appdata.empty()) return {};
    const std::filesystem::path classic = appdata / "Claude";
    std::error_code ec;
    if (!std::filesystem::exists(classic, ec)) {
        // The Microsoft Store version keeps its settings inside its package folder.
        const std::filesystem::path packages = environment_path("LOCALAPPDATA") / "Packages";
        for (const auto& item : std::filesystem::directory_iterator(packages, ec)) {
            const std::string name = utf8(item.path().filename());
            if (name.rfind("Claude_", 0) != 0) continue;
            const std::filesystem::path folder = item.path() / "LocalCache" / "Roaming" / "Claude";
            if (std::filesystem::exists(folder, ec)) return folder / "claude_desktop_config.json";
        }
    }
    return classic / "claude_desktop_config.json";
#endif
}

std::vector<std::string> claude_code_command(const ServerEntry& entry, bool remove) {
    if (remove) return {"claude", "mcp", "remove", "--scope", "user", kServerName};
    std::vector<std::string> command = {"claude", "mcp", "add", "--scope", "user", kServerName, "--", utf8(entry.command)};
    command.insert(command.end(), entry.args.begin(), entry.args.end());
    return command;
}

std::string command_line(const std::vector<std::string>& command) {
    std::string line;
    for (const std::string& part : command) {
        if (!line.empty()) line += ' ';
        line += part.find_first_of(" \t\"&|<>^()") == std::string::npos && !part.empty() ? part : "\"" + part + "\"";
    }
    return line;
}

std::string path_text(const std::filesystem::path& path) {
    return utf8(path);
}

std::filesystem::path executable_path() {
#ifdef _WIN32
    // From the Microsoft Store package (packaging/store): the folder it runs from is the package's
    // own, versioned and not for other programs to start things from, so the AI apps get the
    // package's execution alias, which Windows keeps pointing at the installed version.
    UINT32 length = 0;
    if (GetCurrentPackageFullName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER) {
        const std::filesystem::path local = environment_path("LOCALAPPDATA");
        if (!local.empty()) return local / "Microsoft" / "WindowsApps" / "shapeword.exe";
    }
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) return {};
        if (n < buffer.size()) {
            buffer.resize(n);
            return buffer;
        }
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    buffer.resize(std::char_traits<char>::length(buffer.c_str()));
    std::error_code ec;
    const std::filesystem::path real = std::filesystem::canonical(buffer, ec);
    return ec ? std::filesystem::path(buffer) : real;
#else
    std::error_code ec;
    return std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
}

}  // namespace shapeword::app
