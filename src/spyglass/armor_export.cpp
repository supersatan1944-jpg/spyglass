#include "spyglass/armor_export.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

namespace spyglass {
namespace {

constexpr int kTextPacket = 9;
constexpr int kAddPlayerPacket = 12;
constexpr int kPlayerListPacket = 63;
constexpr int kRemoveEntityPacket = 14;
constexpr int kPlayerEquipmentPacket = 31;
constexpr int kMobArmorEquipmentPacket = 32;
constexpr int kInventoryContentPacket = 49;
constexpr int kInventorySlotPacket = 50;
constexpr int kItemRegistryPacket = 162;
constexpr wchar_t kPipeName[] = LR"(\\.\pipe\MinecraftChatLogger)";
constexpr char kPacketMarker[] = "__SPYGLASS_PACKET__";
constexpr std::uint32_t kMaxPayloadSize = 1024U * 1024U;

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

void export_armor_packet(const int id, const std::string_view name, const std::string_view direction,
                         const nlohmann::ordered_json &fields)
{
    const bool outbound = direction == "CLIENT -> SERVER";
    if ((outbound && id != kTextPacket) || (!outbound && id != kTextPacket && id != kAddPlayerPacket && id != kPlayerListPacket &&
        id != kRemoveEntityPacket && id != kPlayerEquipmentPacket &&
        id != kMobArmorEquipmentPacket && id != kInventoryContentPacket && id != kInventorySlotPacket && id != kItemRegistryPacket)) {
        return;
    }
    // Export packet events even when reflection produced no fields. This lets the
    // logger distinguish a missing packet hook from a packet whose schema failed
    // to decode, and preserves packet-level diagnostics for Bedrock version drift.
    if (!fields.is_object()) {
        return;
    }

#ifdef _WIN32
    const nlohmann::ordered_json event{
        {"type", "spyglass_packet"},
        {"packet_id", id},
        {"packet_name", name},
        {"direction", direction},
        {"fields", fields},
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
#endif
}

}  // namespace spyglass
