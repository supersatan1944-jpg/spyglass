#ifdef _WIN32
#include <Windows.h>
#include <fstream>
#include <filesystem>
#include <string>
#endif

#include "spyglass/install.h"
#include "spyglass/network.h"

#ifdef _WIN32

namespace {

void log_startup(const char* message)
{
    wchar_t localAppData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    try {
        const auto directory = std::filesystem::path(localAppData) / L"MinecraftChatLogger";
        std::filesystem::create_directories(directory);
        std::ofstream log(directory / L"spyglass-startup.log", std::ios::app);
        if (log.is_open())
            log << message << '\\n';
    }
    catch (...) {
    }
}

} // namespace

BOOL WINAPI DllMain(const HINSTANCE module, const DWORD reason, LPVOID /*reserved*/)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);

        HANDLE thread = CreateThread(
            nullptr, 0,
            [](LPVOID) -> DWORD {
                log_startup("DLL startup thread entered");
                spyglass::set_headless_mode(true);
                log_startup("Headless mode enabled; starting Spyglass installation");
                spyglass::install();
                log_startup("Spyglass installation routine returned");
                return 0;
            },
            nullptr, 0, nullptr);

        if (thread != nullptr)
            CloseHandle(thread);
        else
            log_startup("ERROR: CreateThread failed in DllMain");
    }

    return TRUE;
}

#else

extern "C" void mod_init()
{
    spyglass::set_headless_mode(true);
    spyglass::install();
}

#endif
