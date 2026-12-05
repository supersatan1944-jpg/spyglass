#pragma once

#include <string_view>

#include "spyglass/field_range.h"
#include <nlohmann/json.hpp>

namespace spyglass {

// Allowlist world-state packets; chat, authentication, inventory, and input are excluded.
[[nodiscard]] bool is_world_capture_packet(int id, std::string_view name);
void export_world_packet(int id, std::string_view name, std::string_view direction,
                         const nlohmann::ordered_json &fields, std::string_view rawBody,
                         const FieldRanges *ranges = nullptr);

}  // namespace spyglass
