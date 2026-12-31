// Direct3D 9 keeps its device lock while Present waits for vsync. The game thread needs that lock too (the game makes a multithreaded
// device), so it sat out the wait: one frame got 20 ms of game time and the next one 1 ms, and running and looking around stuttered
// at a perfect frame rate. In a borderless window the old copy presentation also went through the desktop compositor, which skipped frames.
// So in that window the frames are flipped (shown without a copy) and the render thread waits for the screen itself, just before
// Present and without the lock.
#include "present.h"

#include <d3d9.h>

#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "framelimit.h"

namespace present {
namespace {

using PresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
PresentFn oPresent = nullptr;
bool g_borderless = false;
volatile bool g_wait = false;
HWND g_window = nullptr;

// Windows' own names for these calls (d3dkmthk.h), exported by gdi32.dll since Windows 8.
struct OpenAdapter {
    WCHAR deviceName[32];
    UINT adapter;
    LUID luid;
    UINT source;
};
struct CloseAdapter {
    UINT adapter;
};
struct WaitVblank {
    UINT adapter, device, source;
};
using OpenFn = LONG(WINAPI*)(OpenAdapter*);
using CloseFn = LONG(WINAPI*)(const CloseAdapter*);
using WaitFn = LONG(WINAPI*)(const WaitVblank*);
template <class F>
F Gdi(const char* name) {
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), name)));
}

// Waits for the next refresh of the screen the game is on.
void WaitForScreen() {
    static const OpenFn open = Gdi<OpenFn>("D3DKMTOpenAdapterFromGdiDisplayName");
    static const CloseFn close = Gdi<CloseFn>("D3DKMTCloseAdapter");
    static const WaitFn wait = Gdi<WaitFn>("D3DKMTWaitForVerticalBlankEvent");
    static HMONITOR monitor = nullptr;
    static WaitVblank screen{};
    if (!open || !close || !wait) return;
    HMONITOR now = MonitorFromWindow(g_window, MONITOR_DEFAULTTOPRIMARY);
    if (now != monitor || !screen.adapter) {
        if (screen.adapter) {
            const CloseAdapter old{screen.adapter};
            close(&old);
        }
        screen = {};
        monitor = now;
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        OpenAdapter a{};
        if (!GetMonitorInfoW(now, &info)) return;
        lstrcpynW(a.deviceName, info.szDevice, 32);
        if (open(&a) != 0) return;
        screen = {a.adapter, 0, a.source};
    }
    if (wait(&screen) != 0) monitor = nullptr;  // screen changed or switched off: look again at the next frame
}

HRESULT WINAPI hkPresent(IDirect3DSwapChain9* chain, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty, DWORD flags) {
    if (g_wait) WaitForScreen();
    return oPresent(chain, from, to, window, dirty, flags);
}

}  // namespace

void SetBorderless(bool on) { g_borderless = on; }

bool WantsEx() {
    // Wine (the Mac app) shows frames in its own way.
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return g_borderless && !wine;
}

bool Adjust(const void* gameParams, void* changed) {
    const auto& game = *static_cast<const D3DPRESENT_PARAMETERS*>(gameParams);
    g_wait = false;
    // Without vsync there is no wait to move, and above the refresh rate flip would add one: that stays as it was. So does anti-aliasing,
    // which flip presentation does not have.
    if (!WantsEx() || !game.Windowed || game.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE || game.MultiSampleType != D3DMULTISAMPLE_NONE ||
        (game.BackBufferFormat != D3DFMT_X8R8G8B8 && game.BackBufferFormat != D3DFMT_A8R8G8B8) || (game.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER))
        return false;
    auto& p = *static_cast<D3DPRESENT_PARAMETERS*>(changed);
    p = game;
    p.SwapEffect = D3DSWAPEFFECT_FLIPEX;
    p.BackBufferCount = 2;
    // Vsync stays on, so no frame is dropped. After the wait there is room again, so Present itself returns at once.
    g_wait = true;
    util::Log(L"mod", "beeld: randloos met vsync, flip, wachten buiten Direct3D");
    return true;
}

void Off() {
    g_wait = false;
    util::Log(L"mod", "beeld: flip niet mogelijk, gewone weg");
}

void OnDevice(void* device, HWND window) {
    g_window = window;
    if (g_wait) framelimit::AboveRefreshOnce(window);
    IDirect3DSwapChain9* chain = nullptr;
    if (oPresent || !WantsEx() || FAILED(static_cast<IDirect3DDevice9*>(device)->GetSwapChain(0, &chain))) return;
    void* target = (*reinterpret_cast<void***>(chain))[3];
    if (MH_CreateHook(target, reinterpret_cast<LPVOID>(&hkPresent), reinterpret_cast<LPVOID*>(&oPresent)) == MH_OK) MH_EnableHook(target);
    chain->Release();
}

}  // namespace present
