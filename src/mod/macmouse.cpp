// In-game mouse on a Mac: Wine on a macOS host only.
//
// IN_MouseMove (0x575fb0; CoD4x has its own copy) reads the pointer, takes its distance to the window centre as the motion of this frame and
// puts the pointer back in the centre. Wine's Mac driver throws away every mouse event with a time stamp from before such a jump. Measured at
// 60 fps with vsync: the view stood still in 65% of the frames while turning and got the motion of three frames at once; without vsync about
// a quarter of the motion was lost.
//
// Here the hidden pointer just moves over the window. The motion comes from the mouse events (a low-level mouse hook on a thread of its own),
// spread evenly over the frames (macmouse_motion.h), and the game's own GetCursorPos and SetCursorPos calls work on a pointer that exists only
// for the game: it moves by that motion and "jumps" back without a real jump. So the game's code and CoD4x's copy need no change, and
// sensitivity, m_yaw, m_pitch and m_filter work as before. The real pointer goes back to the middle when the hand rests, or when it comes near
// the edge. In menus both calls are the plain ones. CoD4x's raw_input 1 does not come here.
#include "mac.h"

#include <windows.h>

#include <cmath>
#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "macmouse_motion.h"

namespace mac {
namespace {

using macmouse::Motion;
using macmouse::Pointer;
using macmouse::REST_MS;

decltype(&GetCursorPos) oGetCursorPos = nullptr;
decltype(&SetCursorPos) oSetCursorPos = nullptr;

// ---- the event thread -------------------------------------------------------------------
Motion g_motion;
Pointer g_pointer;
RECT g_area = {-32768, -32768, 32767, 32767};  // our ClipCursor rectangle in game
volatile LONG g_running = 0;
volatile LONG g_dx = 0, g_dy = 0;  // motion not used yet that is not in g_motion
volatile LONG g_movedAt = 0;       // the last event, ms
volatile LONG g_playing = 0;       // the game has the pointer: hidden, kept inside g_area

double NowMs() {
    static const double perMs = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart / 1000.0;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart / perMs;
}
// Whole ms for the variables both threads use. It wraps: a Mac that is on for 25 days is past the end of a LONG.
LONG WholeMs(double ms) { return static_cast<LONG>(static_cast<LONGLONG>(ms)); }

HWND GameWindow() { return *reinterpret_cast<HWND*>(0xCC1B6FC); }

// Nothing here may ask Wine for the pointer: the Mac driver's main thread waits for the answer of this hook.
LRESULT CALLBACK MouseEvent(int code, WPARAM msg, LPARAM lp) {
    if (code == HC_ACTION && msg == WM_MOUSEMOVE) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        const double now = NowMs();
        bool fromMiddle;
        POINT d = g_pointer.motion(m->pt, WholeMs(now), g_area, &fromMiddle);
        g_movedAt = WholeMs(now);
        if (!g_motion.push(m->time, now, d.x, d.y, fromMiddle)) {
            InterlockedExchangeAdd(&g_dx, d.x);
            InterlockedExchangeAdd(&g_dy, d.y);
        }
    }
    return CallNextHookEx(nullptr, code, msg, lp);
}

bool Release() {
    if (!InterlockedExchange(&g_playing, 0)) return false;
    ClipCursor(nullptr);
    g_area = {-32768, -32768, 32767, 32767};
    return true;
}

DWORD WINAPI EventThread(LPVOID) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&MouseEvent), &self);
    if (!SetWindowsHookExW(WH_MOUSE_LL, MouseEvent, self, 0)) {
        util::Log(L"mod", "mac: geen muisgebeurtenissen (fout " + std::to_string(GetLastError()) + "), muis blijft zoals in het spel");
        return 1;
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    InterlockedExchange(&g_running, 1);
    util::Log(L"mod", "mac: muis in het spel loopt op de muisgebeurtenissen, gelijk verdeeld over de beelden");
    for (;;) {  // also without events: Wine skips the hook of a thread that left its queue alone for 5 s
        MSG msg;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        // the game does not ask for the pointer while another window has the focus
        if (g_playing && GetForegroundWindow() != GameWindow()) Release();
    }
}

// ---- the game's thread ------------------------------------------------------------------
POINT g_at;           // where the game thinks the pointer is
bool g_owed = false;  // the game put the pointer there itself, but the real one is somewhere else

// The test of CL_MouseEvent (0x463380): the motion turns the view, no menu has the pointer.
bool InGame() {
    if (!(*reinterpret_cast<const BYTE*>(0xC5F8F8) & 0x10)) return true;
    if (*reinterpret_cast<const int*>(0xCAEFAA0) == 10) return true;  // scoreboard
    const auto* bypass = *reinterpret_cast<const BYTE* const*>(0x8F1510);  // cl_bypassMouseInput
    return bypass && bypass[0xC];
}
bool GameThread() { return g_running && GetWindowThreadProcessId(GameWindow(), nullptr) == GetCurrentThreadId(); }

// When this frame started. The game asks for the pointer twice in a frame, com_frameTime tells them apart.
double FrameStart() {
    static int frame = 0;
    static double start = 0.0;
    const int now = *reinterpret_cast<const volatile int*>(0x1476EFC);
    if (now != frame || start == 0.0) {
        frame = now;
        start = NowMs();
    }
    return start;
}

// Wine before 12 hands mouse events over when the game asks for messages, and only when it asks for every kind of input
// (winemac.drv event.c, get_event_mask): QS_ALLINPUT with touch and pen, whatever Windows version this file is built for.
constexpr UINT kAllInput = 0x1CFF;

// The motion of this frame, and the real pointer kept inside the window.
void Play(HWND wnd) {
    GetQueueStatus(kAllInput);
    int dx = 0, dy = 0;
    g_motion.take(FrameStart(), &dx, &dy);
    dx += InterlockedExchange(&g_dx, 0);
    dy += InterlockedExchange(&g_dy, 0);
    RECT rc, cur;
    if (!GetClientRect(wnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
    // a little away from the edges: the menu bar, the Dock and the hot corners stay out of the way
    RECT area = {rc.right / 16, rc.bottom / 16, rc.right - rc.right / 16, rc.bottom - rc.bottom / 16};
    POINT middle = {rc.right / 2, rc.bottom / 2};
    MapWindowPoints(wnd, nullptr, reinterpret_cast<POINT*>(&area), 2);
    MapWindowPoints(wnd, nullptr, &middle, 1);
    const bool first = !InterlockedExchange(&g_playing, 1);
    if (first || !EqualRect(&area, &g_area) || !GetClipCursor(&cur) || !EqualRect(&cur, &area)) {
        ClipCursor(&area);
        g_area = area;
    }
    const bool rest = WholeMs(NowMs()) - g_movedAt > static_cast<LONG>(REST_MS);
    const double away = std::max(std::fabs(static_cast<double>(g_pointer.x) - middle.x) / rc.right,
                                 std::fabs(static_cast<double>(g_pointer.y) - middle.y) / rc.bottom);
    if (first || (!g_pointer.back && away > (rest ? 0.05 : 0.36))) {
        g_pointer.middle = middle;
        g_pointer.backAt = WholeMs(NowMs());
        InterlockedExchange(&g_pointer.back, 1);
        oSetCursorPos(middle.x, middle.y);
        if (!rest) g_motion.putBack = NowMs();
    }
    if (first) {  // back from a menu or another window: what moved before does not turn the view
        g_motion.start();
        return;
    }
    g_at.x += dx;
    g_at.y += dy;
}

BOOL WINAPI hkGetCursorPos(LPPOINT p) {
    if (!p || !GameThread()) return oGetCursorPos(p);
    HWND wnd = GameWindow();
    if (InGame() && GetForegroundWindow() == wnd) {
        Play(wnd);
        *p = g_at;
        return TRUE;
    }
    if (Release() && g_owed) oSetCursorPos(g_at.x, g_at.y);  // a menu opens: the pointer is where the game put it
    g_owed = false;
    const BOOL ok = oGetCursorPos(p);
    if (ok) g_at = *p;
    return ok;
}

BOOL WINAPI hkSetCursorPos(int x, int y) {
    if (!GameThread()) return oSetCursorPos(x, y);
    g_at = {x, y};
    g_owed = g_playing && InGame();
    return g_owed ? TRUE : oSetCursorPos(x, y);
}

}  // namespace

void InstallMouse() {
    static const unsigned char kMouseMove[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x08, 0x56, 0x57, 0xFF, 0x15, 0x88, 0x12, 0x69, 0x00};
    if (!OnMac()) return;
    if (std::memcmp(reinterpret_cast<void*>(0x575FB0), kMouseMove, sizeof(kMouseMove)) != 0 ||
        MH_CreateHookApi(L"user32", "GetCursorPos", reinterpret_cast<LPVOID>(&hkGetCursorPos), reinterpret_cast<LPVOID*>(&oGetCursorPos)) != MH_OK ||
        MH_CreateHookApi(L"user32", "SetCursorPos", reinterpret_cast<LPVOID>(&hkSetCursorPos), reinterpret_cast<LPVOID*>(&oSetCursorPos)) != MH_OK) {
        util::Log(L"mod", "mac: muis blijft zoals in het spel (andere exe-versie?)");
        return;
    }
    g_motion.reset();
    HANDLE t = CreateThread(nullptr, 0, EventThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace mac
