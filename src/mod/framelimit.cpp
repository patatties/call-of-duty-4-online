// The game starts with com_maxfps 85. With vsync on a faster screen that leaves refreshes without a new picture, so vsync has to set the pace.
// Once, and only while the limit is still 85, it goes to just above the refresh rate of the screen. cod4o_limitDone, saved in the same config,
// remembers it: after that only the player's choice counts, also when that is 85.
#include "framelimit.h"

#include <shlwapi.h>

#include <cstring>
#include <string>

#include "../common/util.h"

extern "C" {
// cdecl bridges to the game's register-based dvar functions, see mac.cpp.
void* __cdecl cod4o_RegisterBool(const char* name, int flags, const char* description, int value);
void __cdecl cod4o_SetBool(void* dvar, int value);
void __cdecl cod4o_SetInt(void* dvar, int value);
}

__asm__(
    ".text\n"
    // Dvar_SetInt: ecx=value, push source 0 (the engine itself), push dvar
    ".globl _cod4o_SetInt\n"
    "_cod4o_SetInt:\n"
    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %ecx\n"
    "  pushl $0\n"
    "  pushl %eax\n"
    "  movl $0x56C900, %edx\n"
    "  call *%edx\n"
    "  addl $8, %esp\n"
    "  ret\n");

namespace framelimit {

void AboveRefreshOnce(HWND window) {
    struct Dvar {
        const char *name, *description;
        WORD flags;
        BYTE type, modified;
        union {
            BYTE on;
            int value;
        };
    };
    static const unsigned char kRegister[] = {0x53, 0x8B, 0x5C, 0x24, 0x10}, kSetBool[] = {0x83, 0xEC, 0x10, 0x80, 0x78, 0x0A},
                               kSetInt[] = {0x83, 0xEC, 0x28, 0x53, 0x8B, 0x5C};
    constexpr int kArchive = 1, kGameDefault = 85;
    Dvar* limit = *reinterpret_cast<Dvar**>(0x1476EF8);  // com_maxfps
    if (!limit || limit->type != 5 || limit->value != kGameDefault || std::memcmp(reinterpret_cast<void*>(0x56C350), kRegister, sizeof(kRegister)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(0x56C8B0), kSetBool, sizeof(kSetBool)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(0x56C900), kSetInt, sizeof(kSetInt)) != 0)
        return;
    // A start that says itself what the limit must be is a choice too.
    if (StrStrIA(GetCommandLineA(), "com_maxfps")) return;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info) ||
        !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) || mode.dmDisplayFrequency < 50)
        return;
    // The game limits in whole milliseconds. A tenth below the time of one refresh leaves the pace to vsync.
    int ms = static_cast<int>(900 / mode.dmDisplayFrequency);
    if (ms < 1) ms = 1;
    const int above = 1000 / ms;
    if (above <= kGameDefault) return;  // 60 and 75 Hz: 85 is above it already
    auto* done = static_cast<Dvar*>(cod4o_RegisterBool("cod4o_limitDone", kArchive, "The frame limit was put above the refresh rate once", 0));
    if (!done || done->on) return;
    cod4o_SetInt(limit, above);
    cod4o_SetBool(done, 1);
    util::Log(L"mod", "limiet van 85 naar " + std::to_string(above) + " (scherm " + std::to_string(mode.dmDisplayFrequency) +
                          " Hz, vsync aan); hierna telt de keuze van de speler");
}

}  // namespace framelimit
