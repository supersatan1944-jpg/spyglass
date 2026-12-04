#pragma once

#include <string_view>

#include <nlohmann/json.hpp>

namespace spyglass {

// Forward decoded player identity, entity-removal, equipment and inventory packets to MinecraftChatLogger.
void export_armor_packet(int id, std::string_view name, std::string_view direction,
                         const nlohmann::ordered_json &fields);

}  // namespace spyglass
