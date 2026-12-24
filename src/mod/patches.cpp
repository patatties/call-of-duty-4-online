// Small byte patches in iw3mp.exe 1.7 (build 568). Each patch checks the original bytes
// first, so another exe version is left alone.
#include "patches.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "../common/util.h"
#include "mac.h"

namespace patches {
namespace {

bool Patch(uintptr_t at, const unsigned char* expect, size_t n, const unsigned char* with, size_t m,
           const char* what) {
    auto* p = reinterpret_cast<unsigned char*>(at);
    if (std::memcmp(p, expect, n) != 0) {
        util::Log(L"mod", std::string("patch overgeslagen (andere exe-versie?): ") + what);
        return false;
    }
    DWORD old;
    VirtualProtect(p, m, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(p, with, m);
    VirtualProtect(p, m, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, m);
    util::Log(L"mod", std::string("patch toegepast: ") + what);
    return true;
}

}  // namespace

// ---- mouse clicks on menu items outside the menu's own rect ------------------------------
// Menu_HandleKey (0x550f10) treats a mouse click as "out of bounds" when the cursor is not
// inside the menu's rect, and then never hands it to the focused item. On screens wider
// than 16:9 (3440x1440 and other ultrawides) the Create a Class buttons sit outside that
// rect: hovering focuses them, but a click does nothing (Enter still works). We replace the
// rect test there with one that also counts the menu's visible items as "inside".
namespace {

constexpr uintptr_t kRectContainsPoint = 0x54BB10;  // eax=localClient, edx=rect, push y, push x
constexpr uintptr_t kMenuRectTestCall = 0x551059;   // call Rect_ContainsPoint(&menu->rect)

}  // namespace
}  // namespace patches

extern "C" {
// cdecl bridge to the game's register-based Rect_ContainsPoint.
int __cdecl cod4o_RectContains(int localClient, const void* rect, float x, float y);
int __cdecl cod4o_MenuOrItemContains(int localClient, const unsigned char* rect, float x, float y);
void cod4o_MenuRectTest();
void cod4o_VoiceChannelFrame();
}

__asm__(
    ".text\n"
    ".globl _cod4o_RectContains\n"
    "_cod4o_RectContains:\n"
    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %edx\n"
    "  pushl 16(%esp)\n"   // y
    "  pushl 16(%esp)\n"   // x
    "  movl $0x54BB10, %ecx\n"
    "  call *%ecx\n"
    "  addl $8, %esp\n"
    "  ret\n"
    // Called in place of Rect_ContainsPoint: same registers and stack, caller pops x and y.
    ".globl _cod4o_MenuRectTest\n"
    "_cod4o_MenuRectTest:\n"
    "  pushl 8(%esp)\n"    // y
    "  pushl 8(%esp)\n"    // x
    "  pushl %edx\n"       // rect
    "  pushl %eax\n"       // localClient
    "  call _cod4o_MenuOrItemContains\n"
    "  addl $16, %esp\n"
    "  ret\n"
    // Called in place of 0x4ecf20 for each of the 64 voice channels (eax). Without a sound device they were never made.
    ".globl _cod4o_VoiceChannelFrame\n"
    "_cod4o_VoiceChannelFrame:\n"
    "  testl %eax, %eax\n"
    "  jz 1f\n"
    "  movl $0x4ECF20, %ecx\n"
    "  jmp *%ecx\n"
    "1: ret\n");

// rect is &menu->window.rect (menu + 4). Item layout as used by the game at 0x554e50:
// menu+0xa4 item count, menu+0x118 item pointers; item+4 rect, item+0x4c flags
// (0x100000 = decoration), item+0x50+lc*4 dynamic flags (0x4004 = visible).
extern "C" int __cdecl cod4o_MenuOrItemContains(int lc, const unsigned char* rect, float x, float y) {
    if (cod4o_RectContains(lc, rect, x, y)) return 1;
    if (lc < 0 || lc > 3) return 0;
    const unsigned char* menu = rect - 4;
    int count = *reinterpret_cast<const int*>(menu + 0xA4);
    auto* const* items = *reinterpret_cast<const unsigned char* const* const*>(menu + 0x118);
    if (!items || count <= 0 || count > 512) return 0;
    for (int i = 0; i < count; ++i) {
        const unsigned char* item = items[i];
        if (!item) continue;
        if (!(*reinterpret_cast<const unsigned*>(item + 0x50 + lc * 4) & 0x4004)) continue;
        if (*reinterpret_cast<const unsigned*>(item + 0x4C) & 0x100000) continue;
        if (cod4o_RectContains(lc, item + 4, x, y)) return 1;
    }
    return 0;
}

namespace patches {
namespace {

bool PatchCall(uintptr_t at, uintptr_t expectTarget, void* newTarget, const char* what) {
    unsigned char expect[5] = {0xE8};
    int32_t rel = static_cast<int32_t>(expectTarget - (at + 5));
    std::memcpy(expect + 1, &rel, 4);
    unsigned char with[5] = {0xE8};
    rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(newTarget) - (at + 5));
    std::memcpy(with + 1, &rel, 4);
    return Patch(at, expect, 5, with, 5, what);
}

}  // namespace

void Apply() {
    // PunkBuster no longer exists. Skip the "MPUI_NOPUNKBUSTER" popup and console error when
    // its client/server init fails; PunkBuster simply stays off, as when the init failed before.
    //   5776c1: test al,al / jne +0A / mov eax,"MPUI_NOPUNKBUSTER"   -> jmp +0A
    //   5776d4: test al,al / jne +19 / push "Unable to initialize..." -> jmp +19
    static const unsigned char kClient[] = {0x84, 0xC0, 0x75, 0x0A, 0xB8, 0xCC, 0x2E, 0x6D, 0x00};
    static const unsigned char kServer[] = {0x84, 0xC0, 0x75, 0x19, 0x68, 0xA0, 0x52, 0x6F, 0x00};
    static const unsigned char kJmp[] = {0xEB};
    if (std::memcmp(reinterpret_cast<void*>(0x5776C1), kClient, sizeof(kClient)) == 0 &&
        std::memcmp(reinterpret_cast<void*>(0x5776D4), kServer, sizeof(kServer)) == 0) {
        Patch(0x5776C3, kClient + 2, 1, kJmp, 1, "geen PunkBuster-melding (client)");
        Patch(0x5776D6, kServer + 2, 1, kJmp, 1, "geen PunkBuster-melding (server)");
    } else {
        util::Log(L"mod", "PunkBuster-patch overgeslagen: onbekende iw3mp.exe");
    }

    PatchCall(kMenuRectTestCall, kRectContainsPoint, reinterpret_cast<void*>(&cod4o_MenuRectTest),
              "muisklik op menu-items buiten het menuvak (ultrawide, Create a Class)");

    // The voice channels are only made with a playback device. The game uses them without looking: every frame, and when its sound stops
    // (there it looks at the recording device instead of at the channel).
    //   57abc1: cmp [0xd5ec42e],bl / mov esi,[edi] / je 57abdd   -> mov esi,[edi] / test esi,esi / je 57abdd
    static const unsigned char kStop[] = {0x38, 0x1D, 0x2E, 0xC4, 0x5E, 0x0D, 0x8B, 0x37, 0x74, 0x12};
    static const unsigned char kStopFixed[] = {0x8B, 0x37, 0x85, 0xF6, 0x74, 0x16, 0x90, 0x90, 0x90, 0x90};
    PatchCall(0x57AE97, 0x4ECF20, reinterpret_cast<void*>(&cod4o_VoiceChannelFrame), "voicechat zonder geluidsapparaat (per beeld)");
    Patch(0x57ABC1, kStop, sizeof(kStop), kStopFixed, sizeof(kStopFixed), "voicechat zonder geluidsapparaat (afsluiten)");

    // At every start the game compares this computer with the one it chose its settings for, and asks "Set Optimal Settings?" when the CPU
    // speed (measured again each time), the memory or the video card changed. On a Mac that measurement differs by more than the allowed 10%
    // between two starts, so there the speed is left out. Memory and video card are the same at every start and are still compared.
    //   5766d6: mov ecx,[sys_configureGHz] / fld [ecx+0c] / fld measured   -> jmp 57670c (the memory)
    static const unsigned char kSpeed[] = {0x8B, 0x0D, 0xE0, 0x5F, 0xC1, 0x0C, 0xD9, 0x41, 0x0C, 0xDD, 0x05, 0x18, 0x78, 0xC1, 0x0C};
    static const unsigned char kSkipSpeed[] = {0xEB, 0x34};
    if (mac::OnMac())
        Patch(0x5766D6, kSpeed, sizeof(kSpeed), kSkipSpeed, sizeof(kSkipSpeed), "mac: geen instellingenvraag door een wisselende snelheidsmeting");
}

}  // namespace patches
