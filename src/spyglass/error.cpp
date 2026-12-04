#include "spyglass/error.h"

#include <mutex>
#include <utility>
#include <fstream>
#include <filesystem>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace spyglass {
namespace {

std::mutex g_mutex;
std::vector<std::string> g_errors;

void append_error_log(const std::string& message) noexcept
{
#ifdef _WIN32
    try {
        wchar_t localAppData[MAX_PATH]{};
        const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return;

        const auto directory = std::filesystem::path(localAppData) / L"MinecraftChatLogger";
        std::filesystem::create_directories(directory);
        std::ofstream log(directory / L"spyglass-errors.log", std::ios::app);
        if (log.is_open())
            log << message << '\\n';
    }
    catch (...) {
    }
#endif
}

}  // namespace

void report_error(std::string message)
{
    const std::lock_guard lock{g_mutex};
    append_error_log(message);
    g_errors.push_back(std::move(message));
}

std::vector<std::string> errors()
{
    const std::lock_guard lock{g_mutex};
    return g_errors;
}

}  // namespace spyglass
