#include "spyglass/install.h"

#include <exception>
#include <format>

#ifdef _WIN32
#include <Windows.h>
#else
#include <android/log.h>
#endif

#include "spyglass/error.h"
#include "spyglass/network.h"
#include "spyglass/overlay/store.h"

namespace spyglass {
namespace {

template <typename Step>
void attempt(const char *what, Step &&step)
{
    try {
        step();
    }
    catch (const std::exception &e) {
        report_error(std::format("{}: {}", what, e.what()));
    }
    catch (...) {
        report_error(std::format("{}: unknown error", what));
    }
}

}  // namespace

void install()
{
    attempt("stale captures", sweep_captures);

    // MinecraftChatLogger only needs the packet hooks and named-pipe exporter.
    // Do not install the DXGI/ImGui overlay: it creates the in-game Spyglass UI
    // and is not required for packet decoding or armor/equipment export.
    attempt("packet hook", install_network_hook);
}

}  // namespace spyglass
