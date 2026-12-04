#ifdef _WIN32
#include <Windows.h>
#include <fstream>
#endif

#include "spyglass/install.h"
#include "spyglass/network.h"

#ifdef _WIN32

BOOL WINAPI DllMain(const HINSTANCE module, const DWORD reason, LPVOID /*reserved*/)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);

        CloseHandle(CreateThread(
            nullptr, 0,
            [](LPVOID) -> DWORD {
                wchar_t tempPath[MAX_PATH]{};
                wchar_t markerPath[MAX_PATH]{};

                if (GetTempPathW(MAX_PATH, tempPath) != 0 &&
                    GetTempFileNameW(tempPath, L"spy", 0, markerPath) != 0) {
                    std::ofstream marker(markerPath);
                    if (marker.is_open()) {
                        marker << "Headless Spyglass DLL startup executed.";
                    }
                }

                spyglass::set_headless_mode(true);
                spyglass::install();

                return 0;
            },
            nullptr, 0, nullptr));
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