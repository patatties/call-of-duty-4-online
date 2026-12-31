// Draws the mod version small in the bottom-right corner while the player is in the menus.
#include "overlay.h"

#include <windows.h>
#include <d3d9.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "cod4x.h"
#include "net.h"
#include "present.h"
#include "steam.h"
#include "version.h"

namespace overlay {
namespace {

// Vtable slots (IDirect3D9 / IDirect3DDevice9 / ID3DXFont).
constexpr int kD3DCreateDevice = 16;
constexpr int kDevReset = 16;
constexpr int kDevEndScene = 42;
constexpr int kDevGetViewport = 48;
constexpr int kDevCreateTexture = 23;
constexpr int kDevCreateVolume = 24;
constexpr int kDevCreateCube = 25;
constexpr int kDevCreateVb = 26;
constexpr int kDevCreateIb = 27;
constexpr int kFontRelease = 2;
constexpr int kFontDrawTextW = 15;
constexpr int kFontOnLostDevice = 16;
constexpr int kFontOnResetDevice = 17;

struct Viewport {
    DWORD x, y, width, height;
    float minZ, maxZ;
};

using CreateDeviceFn = HRESULT(WINAPI*)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
using EndSceneFn = HRESULT(WINAPI*)(void*);
using ResetFn = HRESULT(WINAPI*)(void*, void*);
using GetViewportFn = HRESULT(WINAPI*)(void*, Viewport*);
using CreateFontFn = HRESULT(WINAPI*)(void*, INT, UINT, UINT, UINT, BOOL, DWORD, DWORD, DWORD, DWORD, LPCWSTR,
                                      void**);
using DrawTextFn = INT(WINAPI*)(void*, void*, LPCWSTR, INT, RECT*, DWORD, DWORD);
using SimpleFn = HRESULT(WINAPI*)(void*);

CreateDeviceFn oCreateDevice = nullptr;
EndSceneFn oEndScene = nullptr;
ResetFn oReset = nullptr;
bool g_deviceHooked = false;
void* g_font = nullptr;
bool g_fontFailed = false;

void** VTable(void* obj) { return *reinterpret_cast<void***>(obj); }

void FontCall(int slot) {
    if (g_font) reinterpret_cast<SimpleFn>(VTable(g_font)[slot])(g_font);
}

void EnsureFont(void* device) {
    if (g_font || g_fontFailed) return;
    HMODULE d3dx = LoadLibraryW(L"d3dx9_34.dll");
    if (!d3dx) d3dx = LoadLibraryW(L"d3dx9_43.dll");
    auto create = d3dx ? reinterpret_cast<CreateFontFn>(GetProcAddress(d3dx, "D3DXCreateFontW")) : nullptr;
    if (!create || FAILED(create(device, 14, 0, FW_NORMAL, 1, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial", &g_font))) {
        g_fontFailed = true;
        util::Log(L"mod", "overlay: geen D3DX-font, versienummer niet zichtbaar");
    }
}

// A device created through Direct3DCreate9Ex has no managed pool. There the game's
// managed textures/buffers move to the default pool (dynamic); behaviour is the same.
bool g_ex = false;
void Unmanage(DWORD& usage, D3DPOOL& pool) {
    if (pool != D3DPOOL_MANAGED) return;
    pool = D3DPOOL_DEFAULT;
    usage |= D3DUSAGE_DYNAMIC;
}
using CreateTextureFn = HRESULT(WINAPI*)(void*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, void**, HANDLE*);
CreateTextureFn oCreateTexture = nullptr;
HRESULT WINAPI hkCreateTexture(void* d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                               void** out, HANDLE* shared) {
    Unmanage(usage, pool);
    return oCreateTexture(d, w, h, levels, usage, fmt, pool, out, shared);
}
using CreateVolumeFn = HRESULT(WINAPI*)(void*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, void**, HANDLE*);
CreateVolumeFn oCreateVolume = nullptr;
HRESULT WINAPI hkCreateVolume(void* d, UINT w, UINT h, UINT depth, UINT levels, DWORD usage, D3DFORMAT fmt,
                              D3DPOOL pool, void** out, HANDLE* shared) {
    Unmanage(usage, pool);
    return oCreateVolume(d, w, h, depth, levels, usage, fmt, pool, out, shared);
}
using CreateCubeFn = HRESULT(WINAPI*)(void*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, void**, HANDLE*);
CreateCubeFn oCreateCube = nullptr;
HRESULT WINAPI hkCreateCube(void* d, UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, void** out,
                            HANDLE* shared) {
    Unmanage(usage, pool);
    return oCreateCube(d, edge, levels, usage, fmt, pool, out, shared);
}
using CreateBufferFn = HRESULT(WINAPI*)(void*, UINT, DWORD, DWORD, D3DPOOL, void**, HANDLE*);
CreateBufferFn oCreateVb = nullptr;
HRESULT WINAPI hkCreateVb(void* d, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, void** out, HANDLE* shared) {
    Unmanage(usage, pool);
    return oCreateVb(d, length, usage, fvf, pool, out, shared);
}
using CreateIbFn = HRESULT(WINAPI*)(void*, UINT, DWORD, DWORD, D3DPOOL, void**, HANDLE*);
CreateIbFn oCreateIb = nullptr;
HRESULT WINAPI hkCreateIb(void* d, UINT length, DWORD usage, DWORD fmt, D3DPOOL pool, void** out, HANDLE* shared) {
    Unmanage(usage, pool);
    return oCreateIb(d, length, usage, fmt, pool, out, shared);
}

// Test mode only: COD4ONLINE_TEST_SHOT=<file.bmp> saves the back buffer once, after
// COD4ONLINE_TEST_SHOT_DELAY seconds (default 25). PrintWindow cannot read a Direct3D9Ex window
// on an invisible test desktop, so the mod takes the picture itself.
void SaveShot(void* device, const std::wstring& path) {
    IDirect3DDevice9* dev = static_cast<IDirect3DDevice9*>(device);
    IDirect3DSurface9 *back = nullptr, *plain = nullptr, *sys = nullptr;
    D3DSURFACE_DESC d{};
    bool ok = false;
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&d)) &&
        SUCCEEDED(dev->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr)) &&
        SUCCEEDED(dev->StretchRect(back, nullptr, plain, nullptr, D3DTEXF_NONE)) &&
        SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(dev->GetRenderTargetData(plain, sys)) &&
        (d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8)) {
        D3DLOCKED_RECT r{};
        if (SUCCEEDED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
            const DWORD row = d.Width * 4;
            BITMAPFILEHEADER fh{};
            BITMAPINFOHEADER ih{};
            fh.bfType = 0x4D42;
            fh.bfOffBits = sizeof(fh) + sizeof(ih);
            fh.bfSize = fh.bfOffBits + row * d.Height;
            ih.biSize = sizeof(ih);
            ih.biWidth = static_cast<LONG>(d.Width);
            ih.biHeight = -static_cast<LONG>(d.Height);
            ih.biPlanes = 1;
            ih.biBitCount = 32;
            if (FILE* f = _wfopen((path + L".tmp").c_str(), L"wb")) {
                std::fwrite(&fh, sizeof(fh), 1, f);
                std::fwrite(&ih, sizeof(ih), 1, f);
                for (UINT y = 0; y < d.Height; ++y)
                    std::fwrite(static_cast<char*>(r.pBits) + static_cast<size_t>(y) * r.Pitch, row, 1, f);
                std::fclose(f);
                ok = MoveFileExW((path + L".tmp").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
            }
            sys->UnlockRect();
        }
    }
    if (sys) sys->Release();
    if (plain) plain->Release();
    if (back) back->Release();
    util::Log(L"mod", ok ? "testmodus: schermafdruk opgeslagen" : "testmodus: schermafdruk mislukt");
}

HRESULT WINAPI hkEndScene(void* device) {
    if (!net::InGame()) {
        EnsureFont(device);
        if (g_font) {
            Viewport vp{};
            reinterpret_cast<GetViewportFn>(VTable(device)[kDevGetViewport])(device, &vp);
            RECT r{static_cast<LONG>(vp.x), static_cast<LONG>(vp.y), static_cast<LONG>(vp.x + vp.width) - 8,
                   static_cast<LONG>(vp.y + vp.height) - 6};
            std::wstring text = L"cod4-online v" + util::Widen(COD4ONLINE_VERSION);
            if (!cod4x::Label().empty()) text += L" · " + cod4x::Label();
            if (steam::Ready()) text += L" · Steam";
            // CoD4x prints its own lines bottom right; ours then goes top right.
            const UINT vert = cod4x::Label().empty() ? DT_BOTTOM : DT_TOP;
            if (vert == DT_TOP) r.top += 26;  // below the FPS counter
            reinterpret_cast<DrawTextFn>(VTable(g_font)[kFontDrawTextW])(
                g_font, nullptr, text.c_str(), -1, &r, DT_RIGHT | vert | DT_SINGLELINE | DT_NOCLIP, 0x99C8C8C8);
            std::wstring notice = steam::Notice();
            if (!notice.empty()) {
                RECT n{r.left, r.top, r.right, r.bottom - 18};
                reinterpret_cast<DrawTextFn>(VTable(g_font)[kFontDrawTextW])(
                    g_font, nullptr, notice.c_str(), -1, &n, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOCLIP,
                    0xFFFFD34D);
            }
        }
    }
    static std::wstring shotPath;
    static DWORD shotDelay = 0, shotStart = 0;
    static bool shotDone = false;
    if (shotPath.empty() && !shotDone && !shotStart) {
        wchar_t b[MAX_PATH] = {};
        DWORD n = GetEnvironmentVariableW(L"COD4ONLINE_TEST_SHOT", b, MAX_PATH);
        if (n && n < MAX_PATH) {
            shotPath.assign(b, n);
            wchar_t d[16] = {};
            DWORD m = GetEnvironmentVariableW(L"COD4ONLINE_TEST_SHOT_DELAY", d, 16);
            shotDelay = m ? static_cast<DWORD>(std::wcstoul(d, nullptr, 10)) : 25;
            shotStart = GetTickCount();
        }
    }
    if (!shotPath.empty() && shotStart && !shotDone && GetTickCount() - shotStart >= shotDelay * 1000) {
        shotDone = true;
        SaveShot(device, shotPath);
    }
    return oEndScene(device);
}

bool g_borderless = false;

// D3DPRESENT_PARAMETERS (32-bit): hDeviceWindow at 28, Windowed at 32.
HWND PresentWindow(const void* params, HWND fallback) {
    if (!params) return fallback;
    HWND w = *reinterpret_cast<const HWND*>(static_cast<const char*>(params) + 28);
    return w ? w : fallback;
}
bool PresentWindowed(const void* params) {
    return params && *reinterpret_cast<const BOOL*>(static_cast<const char*>(params) + 32);
}

void ApplyBorderless(HWND wnd) {
    if (!wnd || !IsWindow(wnd)) return;
    LONG style = GetWindowLongA(wnd, GWL_STYLE);
    LONG ex = GetWindowLongA(wnd, GWL_EXSTYLE);
    LONG newStyle = (style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER |
                               WS_DLGFRAME)) |
                    WS_POPUP;
    LONG newEx = ex & ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    RECT cur{};
    GetWindowRect(wnd, &cur);
    if (newStyle == style && newEx == ex && EqualRect(&cur, &mi.rcMonitor)) return;
    SetWindowLongA(wnd, GWL_STYLE, newStyle);
    SetWindowLongA(wnd, GWL_EXSTYLE, newEx);
    SetWindowPos(wnd, nullptr, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    util::Log(L"mod", "randloos venster: " + std::to_string(mi.rcMonitor.right - mi.rcMonitor.left) + "x" +
                          std::to_string(mi.rcMonitor.bottom - mi.rcMonitor.top));
}

HWND g_window = nullptr;

HRESULT WINAPI hkReset(void* device, void* params) {
    FontCall(kFontOnLostDevice);
    D3DPRESENT_PARAMETERS flip{};
    HRESULT hr = D3DERR_INVALIDCALL;
    const bool tryFlip = params && present::Adjust(params, &flip);
    if (tryFlip) hr = oReset(device, &flip);
    if (FAILED(hr)) {
        if (tryFlip) present::Off();
        hr = oReset(device, params);
    }
    if (SUCCEEDED(hr)) FontCall(kFontOnResetDevice);
    if (SUCCEEDED(hr) && g_borderless && PresentWindowed(params)) ApplyBorderless(PresentWindow(params, g_window));
    return hr;
}

HRESULT WINAPI hkCreateDevice(void* d3d, UINT adapter, DWORD type, HWND wnd, DWORD flags, void* params,
                              void** device) {
    D3DPRESENT_PARAMETERS flip{};
    HRESULT hr = D3DERR_INVALIDCALL;
    const bool tryFlip = params && present::Adjust(params, &flip);
    if (tryFlip) hr = oCreateDevice(d3d, adapter, type, wnd, flags, &flip, device);
    if (FAILED(hr)) {
        if (tryFlip) present::Off();
        hr = oCreateDevice(d3d, adapter, type, wnd, flags, params, device);
    }
    if (SUCCEEDED(hr)) g_window = PresentWindow(params, wnd);
    if (SUCCEEDED(hr) && g_borderless && PresentWindowed(params)) ApplyBorderless(g_window);
    if (SUCCEEDED(hr) && device && *device) present::OnDevice(*device, g_window);
    if (SUCCEEDED(hr) && device && *device && !g_deviceHooked) {
        g_deviceHooked = true;
        void** vt = VTable(*device);
        MH_CreateHook(vt[kDevEndScene], reinterpret_cast<LPVOID>(&hkEndScene), reinterpret_cast<LPVOID*>(&oEndScene));
        MH_CreateHook(vt[kDevReset], reinterpret_cast<LPVOID>(&hkReset), reinterpret_cast<LPVOID*>(&oReset));
        MH_EnableHook(vt[kDevEndScene]);
        MH_EnableHook(vt[kDevReset]);
        if (g_ex) {
            MH_CreateHook(vt[kDevCreateTexture], reinterpret_cast<LPVOID>(&hkCreateTexture), reinterpret_cast<LPVOID*>(&oCreateTexture));
            MH_CreateHook(vt[kDevCreateVolume], reinterpret_cast<LPVOID>(&hkCreateVolume), reinterpret_cast<LPVOID*>(&oCreateVolume));
            MH_CreateHook(vt[kDevCreateCube], reinterpret_cast<LPVOID>(&hkCreateCube), reinterpret_cast<LPVOID*>(&oCreateCube));
            MH_CreateHook(vt[kDevCreateVb], reinterpret_cast<LPVOID>(&hkCreateVb), reinterpret_cast<LPVOID*>(&oCreateVb));
            MH_CreateHook(vt[kDevCreateIb], reinterpret_cast<LPVOID>(&hkCreateIb), reinterpret_cast<LPVOID*>(&oCreateIb));
            MH_EnableHook(vt[kDevCreateTexture]);
            MH_EnableHook(vt[kDevCreateVolume]);
            MH_EnableHook(vt[kDevCreateCube]);
            MH_EnableHook(vt[kDevCreateVb]);
            MH_EnableHook(vt[kDevCreateIb]);
        }
        steam::SetWindow(wnd);
    }
    return hr;
}

}  // namespace

void SetBorderless(bool on) { g_borderless = on; }
void SetEx(bool on) { g_ex = on; }

void OnDirect3DCreated(void* d3d) {
    static bool hooked = false;
    if (hooked) return;
    hooked = true;
    void* target = VTable(d3d)[kD3DCreateDevice];
    if (MH_CreateHook(target, reinterpret_cast<LPVOID>(&hkCreateDevice), reinterpret_cast<LPVOID*>(&oCreateDevice)) ==
        MH_OK)
        MH_EnableHook(target);
}

}  // namespace overlay