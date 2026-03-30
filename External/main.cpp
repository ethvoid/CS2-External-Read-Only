#define NOMINMAX
#include "sdk/logger.h"
#include "sdk/config.h"
#include "sdk/config_system.h"
#include "sdk/perf_profiler.h"
#include "sdk/offset_manager.h"
#include "features/esp.h"
#include "features/map_visibility.h"
#include "features/aimbot.h"
#include "features/triggerbot.h"
#include "features/misc.h"
#include "runtime/threading/threaded_runtime.h"
#include "overlay/menu.h"
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <conio.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <mmsystem.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <memory>
#include "ui/imgui_layer.h"


#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "advapi32.lib")

Config g_Config;
// Global DX11 objects
ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChainOverlay = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetViewOverlay = nullptr;

HWND g_hwndOverlay = nullptr;



namespace settings {
    combat& g_combat = g_Config.combat;
    esp& g_esp = g_Config.esp;
    misc& g_misc = g_Config.misc;
}

menu g_MenuObj;
std::unique_ptr<runtime::threading::ThreadedRuntime> g_threaded_runtime{};

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
void CleanupDeviceD3D();


// Split main runtime into focused implementation units while preserving behavior.
#include "app/main_overlay_platform.inl"
#include "app/main_runtime_utils.inl"
#include "app/main_logging_panels.inl"
#include "app/main_app_entry.inl"
