#pragma once

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"

namespace shapeword::detail {

// Registers create_body and try_values.
void register_body_commands(CommandProcessor& processor);

// create_body's object made anew in place with other arguments: its name, placement, relations and how its bones
// are turned stay.
CommandResult rebuild_body(Scene& scene, ObjectId id, const nlohmann::json& arguments);

// Lays a changed figure over the one there is, joint by joint and field by field; null takes one out.
void merge_figure(nlohmann::json& kept, const nlohmann::json& given);

// While one of these lives, bodies are made coarser and faster: for small pictures.
class DraftBodies {
public:
    DraftBodies();
    ~DraftBodies();
    DraftBodies(const DraftBodies&) = delete;
    DraftBodies& operator=(const DraftBodies&) = delete;
};

}  // namespace shapeword::detail
