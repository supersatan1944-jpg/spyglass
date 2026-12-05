#include "spyglass/world_export.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace spyglass {
namespace {

constexpr wchar_t kPipeName[] = LR"PIPE(\\.\pipe\MinecraftChatLogger)PIPE";
constexpr char kPacketMarker[] = "__SPYGLASS_PACKET__";
constexpr std::uint32_t kMaxPayloadSize = 16U * 1024U * 1024U;

std::string base64_encode(const std::string_view input)
{
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve(((input.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < input.size(); i += 3) {
        const auto a = static_cast<unsigned char>(input[i]);
        const auto b = i + 1 < input.size() ? static_cast<unsigned char>(input[i + 1]) : 0;
        const auto c = i + 2 < input.size() ? static_cast<unsigned char>(input[i + 2]) : 0;
        const std::uint32_t value = (static_cast<std::uint32_t>(a) << 16) |
                                    (static_cast<std::uint32_t>(b) << 8) |
                                    static_cast<std::uint32_t>(c);
        output.push_back(alphabet[(value >> 18) & 0x3F]);
        output.push_back(alphabet[(value >> 12) & 0x3F]);
        output.push_back(i + 1 < input.size() ? alphabet[(value >> 6) & 0x3F] : '=');
        output.push_back(i + 2 < input.size() ? alphabet[value & 0x3F] : '=');
    }
    return output;
}
#ifdef _WIN32
bool write_all(HANDLE pipe, const char *data, std::size_t length)
{
    while (length > 0) {
        const auto chunk = static_cast<DWORD>(
            length > static_cast<std::size_t>(MAXDWORD) ? MAXDWORD : length);
        DWORD written = 0;
        if (!WriteFile(pipe, data, chunk, &written, nullptr) || written == 0) return false;
        data += written;
        length -= written;
    }
    return true;
}
#endif

}  // namespace

bool is_world_capture_packet(const int id, const std::string_view name)
{
    // Use reflected packet names because numeric IDs vary between Bedrock versions.
    static constexpr std::array<std::string_view, 24> tokens{
        "StartGame", "LevelChunk", "SubChunk", "UpdateBlock", "BlockActorData",
        "AddActor", "AddPlayer", "AddItemActor", "RemoveActor", "MoveActor",
        "SetActorData", "SetActorMotion", "UpdateAttributes", "SetTime",
        "SetWeather", "LevelEvent", "ChangeDimension", "BiomeDefinition",
        "NetworkChunkPublisherUpdate", "SetSpawnPosition", "SetDifficulty", "SetEntityLink",
        "Cache", "Blob"
    };
    if (id == 9) return false;
    for (const auto token : tokens) {
        if (name.find(token) != std::string_view::npos) return true;
    }
    return false;
}

void export_world_packet(const int id, const std::string_view name, const std::string_view direction,
                         const nlohmann::ordered_json &fields, const std::string_view rawBody, const FieldRanges *ranges)
{
    if (!fields.is_object()) return;
#ifdef _WIN32
    nlohmann::ordered_json event{
        {"type", "spyglass_world_packet"}, {"packet_id", id}, {"packet_name", name},
        {"direction", direction}, {"fields", fields},
        {"raw_base64", base64_encode(rawBody)},
    };
    if (ranges != nullptr && !ranges->empty()) {
        auto &encoded = event["field_ranges"] = nlohmann::ordered_json::array();
        for (const auto &range : *ranges) {
            encoded.push_back({
                {"key", range.key},
                {"begin", range.begin},
                {"end", range.end},
                {"parent", range.parent},
                {"children", range.children},
            });
        }
    }
    const auto payload = event.dump();
    if (payload.size() > kMaxPayloadSize) return;
    const auto marker_length = static_cast<std::uint32_t>(sizeof(kPacketMarker) - 1);
    const auto payload_length = static_cast<std::uint32_t>(payload.size());
    std::vector<char> frame(sizeof(std::uint32_t) * 2 + marker_length + payload_length);
    std::memcpy(frame.data(), &marker_length, sizeof(marker_length));
    std::memcpy(frame.data() + sizeof(marker_length), &payload_length, sizeof(payload_length));
    std::memcpy(frame.data() + sizeof(std::uint32_t) * 2, kPacketMarker, marker_length);
    std::memcpy(frame.data() + sizeof(std::uint32_t) * 2 + marker_length, payload.data(), payload_length);
    HANDLE pipe = CreateFileW(kPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(kPipeName, 50))
        pipe = CreateFileW(kPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return;
    static_cast<void>(write_all(pipe, frame.data(), frame.size()));
    CloseHandle(pipe);
#else
    static_cast<void>(id); static_cast<void>(name); static_cast<void>(direction);
#endif
}

}  // namespace spyglass
