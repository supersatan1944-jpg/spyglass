#include "spyglass/chat_pipe.h"

#include <cstdint>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace spyglass {
namespace {

#ifdef _WIN32

constexpr wchar_t kChatPipeName[] = LR"(\\.\pipe\MinecraftChatLogger.Chat)";
constexpr char kMarker[] = "__SPYGLASS_PACKET__";
constexpr std::uint32_t kMarkerLength = sizeof(kMarker) - 1;
constexpr std::size_t kMaximumQueue = 2048;

class ChatPipeExporter {
public:
    void start()
    {
        std::call_once(started_, [this] {
            std::thread([this] { run(); }).detach();
        });
    }

    void enqueue(std::string json)
    {
        {
            const std::lock_guard lock{mutex_};
            if (queue_.size() >= kMaximumQueue) {
                return;
            }
            queue_.push_back(std::move(json));
        }
        ready_.notify_one();
    }

private:
    static bool write_all(HANDLE pipe, const void *data, std::size_t length)
    {
        const auto *bytes = static_cast<const char *>(data);
        while (length != 0) {
            const auto chunk = static_cast<DWORD>(length > MAXDWORD ? MAXDWORD : length);
            DWORD written = 0;
            if (!WriteFile(pipe, bytes, chunk, &written, nullptr) || written == 0) {
                return false;
            }
            bytes += written;
            length -= written;
        }
        return true;
    }

    void run()
    {
        HANDLE pipe = INVALID_HANDLE_VALUE;
        for (;;) {
            std::string json;
            {
                std::unique_lock lock{mutex_};
                ready_.wait(lock, [this] { return !queue_.empty(); });
            }

            if (pipe == INVALID_HANDLE_VALUE) {
                if (!WaitNamedPipeW(kChatPipeName, 500)) {
                    Sleep(250);
                    continue;
                }
                pipe = CreateFileW(kChatPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
                if (pipe == INVALID_HANDLE_VALUE) {
                    Sleep(250);
                    continue;
                }
            }

            {
                const std::lock_guard lock{mutex_};
                if (queue_.empty()) {
                    continue;
                }
                json = std::move(queue_.front());
                queue_.pop_front();
            }

            const auto jsonLength = static_cast<std::uint32_t>(json.size());
            const bool sent =
                write_all(pipe, &kMarkerLength, sizeof(kMarkerLength)) &&
                write_all(pipe, &jsonLength, sizeof(jsonLength)) &&
                write_all(pipe, kMarker, kMarkerLength) &&
                write_all(pipe, json.data(), json.size());

            if (!sent) {
                CloseHandle(pipe);
                pipe = INVALID_HANDLE_VALUE;
                const std::lock_guard lock{mutex_};
                queue_.push_front(std::move(json));
            }
        }
    }

    std::once_flag started_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::string> queue_;
};

ChatPipeExporter &exporter()
{
    static auto *instance = new ChatPipeExporter();
    return *instance;
}

#endif

}  // namespace

void start_chat_pipe_exporter()
{
#ifdef _WIN32
    exporter().start();
#endif
}

void export_chat_packet(const int id, const std::string_view direction,
                        const nlohmann::ordered_json &fields)
{
#ifdef _WIN32
    if (id != 9) {
        return;
    }

    try {
        auto document = nlohmann::ordered_json{
            {"type", "spyglass_packet"},
            {"packet_id", id},
            {"direction", direction},
        };
        if (fields.is_object()) {
            for (auto it = fields.begin(); it != fields.end(); ++it) {
                document[it.key()] = it.value();
            }
        }
        exporter().enqueue(document.dump());
    }
    catch (...) {
    }
#else
    static_cast<void>(id);
    static_cast<void>(direction);
    static_cast<void>(fields);
#endif
}

}  // namespace spyglass
