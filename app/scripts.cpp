#include "scripts.hpp"

#include "client_setup.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>

namespace shapeword::app {

using nlohmann::json;

namespace {

constexpr std::uintmax_t kMaxScriptBytes = 16u * 1024u * 1024u;

// A short, one-line view of a result for the log.
std::string summary(const json& data) {
    std::string text = data.dump(-1, ' ', false, json::error_handler_t::replace);
    if (text.size() > 300) text = text.substr(0, 297) + "...";
    return text;
}

std::string type_name(const json& schema) {
    if (schema.contains("enum") && schema["enum"].is_array()) {
        std::string names;
        for (const json& v : schema["enum"]) {
            if (!names.empty()) names += ", ";
            names += "`" + (v.is_string() ? v.get<std::string>() : v.dump()) + "`";
        }
        return names;
    }
    if (schema.contains("anyOf") && schema["anyOf"].is_array()) {
        std::string names;
        for (const json& option : schema["anyOf"]) names += (names.empty() ? "" : " or ") + type_name(option);
        return names;
    }
    const json type = schema.value("type", json());
    if (type.is_array()) {
        std::string names;
        for (const json& t : type) names += (names.empty() ? "" : " or ") + t.get<std::string>();
        return names;
    }
    if (!type.is_string()) return "any";
    const std::string t = type.get<std::string>();
    if (t == "array" && schema.contains("items")) {
        std::string inner = type_name(schema["items"]);
        if (schema.contains("minItems") && schema.value("minItems", 0) == schema.value("maxItems", -1)) {
            return inner + "[" + std::to_string(schema.value("minItems", 0)) + "]";
        }
        return inner + "[]";
    }
    return t;
}

std::string range(const json& schema) {
    const bool low = schema.contains("minimum"), high = schema.contains("maximum");
    if (low && high) return " (" + schema["minimum"].dump() + " to " + schema["maximum"].dump() + ")";
    if (low) return " (at least " + schema["minimum"].dump() + ")";
    if (high) return " (at most " + schema["maximum"].dump() + ")";
    return {};
}

// Markdown table cells: no line breaks or bare pipes.
std::string cell(std::string text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += ' ';
        else if (c == '|') out += "\\|";
        else out += c;
    }
    return out;
}

}  // namespace

json read_script(const std::filesystem::path& path) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw std::invalid_argument("could not read the script " + path_text(path));
    if (size > kMaxScriptBytes) throw std::invalid_argument("the script is larger than 16 MB");
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    try {
        return json::parse(text);
    } catch (const json::exception& e) {
        throw std::invalid_argument("the script is not valid JSON: " + std::string(e.what()));
    }
}

int run_script(CommandProcessor& processor, const json& script, std::FILE* log) {
    if (!script.is_object() || !script.contains("steps") || !script["steps"].is_array()) {
        throw std::invalid_argument("a script is an object with a \"steps\" list");
    }
    const json& steps = script["steps"];
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const json& step = steps[i];
        const std::string where = "step " + std::to_string(i + 1);
        if (!step.is_object() || !step.contains("tool") || !step["tool"].is_string()) {
            throw std::invalid_argument(where + " has no \"tool\" name");
        }
        const std::string tool = step["tool"].get<std::string>();
        const json arguments = step.value("arguments", json::object());
        if (!arguments.is_object()) throw std::invalid_argument(where + ": \"arguments\" must be an object");
        if (processor.find(tool) == nullptr) throw std::invalid_argument(where + ": unknown tool '" + tool + "'");

        const CommandResult result = processor.execute(tool, arguments);
        std::fprintf(log, "%zu %s: %s %s\n", i + 1, tool.c_str(), result.ok ? "ok" : "FAILED", summary(result.data).c_str());
        if (!result.ok) return static_cast<int>(i + 1);
        if (step.contains("save_image")) {
            if (!step["save_image"].is_string()) throw std::invalid_argument(where + ": \"save_image\" must be a file name");
            if (result.images.empty()) {
                std::fprintf(log, "%zu %s: FAILED no image to save\n", i + 1, tool.c_str());
                return static_cast<int>(i + 1);
            }
            const std::u8string name(reinterpret_cast<const char8_t*>(step["save_image"].get_ref<const std::string&>().c_str()));
            const std::filesystem::path leaf(name);
            if (leaf != leaf.filename() || leaf.extension() != ".png") {
                throw std::invalid_argument(where + ": \"save_image\" must be a plain .png file name (it is saved in the output folder)");
            }
            const std::filesystem::path file = processor.export_directory() / leaf;
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(result.images[0].bytes.data()), static_cast<std::streamsize>(result.images[0].bytes.size()));
            if (!out) {
                std::fprintf(log, "%zu %s: FAILED could not write %s\n", i + 1, tool.c_str(), path_text(file).c_str());
                return static_cast<int>(i + 1);
            }
        }
    }
    return 0;
}

std::string tool_reference(const json& tools, const std::string& version) {
    std::string md;
    md += "# Shapeword tool reference\n\n";
    md += "The MCP tools of Shapeword " + version + ", generated with `shapeword --tool-docs`: do not edit by hand.\n";
    md += "An AI client sees the same text in the tools' descriptions and argument schemas.\n\n";
    for (const json& tool : tools) md += "- [" + tool.value("name", "") + "](#" + tool.value("name", "") + ")\n";
    for (const json& tool : tools) {
        const std::string name = tool.value("name", "");
        md += "\n## " + name + "\n\n" + tool.value("description", "") + "\n";
        const json annotations = tool.value("annotations", json::object());
        if (annotations.value("readOnlyHint", false)) md += "\nRead-only: it does not change the scene.\n";
        const json schema = tool.value("inputSchema", json::object());
        const json properties = schema.value("properties", json::object());
        if (properties.empty()) {
            md += "\nNo arguments.\n";
            continue;
        }
        const json required = schema.value("required", json::array());
        md += "\n| Argument | Type | Required | Description |\n|---|---|---|---|\n";
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            const bool needed = std::find(required.begin(), required.end(), it.key()) != required.end();
            md += "| `" + it.key() + "` | " + cell(type_name(it.value()) + range(it.value())) + " | " + (needed ? "yes" : "") +
                  " | " + cell(it.value().value("description", "")) + " |\n";
        }
    }
    return md;
}

}  // namespace shapeword::app
