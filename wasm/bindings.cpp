// The JavaScript side of Shapeword: the command processor through embind. shapeword.js wraps this in
// a friendlier interface; arguments and results cross as JSON text, images as Uint8Array.

#include <cstdint>
#include <filesystem>
#include <string>

#include <emscripten/bind.h>
#include <emscripten/val.h>
#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/fonts.hpp"

namespace {

using emscripten::val;
using nlohmann::json;

std::string dump(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

class Session {
public:
    explicit Session(const std::string& directory) { processor_.set_export_directory(directory); }

    // A JSON array of {name, description, inputSchema, readOnly, destructive}.
    std::string commands() const {
        json list = json::array();
        for (const shapeword::CommandSpec& spec : processor_.commands()) {
            list.push_back({{"name", spec.name},
                            {"description", spec.description},
                            {"inputSchema", spec.input_schema},
                            {"readOnly", spec.read_only},
                            {"destructive", spec.destructive}});
        }
        return dump(list);
    }

    // {ok, data: JSON text, images: [{mimeType, bytes}]}
    val execute(const std::string& name, const std::string& arguments) {
        const json args = json::parse(arguments, nullptr, false);
        const shapeword::CommandResult result = args.is_discarded()
                                                    ? shapeword::CommandResult::failure("the arguments are not valid JSON")
                                                    : processor_.execute(name, args);
        val images = val::array();
        for (const shapeword::ImageResult& image : result.images) {
            val item = val::object();
            item.set("mimeType", image.mime_type);
            // Constructing from the view copies the bytes out of WebAssembly memory.
            item.set("bytes", val::global("Uint8Array").new_(emscripten::typed_memory_view(image.bytes.size(), image.bytes.data())));
            images.call<void>("push", item);
        }
        val out = val::object();
        out.set("ok", result.ok);
        out.set("data", dump(result.data));
        out.set("images", images);
        return out;
    }

private:
    shapeword::CommandProcessor processor_;
};

}  // namespace

EMSCRIPTEN_BINDINGS(shapeword) {
    emscripten::class_<Session>("Session")
        .constructor<std::string>()
        .function("commands", &Session::commands)
        .function("execute", &Session::execute);
    emscripten::function("rescanFonts", &shapeword::io::rescan_installed_fonts);
}
