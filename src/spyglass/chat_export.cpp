#include "spyglass/chat_export.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace spyglass {
namespace {

constexpr int kTextPacket = 9;
constexpr wchar_t kPipeName[] = LR"(\\.\pipe\MinecraftChatLogger.Chat)";
constexpr char kPacketMarker[] = "__SPYGLASS_PACKET__";
constexpr std::uint32_t kMaxPayloadSize = 1024U * 1024U;

std::string base64_encode(const std::string_view input)
{
    constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve(((input.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < input.size(); i += 3) {
        const auto a = static_cast<std::uint8_t>(input[i]);
        const auto b = i + 1 < input.size() ? static_cast<std::uint8_t>(input[i + 1]) : 0;
        const auto c = i + 2 < input.size() ? static_cast<std::uint8_t>(input[i + 2]) : 0;
        const auto value = (static_cast<std::uint32_t>(a) << 16) |
                           (static_cast<std::uint32_t>(b) << 8) | c;
        output.push_back(alphabet[(value >> 18) & 0x3f]);
        output.push_back(alphabet[(value >> 12) & 0x3f]);
        output.push_back(i + 1 < input.size() ? alphabet[(value >> 6) & 0x3f] : '=');
        output.push_back(i + 2 < input.size() ? alphabet[value & 0x3f] : '=');
    }
    return output;
}

#ifdef _WIN32
bool write_all(HANDLE pipe, const char *data, std::size_t length)
{
    while (length > 0) {
        DWORD written = 0;
        const auto chunk = static_cast<DWORD>(
            length > static_cast<std::size_t>(MAXDWORD) ? MAXDWORD : length);
        if (!WriteFile(pipe, data, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        data += written;
        length -= written;
    }
    return true;
}
#endif

}  // namespace

void export_chat_packet(const int id, const std::string_view name, const std::string_view direction,
                        const nlohmann::ordered_json &fields, const std::string_view rawBody)
{
    if (id != kTextPacket && id != 11) {
        return;
    }

#ifdef _WIN32
    const nlohmann::ordered_json event{
        {"type", "spyglass_packet"},
        {"packet_id", id},
        {"packet_name", name},
        {"direction", direction},
        {"fields", fields.is_object() ? fields : nlohmann::ordered_json::object()},
        {"raw_base64", base64_encode(rawBody)},
    };
    const auto payload = event.dump();
    const auto marker_length = static_cast<std::uint32_t>(sizeof(kPacketMarker) - 1);
    if (payload.size() > kMaxPayloadSize) {
        return;
    }
    const auto payload_length = static_cast<std::uint32_t>(payload.size());

    std::vector<char> frame(sizeof(std::uint32_t) * 2 + marker_length + payload_length);
    std::memcpy(frame.data(), &marker_length, sizeof(marker_length));
    std::memcpy(frame.data() + sizeof(marker_length), &payload_length, sizeof(payload_length));
    std::memcpy(frame.data() + sizeof(std::uint32_t) * 2, kPacketMarker, marker_length);
    std::memcpy(frame.data() + sizeof(std::uint32_t) * 2 + marker_length, payload.data(), payload_length);

    HANDLE pipe = CreateFileW(kPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
        if (WaitNamedPipeW(kPipeName, 25)) {
            pipe = CreateFileW(kPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    }
    if (pipe == INVALID_HANDLE_VALUE) {
        return;
    }

    static_cast<void>(write_all(pipe, frame.data(), frame.size()));
    CloseHandle(pipe);
#else
    static_cast<void>(name);
    static_cast<void>(direction);
#endif
}

}  // namespace spyglass
