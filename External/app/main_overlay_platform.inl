#ifndef DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING
#define DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING 2048u
#endif
#ifndef DXGI_PRESENT_ALLOW_TEARING
#define DXGI_PRESENT_ALLOW_TEARING 0x00000200u
#endif

static bool g_overlay_allow_tearing = false;

static int ClampGpuPriorityMode(int mode) {
    return (std::clamp)(mode, 0, 3);
}

static const char* GpuPriorityModeLabel(int mode) {
    switch (ClampGpuPriorityMode(mode)) {
    case 1: return "Elevated";
    case 2: return "High";
    case 3: return "Aggressive";
    default: return "Normal";
    }
}

static int MapGpuPriorityModeToDxgi(int mode) {
    switch (ClampGpuPriorityMode(mode)) {
    case 1: return 2;
    case 2: return 5;
    case 3: return 7;
    default: return 0;
    }
}

static void ApplyGpuPriorityMode(int mode) {
    if (!g_pd3dDevice) {
        return;
    }

    if (IDXGIDevice* dxgi_device = nullptr; SUCCEEDED(g_pd3dDevice->QueryInterface(IID_PPV_ARGS(&dxgi_device))) && dxgi_device) {
        const int priority = MapGpuPriorityModeToDxgi(mode);
        (void)dxgi_device->SetGPUThreadPriority(priority);
        dxgi_device->Release();
    }
}

static bool CreateRenderTarget() {
    if (!g_pSwapChainOverlay || !g_pd3dDevice) {
        return false;
    }

    ID3D11Texture2D* pBackBuffer = nullptr;
    if (FAILED(g_pSwapChainOverlay->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) || !pBackBuffer) {
        return false;
    }

    const HRESULT hr = g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetViewOverlay);
    pBackBuffer->Release();
    return SUCCEEDED(hr);
}

static void CleanupRenderTarget() {
    if (g_mainRenderTargetViewOverlay) {
        g_mainRenderTargetViewOverlay->Release();
        g_mainRenderTargetViewOverlay = nullptr;
    }
}

static void SyncOverlayWindowBounds(int width, int height, bool force_topmost = false) {
    static int s_last_width = 0;
    static int s_last_height = 0;
    static ULONGLONG s_last_topmost_refresh = 0;

    if (!g_hwndOverlay) {
        return;
    }

    draw::set_display_size(width, height);

    const bool size_changed = (width != s_last_width) || (height != s_last_height);
    const ULONGLONG now = GetTickCount64();
    const bool refresh_topmost = force_topmost || s_last_topmost_refresh == 0 || (now - s_last_topmost_refresh) >= 1000;
    if (!size_changed && !refresh_topmost) {
        return;
    }

    UINT flags = SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW;
    if (!size_changed) {
        flags |= SWP_NOSIZE;
    }

    SetWindowPos(g_hwndOverlay, HWND_TOPMOST, 0, 0, width, height, flags);
    s_last_width = width;
    s_last_height = height;
    s_last_topmost_refresh = now;
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 0;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    g_overlay_allow_tearing = false;
    if (FAILED(D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        createDeviceFlags,
        featureLevelArray,
        2,
        D3D11_SDK_VERSION,
        &sd,
        &g_pSwapChainOverlay,
        &g_pd3dDevice,
        &featureLevel,
        &g_pd3dDeviceContext))) {
        return false;
    }
    if (IDXGIDevice1* dxgi_device1 = nullptr; SUCCEEDED(g_pd3dDevice->QueryInterface(IID_PPV_ARGS(&dxgi_device1))) && dxgi_device1) {
        // Keep the swap queue short to minimize input-to-display latency.
        (void)dxgi_device1->SetMaximumFrameLatency(1);
        dxgi_device1->Release();
    }
    g_Config.settings.gpu_priority_mode = ClampGpuPriorityMode(g_Config.settings.gpu_priority_mode);
    ApplyGpuPriorityMode(g_Config.settings.gpu_priority_mode);

    if (!CreateRenderTarget()) {
        CleanupDeviceD3D();
        return false;
    }

    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChainOverlay) { g_pSwapChainOverlay->Release(); g_pSwapChainOverlay = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

static bool OverlaySupportsTearing() {
    return g_overlay_allow_tearing;
}

struct FindWindowByPidCtx {
    DWORD pid{ 0 };
    HWND hwnd{ nullptr };
};

static BOOL CALLBACK EnumTopLevelWindowsByPid(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }

    auto* ctx = reinterpret_cast<FindWindowByPidCtx*>(lParam);
    if (!ctx || ctx->pid == 0) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) {
        return TRUE;
    }

    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return TRUE;
    }

    ctx->hwnd = hwnd;
    return FALSE;
}

static HWND FindTopLevelWindowForPid(DWORD pid) {
    if (pid == 0) {
        return nullptr;
    }

    FindWindowByPidCtx ctx{};
    ctx.pid = pid;
    EnumWindows(EnumTopLevelWindowsByPid, reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwnd;
}

