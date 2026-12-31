// Direct3D 9 keeps its device lock while Present waits for vsync. The game thread needs that lock too (the game makes a multithreaded
// device), so it sat out the wait: one frame got 20 ms of game time and the next one 1 ms, and running and looking around stuttered
// at a perfect frame rate. So the render thread waits for the screen itself, just before Present and without the lock.
// In a window the old copy presentation also goes through the desktop compositor, which skips frames. There the frames are flipped
// (shown without a copy), which needs a Direct3D 9Ex device. That device has no managed textures (managed.cpp) and no anti-aliasing of
// its own, so the game then draws into an anti-aliased surface of ours.
// If any of this fails, the game gets the plain device it had before.
#include "present.h"

#include <cstdio>
#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "framelimit.h"
#include "managed.h"
#include "version.h"

namespace present {
namespace {

using PresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using BackBufferFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9**);
using ChainBufferFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9**);
PresentFn oPresent = nullptr;
BackBufferFn oBackBuffer = nullptr;
ChainBufferFn oChainBuffer = nullptr;

IDirect3DDevice9* g_flipped = nullptr;  // the device with flipped frames; not a reference
IDirect3DSurface9* g_smooth = nullptr;  // the anti-aliased surface the game draws into
IDirect3DQuery9* g_flush = nullptr;
DWORD g_presenting = 0;  // thread inside Present: what draws there (overlays) must get the real back buffer
volatile bool g_wait = false;
bool g_avoid = false;
HWND g_window = nullptr;

void Log(const std::string& text) { util::Log(L"mod", "beeld: " + text); }
std::string Hex(HRESULT hr) {
    char b[12];
    std::snprintf(b, sizeof(b), "%08lx", hr);
    return b;
}

// ---- the wait ----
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

// Waits for the next refresh of the screen the game is on. A frame that comes after the refresh it was meant for does not wait for
// another one: it still makes the next refresh, and nothing is shown twice.
void WaitForScreen() {
    static const OpenFn open = Gdi<OpenFn>("D3DKMTOpenAdapterFromGdiDisplayName");
    static const CloseFn close = Gdi<CloseFn>("D3DKMTCloseAdapter");
    static const WaitFn wait = Gdi<WaitFn>("D3DKMTWaitForVerticalBlankEvent");
    static HMONITOR monitor = nullptr;
    static WaitVblank screen{};
    static LONGLONG period = 0, last = 0;  // time of one refresh; the refresh of the previous frame
    if (!open || !close || !wait) return;
    HMONITOR now = MonitorFromWindow(g_window, MONITOR_DEFAULTTOPRIMARY);
    if (now != monitor || !screen.adapter) {
        if (screen.adapter) {
            const CloseAdapter old{screen.adapter};
            close(&old);
        }
        screen = {};
        monitor = now;
        period = last = 0;
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        OpenAdapter a{};
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!GetMonitorInfoW(now, &info)) return;
        lstrcpynW(a.deviceName, info.szDevice, 32);
        if (open(&a) != 0) return;
        screen = {a.adapter, 0, a.source};
        LARGE_INTEGER second;
        QueryPerformanceFrequency(&second);
        if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency >= 24)
            period = second.QuadPart / mode.dmDisplayFrequency;
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (period && last && t.QuadPart - last > period && t.QuadPart - last < 2 * period) {
        last += period;
        return;
    }
    if (wait(&screen) != 0) {
        monitor = nullptr;  // screen changed or switched off: look again at the next frame
        return;
    }
    QueryPerformanceCounter(&t);
    last = t.QuadPart;
}

// On a processor with fast and economical cores: where the render thread runs, for the log.
void WatchCores() {
    struct Info {  // SYSTEM_CPU_SET_INFORMATION
        DWORD size, type, id;
        WORD group;
        BYTE logical, core, cache, node, efficiency, flags;
        DWORD reserved;
        DWORD64 tag;
    };
    static BYTE kind[64];
    static int state = 0, frames = 0, slow = 0;
    if (state == 2) return;
    if (!state) {
        state = 2;
        auto get = reinterpret_cast<BOOL(WINAPI*)(void*, ULONG, ULONG*, HANDLE, ULONG)>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemCpuSetInformation")));
        static BYTE raw[256 * sizeof(Info)];
        ULONG n = 0;
        if (!get || !get(raw, sizeof(raw), &n, GetCurrentProcess(), 0)) return;
        BYTE low = 255, high = 0;
        for (ULONG i = 0; i + sizeof(Info) <= n; i += reinterpret_cast<Info*>(raw + i)->size) {
            const auto* c = reinterpret_cast<Info*>(raw + i);
            if (!c->size) break;
            if (c->logical < 64) kind[c->logical] = c->efficiency;
            if (c->efficiency < low) low = c->efficiency;
            if (c->efficiency > high) high = c->efficiency;
        }
        if (low == high) return;
        for (BYTE& k : kind) k = k == high;
        state = 1;
    }
    const DWORD cpu = GetCurrentProcessorNumber();
    if (cpu < 64 && !kind[cpu]) ++slow;
    if (++frames == 10000) {
        Log("renderdraad " + std::to_string(slow / 100) + "% van de tijd op een zuinige kern");
        state = 2;
    }
}

IDirect3DDevice9* DeviceOf(IDirect3DSwapChain9* chain) {
    IDirect3DDevice9* d = nullptr;
    if (SUCCEEDED(chain->GetDevice(&d)) && d) d->Release();
    return d;
}

HRESULT WINAPI Show(IDirect3DSwapChain9* chain, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty, DWORD flags) {
    HRESULT hr = D3DERR_WASSTILLDRAWING;
    // Two frames can still wait to be shown, for instance when another window lies over the game. Present would wait then, with the
    // lock; so it is asked to come back at once and the wait is here. After 50 ms something else is wrong and it may wait itself.
    for (int i = 0; g_wait && i < 50; ++i) {
        hr = managed::TestFails("present") ? E_FAIL : oPresent(chain, from, to, window, dirty, flags | D3DPRESENT_DONOTWAIT);
        if (hr != D3DERR_WASSTILLDRAWING) break;
        Sleep(1);
    }
    if (hr == D3DERR_WASSTILLDRAWING) hr = managed::TestFails("present") ? E_FAIL : oPresent(chain, from, to, window, dirty, flags);
    return hr;
}

HRESULT WINAPI hkPresent(IDirect3DSwapChain9* chain, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty, DWORD flags) {
    WatchCores();
    IDirect3DDevice9* device = g_flipped && DeviceOf(chain) == g_flipped ? g_flipped : nullptr;
    if (device && g_smooth) {
        IDirect3DSurface9* back = nullptr;
        HRESULT hr = oChainBuffer(chain, 0, D3DBACKBUFFER_TYPE_MONO, &back);
        if (SUCCEEDED(hr)) hr = managed::TestFails("resolve") ? E_FAIL : device->StretchRect(g_smooth, nullptr, back, nullptr, D3DTEXF_NONE);
        if (back) back->Release();
        if (FAILED(hr)) {
            static bool logged = false;
            if (!logged) Log("anti-aliasing naar het scherm mislukt: " + Hex(hr));
            logged = true;
            Avoid("anti-aliasing");
        }
    }
    if (g_wait) {
        // Let the card start on this frame during the wait.
        if (device && g_flush && SUCCEEDED(g_flush->Issue(D3DISSUE_END))) g_flush->GetData(nullptr, 0, D3DGETDATA_FLUSH);
        WaitForScreen();
    }
    g_presenting = GetCurrentThreadId();
    HRESULT hr = Show(chain, from, to, window, dirty, flags);
    g_presenting = 0;
    if (FAILED(hr) && hr != D3DERR_DEVICELOST) {
        static bool logged = false;
        if (!logged) Log("Present mislukt: " + Hex(hr));
        logged = true;
        // The game stops with an error window at any failure but a lost device, which it recovers from by itself.
        if (device) {
            Avoid("Present");
            if (hr == D3DERR_DEVICEHUNG || hr == D3DERR_DEVICEREMOVED) return D3DERR_DEVICELOST;
            return D3D_OK;
        }
    }
    return hr;
}

HRESULT Smooth(IDirect3DSurface9** out) {
    g_smooth->AddRef();
    *out = g_smooth;
    return D3D_OK;
}
HRESULT WINAPI hkBackBuffer(IDirect3DDevice9* d, UINT chain, UINT n, D3DBACKBUFFER_TYPE type, IDirect3DSurface9** out) {
    if (g_smooth && d == g_flipped && chain == 0 && out && g_presenting != GetCurrentThreadId()) return Smooth(out);
    return oBackBuffer(d, chain, n, type, out);
}
HRESULT WINAPI hkChainBuffer(IDirect3DSwapChain9* c, UINT n, D3DBACKBUFFER_TYPE type, IDirect3DSurface9** out) {
    if (g_smooth && out && g_presenting != GetCurrentThreadId() && DeviceOf(c) == g_flipped) return Smooth(out);
    return oChainBuffer(c, n, type, out);
}

void Hook(void* target, void* with, void** original) {
    const MH_STATUS made = MH_CreateHook(target, with, original);
    if (made != MH_OK || MH_EnableHook(target) != MH_OK) Log(std::string("haak mislukt: ") + MH_StatusToString(made));
}

void HookDevice(IDirect3DDevice9* device) {
    IDirect3DSwapChain9* chain = nullptr;
    if (oPresent || FAILED(device->GetSwapChain(0, &chain))) return;
    void **vt = *reinterpret_cast<void***>(chain), **dt = *reinterpret_cast<void***>(device);
    Hook(dt[18], reinterpret_cast<void*>(&hkBackBuffer), reinterpret_cast<void**>(&oBackBuffer));
    Hook(vt[5], reinterpret_cast<void*>(&hkChainBuffer), reinterpret_cast<void**>(&oChainBuffer));
    Hook(vt[3], reinterpret_cast<void*>(&hkPresent), reinterpret_cast<void**>(&oPresent));
    chain->Release();
}

bool Vsync(const D3DPRESENT_PARAMETERS& p) { return p.PresentationInterval == D3DPRESENT_INTERVAL_ONE || p.PresentationInterval == D3DPRESENT_INTERVAL_DEFAULT; }

// Without vsync there is no wait to move, and flip would add one above the refresh rate.
bool Flippable(const D3DPRESENT_PARAMETERS& p) {
    return p.Windowed && Vsync(p) && (p.BackBufferFormat == D3DFMT_X8R8G8B8 || p.BackBufferFormat == D3DFMT_A8R8G8B8) &&
           !(p.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER);
}
D3DPRESENT_PARAMETERS Flip(const D3DPRESENT_PARAMETERS& game) {
    D3DPRESENT_PARAMETERS p = game;
    p.SwapEffect = D3DSWAPEFFECT_FLIPEX;
    p.BackBufferCount = 2;
    p.MultiSampleType = D3DMULTISAMPLE_NONE;
    p.MultiSampleQuality = 0;
    return p;
}

// The surface with anti-aliasing, and the query that hands a frame to the card.
HRESULT Dress(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& game) {
    device->CreateQuery(D3DQUERYTYPE_EVENT, &g_flush);
    if (game.MultiSampleType == D3DMULTISAMPLE_NONE) return D3D_OK;
    IDirect3DSurface9* back = nullptr;
    D3DSURFACE_DESC d{};
    HRESULT hr = oBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(hr)) hr = back->GetDesc(&d);
    if (back) back->Release();
    if (SUCCEEDED(hr))
        hr = managed::TestFails("smooth") ? E_FAIL
                                          : device->CreateRenderTarget(d.Width, d.Height, d.Format, game.MultiSampleType, game.MultiSampleQuality, FALSE,
                                                                       &g_smooth, nullptr);
    if (SUCCEEDED(hr)) hr = device->SetRenderTarget(0, g_smooth);
    return hr;
}

std::wstring g_home;
std::wstring AvoidFile() { return g_home + L"\\gewoon-beeld.txt"; }
bool Avoided() { return g_avoid || util::ReadTextFile(AvoidFile()).rfind(COD4ONLINE_VERSION " ", 0) == 0; }

IDirect3DDevice9* Flipped(UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags, const D3DPRESENT_PARAMETERS& game) {
    wchar_t dir[MAX_PATH];
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    HMODULE d3d9 = LoadLibraryW((std::wstring(dir, n) + L"\\d3d9.dll").c_str());
    using ExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    auto make = d3d9 ? reinterpret_cast<ExFn>(reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9Ex"))) : nullptr;
    IDirect3D9Ex* d3d = nullptr;
    HRESULT hr = make && !managed::TestFails("ex") ? make(D3D_SDK_VERSION, &d3d) : E_FAIL;
    IDirect3DDevice9Ex* device = nullptr;
    D3DPRESENT_PARAMETERS p = Flip(game);
    if (SUCCEEDED(hr)) hr = managed::TestFails("device") ? E_FAIL : d3d->CreateDeviceEx(adapter, type, window, flags, &p, nullptr, &device);
    if (d3d) d3d->Release();
    if (SUCCEEDED(hr)) {
        HookDevice(device);
        g_flipped = device;
        hr = oPresent && oBackBuffer && oChainBuffer ? Dress(device, game) : E_FAIL;
        if (FAILED(hr)) {
            Forget();
            device->Release();
        }
    }
    if (FAILED(hr)) {
        Log("flip niet mogelijk (" + Hex(hr) + "), gewone weg");
        return nullptr;
    }
    return device;
}

}  // namespace

void SetHome(const std::wstring& folder) { g_home = folder; }

bool Wine() {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}

void Forget() {
    if (g_flush) g_flush->Release();
    if (g_smooth) g_smooth->Release();
    g_flush = nullptr;
    g_smooth = nullptr;
    g_flipped = nullptr;
    g_wait = false;
}

void Avoid(const char* why) {
    if (g_avoid || !g_flipped) return;
    g_avoid = true;
    util::WriteTextFile(AvoidFile(), std::string(COD4ONLINE_VERSION " ") + why + "\r\n");
    Log(std::string("probleem met ") + why + ": vanaf de volgende start de gewone weg");
}

HRESULT Create(UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags, D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** device, Maker plain,
               void* context) {
    Forget();
    g_window = window;
    const D3DPRESENT_PARAMETERS game = *params;
    const bool wine = Wine(), flippable = !wine && Flippable(game), avoid = flippable && Avoided();
    IDirect3DDevice9* made = flippable && !avoid ? Flipped(adapter, type, window, flags, game) : nullptr;
    HRESULT hr = D3D_OK;
    if (made) {
        *device = made;
        params->BackBufferCount = 2;
    } else {
        hr = plain(context, params, device);
        if (FAILED(hr)) {
            Log("apparaat maken mislukt: " + Hex(hr));
            return hr;
        }
        if (!wine) HookDevice(*device);
    }
    // Plain Direct3D 9 in a window: the compositor sets the pace, as before.
    g_wait = !wine && Vsync(game) && (made || !game.Windowed);
    if (!wine) {
        if (g_wait) framelimit::AboveRefreshOnce(window);
        Log(std::to_string(game.BackBufferWidth) + "x" + std::to_string(game.BackBufferHeight) + (game.Windowed ? " venster" : " fullscreen") +
            (Vsync(game) ? ", vsync" : ", geen vsync") + ", anti-aliasing " + std::to_string(game.MultiSampleType) +
            (made ? ", flip" : avoid ? ", gewone weg na een eerdere fout" : ", gewone weg") + (g_wait ? ", wachten buiten Direct3D" : ""));
        managed::LogMemory("bij het maken van het beeld");
    }
    return hr;
}

D3DPRESENT_PARAMETERS* BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params, D3DPRESENT_PARAMETERS* changed) {
    if (!params || device != g_flipped) return params;
    if (g_flush) g_flush->Release();
    if (g_smooth) g_smooth->Release();
    g_flush = nullptr;
    g_smooth = nullptr;
    *changed = Flip(*params);
    return changed;
}

void AfterReset(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS* params, HRESULT result) {
    if (!params || !oPresent) return;
    if (FAILED(result)) {
        Log("herstellen van het beeld mislukt: " + Hex(result));
        return;
    }
    if (device == g_flipped && FAILED(Dress(device, *params))) Avoid("anti-aliasing");
    g_wait = Vsync(*params) && (device == g_flipped || !params->Windowed);
}

}  // namespace present
