#pragma once

#include <string_view>

#include <nlohmann/json.hpp>

namespace spyglass {

// Forward decoded player-spawn, entity-removal and armor-equipment packets to MinecraftChatLogger.
void export_armor_packet(int id, std::string_view name, const nlohmann::ordered_json &fields);

}  // namespace spyglass
