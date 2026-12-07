#pragma once

#include <string_view>

#include <nlohmann/json.hpp>

namespace spyglass {

void start_chat_pipe_exporter();
void export_chat_packet(int id, std::string_view direction, const nlohmann::ordered_json &fields);

}  // namespace spyglass
