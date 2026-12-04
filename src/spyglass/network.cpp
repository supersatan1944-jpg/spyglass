#ifdef _WIN32
#include <Windows.h>
#include <filesystem>
#endif

#include "spyglass/network.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>
#include <ShlObj.h>

#include "bedrock/core/utility/binary_stream.h"
#include "bedrock/network/minecraft_packets.h"
#include <nlohmann/json.hpp>

#include "bedrock/network/packet.h"
#include "spyglass/detail.h"
#include "spyglass/error.h"
#include "spyglass/filename.h"
#include "spyglass/hook.h"
#include "spyglass/overlay/view.h"
#include "spyglass/reflect.h"
#include "spyglass/signature.h"

namespace spyglass {
    namespace {

    ChatPacketCallback g_chat_packet_callback;
    std::mutex g_chat_callback_mutex;
    std::atomic_bool g_headless_mode{false};

    } // namespace

    void set_chat_packet_callback(ChatPacketCallback callback)
    {
        std::lock_guard lock(g_chat_callback_mutex);
        g_chat_packet_callback = std::move(callback);
    }

    void set_headless_mode(bool enabled)
    {
        g_headless_mode.store(enabled, std::memory_order_relaxed);
    }

    bool is_headless_mode()
    {
        return g_headless_mode.load(std::memory_order_relaxed);
    }

} // namespace spyglass

namespace {

void *g_create_packet = nullptr;
std::atomic<const cereal::ReflectionCtx *> g_reflection{nullptr};
spyglass::Hooks g_hooks;

constexpr bool kBreakFirstSubChunk = false;
constexpr int kSubChunkPacket = 174;
std::atomic_bool g_broke_one{false};

#ifdef _WIN32
void LogChatPipeStatus(const std::string& stage, DWORD error = ERROR_SUCCESS)
{
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)))
        return;

    const auto logDirectory =
        std::filesystem::path(localAppData) / L"MinecraftChatLogger";
    CoTaskMemFree(localAppData);

    std::error_code filesystemError;
    std::filesystem::create_directories(logDirectory, filesystemError);
    std::ofstream log(logDirectory / L"chat_pipe_debug.log", std::ios::app);

    if (log.is_open())
        log << stage << " (Win32 error " << error << ")\n";
}

bool SendChatToPipe(const std::string& username, const std::string& message)
{
    constexpr std::uint32_t MaxFieldSize = 1024 * 1024;

    if (username.empty() || message.empty() ||
        username.size() > MaxFieldSize || message.size() > MaxFieldSize) {
        LogChatPipeStatus("Rejected empty or oversized chat message");
        return false;
    }

    constexpr wchar_t PipeName[] = L"\\\\.\\pipe\\MinecraftChatLogger";

    if (!WaitNamedPipeW(PipeName, 1000)) {
        const DWORD error = GetLastError();
        LogChatPipeStatus("WaitNamedPipeW failed", error);
        return false;
    }

    HANDLE pipe = CreateFileW(
        PipeName,
        GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);

    if (pipe == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        LogChatPipeStatus("CreateFileW for chat pipe failed", error);
        return false;
    }

    // Send the complete frame as one contiguous byte sequence. The receiver
    // uses byte mode, so it can safely consume this in one or more reads.
    const std::uint32_t lengths[2] = {
        static_cast<std::uint32_t>(username.size()),
        static_cast<std::uint32_t>(message.size())
    };

    std::vector<char> frame;
    frame.reserve(sizeof(lengths) + username.size() + message.size());
    const auto* lengthBytes = reinterpret_cast<const char*>(lengths);
    frame.insert(frame.end(), lengthBytes, lengthBytes + sizeof(lengths));
    frame.insert(frame.end(), username.begin(), username.end());
    frame.insert(frame.end(), message.begin(), message.end());

    DWORD writeError = ERROR_SUCCESS;
    DWORD totalWritten = 0;
    const auto* bytes = frame.data();
    DWORD remaining = static_cast<DWORD>(frame.size());

    while (remaining > 0) {
        DWORD written = 0;
        if (!WriteFile(pipe, bytes, remaining, &written, nullptr) || written == 0) {
            writeError = written == 0 ? ERROR_WRITE_FAULT : GetLastError();
            break;
        }

        bytes += written;
        remaining -= written;
        totalWritten += written;
    }

    const bool success = remaining == 0;
    CloseHandle(pipe);

    if (success)
        LogChatPipeStatus("Successfully forwarded chat message");
    else
        LogChatPipeStatus("WriteFile to chat pipe failed", writeError);

    return success;
}
#endif

// MSVC reverses the read overload pair and Itanium spends a second slot on the destructor, which
// cancel; the write is a lone virtual, so it lands one slot later on Itanium
#ifdef _WIN32
constexpr std::size_t kPacketWriteSlot = 5;
#else
constexpr std::size_t kPacketWriteSlot = 6;
#endif
constexpr std::size_t kPacketReadSlot = 9;

constexpr auto kPacketRead = &Packet::readDetour;
constexpr auto kPacketWrite = &Packet::writeDetour;

void *original_of(const Packet &packet, const std::size_t ordinal)
{
    auto **vtable = *reinterpret_cast<void ***>(const_cast<Packet *>(&packet));
    return spyglass::vfunc_original(vtable, ordinal);
}

constexpr int kMaxErrorDepth = 16;

nlohmann::ordered_json error_json(const Bedrock::ErrorInfo<std::error_code> &info, const int depth)
{
    nlohmann::ordered_json error{
        {"reason", std::format("{} ({} {})", info.error.message(), info.error.category().name(), info.error.value())},
    };

    if (!info.call_stack.frames.empty()) {
        auto &frames = error["frames"] = nlohmann::ordered_json::array();
        for (const auto &entry : info.call_stack.frames) {
            auto filename = entry.frame.filename;
            if (filename.empty() || filename == "-") {
                filename = spyglass::filename_of(entry.frame.filename_hash);
            }
            auto label = filename.empty() ? std::format("<{:016x}>:{}", entry.frame.filename_hash, entry.frame.line)
                                          : std::format("{}:{}", filename, entry.frame.line);
            if (entry.context.has_value()) {
                label += std::format(" - {}", entry.context->value);
            }
            frames.push_back(std::move(label));
        }
    }

    if (depth < kMaxErrorDepth && !info.branches.empty()) {
        auto &causes = error["causes"] = nlohmann::ordered_json::array();
        for (const auto &branch : info.branches) {
            causes.push_back(error_json(branch, depth + 1));
        }
    }
    return error;
}

nlohmann::ordered_json error_of(const Bedrock::Result<void> &result)
{
    if (result.asExpected().has_value()) {
        return {};
    }
    return error_json(result.asExpected().error(), 0);
}

}  // namespace

Bedrock::Result<void> read_packet_header(ReadOnlyBinaryStream &stream, int &id)
{
    const auto header = stream.getUnsignedVarInt();
    id = header.asExpected().has_value() ? static_cast<int>(header.asExpected().value() & 0x3FF) : -1;
    return {};
}

void record_sent(const Packet &packet, const std::string_view body)
{
    if (spyglass::g_headless_mode.load(std::memory_order_relaxed)) {
        return;
    }

    const auto id = static_cast<int>(packet.getId());
    auto &overlay = spyglass::View::getInstance();
    overlay.onPacketSend({
        .id = id,
        .name = packet.getName(),
        .decoded = true,
        .unread = 0,
        .sub_id = static_cast<std::uint8_t>(packet.getSenderSubId()),
        .fields = overlay.wants_fields(id, spyglass::Direction::Outbound)
                      ? spyglass::decode_fields(const_cast<Packet &>(packet), id)
                      : nlohmann::ordered_json{},
        .body = body,
    });
}

void Packet::writeDetour(BinaryStream &stream, const cereal::ReflectionCtx &reflection_ctx,
                         const std::optional<SerializationMode> override_mode) const
{
    const auto begin = stream.written().size();
    SPYGLASS_CALL_ORIGINAL(kPacketWrite, original_of(*this, kPacketWriteSlot), this, stream, reflection_ctx,
                           override_mode);
    const auto written = stream.written();
    record_sent(*this, written.substr(std::min(begin, written.size())));
}

Bedrock::Result<void> Packet::readDetour(ReadOnlyBinaryStream &stream, const cereal::ReflectionCtx &reflection_ctx)
{
    g_reflection.store(&reflection_ctx, std::memory_order_relaxed);
    auto *const original = original_of(*this, kPacketReadSlot);
    const auto begin = stream.getReadPointer();
    const auto view = stream.getView();

    const auto id = static_cast<int>(getId());
    const bool headless = spyglass::g_headless_mode.load(std::memory_order_relaxed);

    if (kBreakFirstSubChunk && id == kSubChunkPacket && !g_broke_one.exchange(true)) {
        const auto body = view.substr(std::min(begin, view.size()));
        ReadOnlyBinaryStream truncated{body.substr(0, body.size() / 2), true};
        auto broken = SPYGLASS_CALL_ORIGINAL(kPacketRead, original, this, truncated, reflection_ctx);
        stream.setReadPointer(view.size());

        if (!headless) {
            auto &overlay = spyglass::View::getInstance();
            overlay.onPacketReceive({
                .id = id,
                .name = getName(),
                .decoded = broken.asExpected().has_value(),
                .unread = static_cast<std::uint32_t>(body.size() - truncated.getReadPointer()),
                .error = error_of(broken),
                .fields = overlay.wants_fields(id, spyglass::Direction::Inbound)
                              ? spyglass::decode_fields(*this, id)
                              : nlohmann::ordered_json{},
                .body = body,
            });
        }

        return broken;
    }

    auto result = SPYGLASS_CALL_ORIGINAL(kPacketRead, original, this, stream, reflection_ctx);

    if (id == 9 && result.asExpected().has_value()) {
        try {
            auto fields = spyglass::decode_fields(*this, id);

            {
               {
                #ifdef _WIN32
                    PWSTR localAppData = nullptr;

                    if (SUCCEEDED(SHGetKnownFolderPath(
                        FOLDERID_LocalAppData, 0, nullptr, &localAppData)))
                    {
                        std::filesystem::path logDir =
                            std::filesystem::path(localAppData) / L"MinecraftChatLogger";

                        std::filesystem::create_directories(logDir);

                        std::ofstream output(logDir / L"chat_packet_debug.json", std::ios::app);

                        if (output.is_open()) {
                            output << fields.dump(4) << "\n\n";
                        }

                        CoTaskMemFree(localAppData);
                    }
                #endif
                }
            }

            spyglass::ChatPacketCallback callback;
            {
                std::lock_guard lock(spyglass::g_chat_callback_mutex);
                callback = spyglass::g_chat_packet_callback;
            }

            if (callback) {
                callback(fields);
            }

            try {
                // TextPacket (ID 9) has multiple payload layouts. Player chat
                // commonly uses AuthorAndMessage, while server notifications
                // can use MessageOnly. Handle both layouts.
                const auto& body = fields.at("Body");

                const nlohmann::ordered_json* text = nullptr;
                std::string username = "SERVER";

                if (body.contains("TextPacketPayload::AuthorAndMessage")) {
                    text = &body.at("TextPacketPayload::AuthorAndMessage");
                    username = text->value("Player Name", "");
                    if (username.empty()) {
                        username = "SERVER";
                    }
                }
                else if (body.contains("TextPacketPayload::MessageOnly")) {
                    text = &body.at("TextPacketPayload::MessageOnly");
                }
                else if (body.contains("TextPacketPayload::MessageAndParams")) {
                    text = &body.at("TextPacketPayload::MessageAndParams");
                }

                if (text != nullptr) {
                    std::string message = text->value("Message", "");

                    // MessageAndParams contains a localization key plus ordered
                    // arguments. Rebuild known death messages into readable text.
                    if (body.contains("TextPacketPayload::MessageAndParams")) {
                        const auto& params = text->value(
                            "Parameter List", nlohmann::ordered_json::array());

                        static const std::unordered_map<std::string, std::string> translations = {
                            {"death.attack.player.item", "%1$s was slain by %2$s using %3$s"},
                            {"death.attack.player", "%1$s was slain by %2$s"},
                            {"death.attack.mob.item", "%1$s was slain by %2$s using %3$s"},
                            {"death.attack.mob", "%1$s was slain by %2$s"},
                            {"death.attack.arrow", "%1$s was shot by %2$s"},
                            {"death.attack.trident", "%1$s was impaled by %2$s"},
                            {"death.attack.fall", "%1$s hit the ground too hard"},
                            {"death.attack.lava", "%1$s tried to swim in lava"},
                            {"death.attack.inFire", "%1$s went up in flames"},
                            {"death.attack.onFire", "%1$s burned to death"},
                            {"death.attack.drown", "%1$s drowned"},
                            {"death.attack.explosion", "%1$s blew up"},
                            {"death.attack.magic", "%1$s was killed by magic"},
                            {"death.attack.cactus", "%1$s was pricked to death"},
                            {"death.attack.anvil", "%1$s was squashed by a falling anvil"},
                            {"death.attack.fallingBlock", "%1$s was squashed by a falling block"},
                            {"death.attack.outOfWorld", "%1$s fell out of the world"},
                            {"death.attack.freeze", "%1$s froze to death"},
                            {"death.attack.sonic_boom", "%1$s was obliterated by a sonically-charged shriek"},
                            {"death.attack.stalagmite", "%1$s was impaled on a stalagmite"},
                            {"death.attack.sweetBerryBush", "%1$s was poked to death by a sweet berry bush"},
                            {"death.attack.badRespawnPoint", "%1$s was killed by [intentional game design]"}
                        };

                        const auto translation = translations.find(message);
                        if (translation != translations.end()) {
                            message = translation->second;
                            if (params.is_array()) {
                                for (std::size_t i = 0; i < params.size(); ++i) {
                                    const std::string placeholder = "%" + std::to_string(i + 1) + "$s";
                                    const std::string value = params[i].is_string()
                                        ? params[i].get<std::string>()
                                        : params[i].dump();
                                    std::size_t position = 0;
                                    while ((position = message.find(placeholder, position)) != std::string::npos) {
                                        message.replace(position, placeholder.size(), value);
                                        position += value.size();
                                    }
                                }
                            }
                        }
                        else if (params.is_array()) {
                            // Keep unknown translation keys and their arguments
                            // rather than silently dropping a death notification.
                            message += " [";
                            for (std::size_t i = 0; i < params.size(); ++i) {
                                if (i != 0) message += " | ";
                                message += params[i].is_string()
                                    ? params[i].get<std::string>()
                                    : params[i].dump();
                            }
                            message += "]";
                        }
                    }

                    if (!message.empty()) {
                        if (username == "SERVER") {
                            const std::string messageType = text->value("Message Type", "");
                            if (!messageType.empty()) {
                                username += " [" + messageType + "]";
                            }
                        }

#ifdef _WIN32
                        SendChatToPipe(username, message);
#endif
                    }
                }
            }
            catch (...) {
                // Ignore packets without a recognized text payload.
            }
        }
        catch (...) {
            // Never allow logger errors to interrupt packet processing.
        }
    }

    if (!headless) {
        auto &overlay = spyglass::View::getInstance();
        overlay.onPacketReceive({
            .id = id,
            .name = getName(),
            .decoded = result.asExpected().has_value(),
            .unread = static_cast<std::uint32_t>(stream.getUnreadLength()),
            .sub_id = static_cast<std::uint8_t>(getSenderSubId()),
            .error = error_of(result),
            .fields = overlay.wants_fields(id, spyglass::Direction::Inbound)
                          ? spyglass::decode_fields(*this, id)
                          : nlohmann::ordered_json{},
            .body = view.substr(std::min(begin, view.size())),
        });
    }

    return result;
}

namespace spyglass {
namespace {

void hook_packet_classes()
{
    std::unordered_set<void **> seen;
    std::size_t classes = 0;
    for (std::size_t id = 1; id < kPacketIdLimit; ++id) {
        const auto packet = create_packet(static_cast<int>(id));
        if (!packet) {
            continue;
        }
        auto **vtable = *reinterpret_cast<void ***>(packet.get());
        if (!seen.insert(vtable).second) {
            continue;
        }
        if (static_cast<std::size_t>(packet->getId()) != id) {
            report_error(std::format("Packet::read: id {} reports itself as {}, refusing to hook a vtable that does "
                                     "not match the mirror",
                                     id, static_cast<int>(packet->getId())));
            return;
        }
        if (swap_vfunc("Packet::writeWithSerializationMode", vtable, kPacketWriteSlot,
                       detail::fp_cast(kPacketWrite)) &&
            swap_vfunc("Packet::read", vtable, kPacketReadSlot, detail::fp_cast(kPacketRead))) {
            ++classes;
        }
    }
    g_hooks.packet_classes = classes;
}

}  // namespace

void install_network_hook()
{
    verify_client();
    const auto &signature = signatures();

    g_create_packet = locate("MinecraftPackets::createPacket", signature.create_packet);
    g_hooks.create_packet = g_create_packet;
    if (g_create_packet != nullptr) {
        hook_packet_classes();
        LogChatPipeStatus(
            "Network hook setup finished; packet classes hooked=" +
            std::to_string(g_hooks.packet_classes));
    }
    else {
        LogChatPipeStatus("Network hook setup failed: createPacket signature was not found");
    }
}

const Hooks &hooks()
{
    return g_hooks;
}

const std::vector<std::string> &packet_names()
{
    static std::vector<std::string> names;
    static std::once_flag once;
    if (g_create_packet != nullptr) {
        std::call_once(once, [] {
            names.resize(kPacketIdLimit);
            const auto create = reinterpret_cast<decltype(&MinecraftPackets::createPacket)>(g_create_packet);
            std::size_t highest = 0;
            for (std::size_t id = 1; id < names.size(); ++id) {
                if (const auto packet = create(static_cast<MinecraftPacketIds>(id))) {
                    names[id] = packet->getName();
                    highest = id;
                }
            }
            names.resize(highest + 1);
        });
    }
    return names;
}

const cereal::ReflectionCtx *reflection_ctx()
{
    return g_reflection.load(std::memory_order_relaxed);
}

std::shared_ptr<Packet> create_packet(const int id)
{
    if (g_create_packet == nullptr || id < 0) {
        return nullptr;
    }
    const auto create = reinterpret_cast<decltype(&MinecraftPackets::createPacket)>(g_create_packet);
    return create(static_cast<MinecraftPacketIds>(id));
}

Bedrock::Result<void> read_no_header(Packet &packet, ReadOnlyBinaryStream &stream, const cereal::ReflectionCtx &ctx,
                                     const SubClientId sub_id)
{
    auto *const original = original_of(packet, kPacketReadSlot);
    if (original == nullptr) {
        return {};
    }
    packet.setSenderSubId(sub_id);
    return SPYGLASS_CALL_ORIGINAL(kPacketRead, original, &packet, stream, ctx);
}

}  // namespace spyglass
