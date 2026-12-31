// cod4-online mod DLL. The game loads it as d3d9.dll from its own folder; it forwards
// Direct3D to the system d3d9.dll and installs the mod's hooks before the game starts.
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "cod4x.h"
#include "mac.h"
#include "net.h"
#include "overlay.h"
#include "patches.h"
#include "present.h"
#include "registry.h"
#include "shaderwarm.h"
#include "steam.h"
#include "threads.h"
#include "version.h"
#include "vfs.h"
#include "voice.h"

namespace {

HMODULE g_self = nullptr;
HMODULE g_realD3D9 = nullptr;
bool g_lateInitDone = false;
bool g_testMode = false;

FARPROC Real(const char* name) {
    if (!g_realD3D9) {
        wchar_t sys[MAX_PATH];
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        std::wstring path = std::wstring(sys, n) + L"\\d3d9.dll";
        g_realD3D9 = LoadLibraryW(path.c_str());
        if (!g_realD3D9) {
            MessageBoxW(nullptr, L"Cannot load the Windows Direct3D 9 library.", L"cod4-online",
                        MB_ICONERROR);
            ExitProcess(1);
        }
    }
    return GetProcAddress(g_realD3D9, name);
}

// ---- test mode (COD4ONLINE_TESTMODE=1): no sound, never steal focus or the mouse ------
decltype(&SetForegroundWindow) oSetForegroundWindow;
decltype(&SetActiveWindow) oSetActiveWindow;
decltype(&ClipCursor) oClipCursor;
decltype(&SetCursorPos) oSetCursorPos;
decltype(&ShowWindow) oShowWindow;
BOOL WINAPI NoForeground(HWND) { return TRUE; }
HWND WINAPI NoActivate(HWND) { return nullptr; }
BOOL WINAPI NoClip(const RECT*) { return TRUE; }
BOOL WINAPI NoCursorPos(int, int) { return TRUE; }
BOOL WINAPI ShowNoActivate(HWND w, int cmd) {
    if (cmd != SW_HIDE && cmd != SW_MINIMIZE && cmd != SW_SHOWMINNOACTIVE && cmd != SW_FORCEMINIMIZE) cmd = SW_SHOWNA;
    return oShowWindow(w, cmd);
}
decltype(&SetFocus) oSetFocus;
decltype(&BringWindowToTop) oBringWindowToTop;
decltype(&SetWindowPos) oSetWindowPos;
HWND WINAPI NoFocus(HWND) { return nullptr; }
BOOL WINAPI NoBringToTop(HWND) { return TRUE; }
BOOL WINAPI SetWindowPosNoActivate(HWND w, HWND after, int x, int y, int cx, int cy, UINT flags) {
    if (after == HWND_TOP || after == HWND_TOPMOST) flags |= SWP_NOZORDER;
    return oSetWindowPos(w, after, x, y, cx, cy, flags | SWP_NOACTIVATE);
}

// Test runs mute this process's audio session (the game keeps a working DirectSound device).
// Windows remembers that mute per exe path, so normal runs unmute it again: otherwise a game
// started after a test run has no sound.
DWORD WINAPI MuteLoop(LPVOID arg) {
    const BOOL mute = arg ? TRUE : FALSE;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (int i = 0; i < (mute ? 120 : 30); ++i) {
        Sleep(1000);
        IMMDeviceEnumerator* en = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(&en))))
            continue;
        IMMDevice* dev = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) {
            IAudioSessionManager* mgr = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(&mgr)))) {
                ISimpleAudioVolume* vol = nullptr;
                if (SUCCEEDED(mgr->GetSimpleAudioVolume(nullptr, FALSE, &vol))) {
                    BOOL now = FALSE;
                    if (mute || (SUCCEEDED(vol->GetMute(&now)) && now)) {
                        vol->SetMute(mute, nullptr);
                        if (!mute) util::Log(L"mod", "geluid: door een testrun gedempte sessie weer aangezet");
                    }
                    vol->Release();
                }
                mgr->Release();
            }
            dev->Release();
        }
        en->Release();
    }
    return 0;
}

decltype(&CreateWindowExA) oCreateWindowExA;
HWND WINAPI NoActivateCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    bool visible = (style & WS_VISIBLE) && !parent;
    if (!parent) ex |= WS_EX_NOACTIVATE;
    HWND wnd = oCreateWindowExA(ex, cls, name, visible ? (style & ~WS_VISIBLE) : style, x, y, w, h, parent, menu, inst,
                                param);
    if (wnd && visible) oShowWindow(wnd, SW_SHOWNOACTIVATE);
    return wnd;
}

void EnableTestMode() {
    MH_CreateHookApi(L"user32", "SetForegroundWindow", reinterpret_cast<LPVOID>(&NoForeground),
                     reinterpret_cast<LPVOID*>(&oSetForegroundWindow));
    MH_CreateHookApi(L"user32", "SetActiveWindow", reinterpret_cast<LPVOID>(&NoActivate),
                     reinterpret_cast<LPVOID*>(&oSetActiveWindow));
    MH_CreateHookApi(L"user32", "ClipCursor", reinterpret_cast<LPVOID>(&NoClip), reinterpret_cast<LPVOID*>(&oClipCursor));
    MH_CreateHookApi(L"user32", "SetCursorPos", reinterpret_cast<LPVOID>(&NoCursorPos),
                     reinterpret_cast<LPVOID*>(&oSetCursorPos));
    MH_CreateHookApi(L"user32", "ShowWindow", reinterpret_cast<LPVOID>(&ShowNoActivate),
                     reinterpret_cast<LPVOID*>(&oShowWindow));
    MH_CreateHookApi(L"user32", "SetFocus", reinterpret_cast<LPVOID>(&NoFocus), reinterpret_cast<LPVOID*>(&oSetFocus));
    MH_CreateHookApi(L"user32", "BringWindowToTop", reinterpret_cast<LPVOID>(&NoBringToTop),
                     reinterpret_cast<LPVOID*>(&oBringWindowToTop));
    MH_CreateHookApi(L"user32", "SetWindowPos", reinterpret_cast<LPVOID>(&SetWindowPosNoActivate),
                     reinterpret_cast<LPVOID*>(&oSetWindowPos));
    LockSetForegroundWindow(LSFW_LOCK);
    MH_CreateHookApi(L"user32", "CreateWindowExA", reinterpret_cast<LPVOID>(&NoActivateCreateWindowExA),
                     reinterpret_cast<LPVOID*>(&oCreateWindowExA));
    CreateThread(nullptr, 0, MuteLoop, reinterpret_cast<LPVOID>(1), 0, nullptr);
    util::Log(L"mod", "testmodus: geen geluid, geen focus of muis pakken");
}

// The patches only apply to iw3mp.exe loaded at its fixed base with readable code there.
bool IsIw3mp() {
    std::wstring exe = util::ModulePath(nullptr);
    std::wstring name = exe.substr(exe.find_last_of(L'\\') + 1);
    if (_wcsicmp(name.c_str(), L"iw3mp.exe") != 0) return false;
    if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    return VirtualQuery(reinterpret_cast<void*>(0x5776C1), &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT;
}

void EarlyInit() {
    std::wstring baseDir = util::ModuleDir(g_self);
    std::string ini = util::ReadTextFile(baseDir + L"\\cod4online.ini");
    std::wstring datPath = util::Widen(util::IniGet(ini, "dat"));
    std::wstring home = util::Widen(util::IniGet(ini, "home"));
    if (home.empty()) home = util::MyGamesDir();

    util::Log(L"mod", std::string("cod4-online ") + COD4ONLINE_VERSION + " geladen");
    // The pre-launcher shows this version (written before any VFS hook is active).
    util::WriteTextFile(home + L"\\mod-version.txt", COD4ONLINE_VERSION);
    if (MH_Initialize() != MH_OK) {
        util::Log(L"mod", "MinHook kon niet starten");
        return;
    }
    if (!datPath.empty()) vfs::Install(baseDir, home, datPath);
    registry::Install(home, baseDir);
    net::Install();
    steam::Configure(ini);
    if (IsIw3mp()) {
        patches::Apply();
        voice::Install();
        threads::Install();
    }
    // Real pixels on scaled displays (125%, 150%): sharp image and a window that fits the monitor.
    SetProcessDPIAware();
    if (util::IniGet(ini, "borderless") == "1") {
        overlay::SetBorderless(true);
        present::SetBorderless(IsIw3mp());
    }
    wchar_t test[8] = {};
    if (GetEnvironmentVariableW(L"COD4ONLINE_TESTMODE", test, 8) && test[0] == L'1') {
        g_testMode = true;
        EnableTestMode();
    } else {
        if (IsIw3mp()) mac::InstallMouse();
        if (IsIw3mp()) shaderwarm::Install();
        CreateThread(nullptr, 0, MuteLoop, nullptr, 0, nullptr);
    }
    MH_EnableHook(MH_ALL_HOOKS);
    // CoD4x takes over the game's entry point, so it must be loaded before WinMain runs.
    std::wstring cod4xDll = util::Widen(util::IniGet(ini, "cod4x"));
    if (!cod4xDll.empty() && IsIw3mp()) cod4x::Load(cod4xDll, home);
}

// Work that must not run under the loader lock: Steam and the overlay.
void LateInit() {
    if (g_lateInitDone) return;
    g_lateInitDone = true;
    steam::Start();
}

}  // namespace

extern "C" {

void* WINAPI Direct3DCreate9(UINT sdk) {
    LateInit();
    if (g_testMode || present::WantsEx()) {
        // The borderless window needs it for flip presentation. And on an invisible test desktop a plain Direct3D 9 device can fail with D3DERR_NOTAVAILABLE
        // (depends on the active GPU / display mode). The Ex variant has no such problem and the
        // game only uses the IDirect3D9 part of the interface (same approach as swat-4-online).
        using ExFn = HRESULT(WINAPI*)(UINT, void**);
        void* ex = nullptr;
        if (SUCCEEDED(reinterpret_cast<ExFn>(Real("Direct3DCreate9Ex"))(sdk, &ex)) && ex) {
            overlay::SetEx(true);
            overlay::OnDirect3DCreated(ex);
            return ex;
        }
    }
    using Fn = void*(WINAPI*)(UINT);
    void* d3d = reinterpret_cast<Fn>(Real("Direct3DCreate9"))(sdk);
    if (d3d && IsIw3mp()) mac::VsyncOnce(d3d);
    if (d3d) overlay::OnDirect3DCreated(d3d);
    return d3d;
}

HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, void** out) {
    LateInit();
    using Fn = HRESULT(WINAPI*)(UINT, void**);
    return reinterpret_cast<Fn>(Real("Direct3DCreate9Ex"))(sdk, out);
}

int WINAPI D3DPERF_BeginEvent(DWORD col, LPCWSTR name) {
    using Fn = int(WINAPI*)(DWORD, LPCWSTR);
    return reinterpret_cast<Fn>(Real("D3DPERF_BeginEvent"))(col, name);
}

int WINAPI D3DPERF_EndEvent() {
    using Fn = int(WINAPI*)();
    return reinterpret_cast<Fn>(Real("D3DPERF_EndEvent"))();
}

void WINAPI D3DPERF_SetMarker(DWORD col, LPCWSTR name) {
    using Fn = void(WINAPI*)(DWORD, LPCWSTR);
    reinterpret_cast<Fn>(Real("D3DPERF_SetMarker"))(col, name);
}

void WINAPI D3DPERF_SetRegion(DWORD col, LPCWSTR name) {
    using Fn = void(WINAPI*)(DWORD, LPCWSTR);
    reinterpret_cast<Fn>(Real("D3DPERF_SetRegion"))(col, name);
}

BOOL WINAPI D3DPERF_QueryRepeatFrame() {
    using Fn = BOOL(WINAPI*)();
    return reinterpret_cast<Fn>(Real("D3DPERF_QueryRepeatFrame"))();
}

void WINAPI D3DPERF_SetOptions(DWORD options) {
    using Fn = void(WINAPI*)(DWORD);
    reinterpret_cast<Fn>(Real("D3DPERF_SetOptions"))(options);
}

DWORD WINAPI D3DPERF_GetStatus() {
    using Fn = DWORD(WINAPI*)();
    return reinterpret_cast<Fn>(Real("D3DPERF_GetStatus"))();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        EarlyInit();
    } else if (reason == DLL_PROCESS_DETACH) {
        steam::Stop();
    }
    return TRUE;
}

}  // extern "C"