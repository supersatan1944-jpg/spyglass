#pragma once

#include <string_view>
#include <nlohmann/json.hpp>

namespace spyglass {

// Forward decoded Bedrock chat and StartGame packets to MinecraftChatLogger.
void export_chat_packet(int id, std::string_view name, std::string_view direction,
                        const nlohmann::ordered_json &fields, std::string_view rawBody);

}  // namespace spyglass
