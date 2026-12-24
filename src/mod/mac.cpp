// Mac only: which host this is, and vsync at the first start.
#include "mac.h"

#include <windows.h>
#include <d3d9.h>
#include <shlwapi.h>

#include <cstring>

#include "../common/util.h"

extern "C" {
// cdecl bridges to the game's register-based dvar functions. CoD4x keeps both and replaces what they call.
void* __cdecl cod4o_RegisterBool(const char* name, int flags, const char* description, int value);
void __cdecl cod4o_SetBool(void* dvar, int value);
}

__asm__(
    ".text\n"
    // Dvar_RegisterVariant: eax=name, push limits (8 bytes), value (16 bytes), description, flags, type 0 = bool
    ".globl _cod4o_RegisterBool\n"
    "_cod4o_RegisterBool:\n"
    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %ecx\n"
    "  movl 12(%esp), %edx\n"
    "  pushl $0\n"
    "  pushl $0\n"
    "  pushl $0\n"
    "  pushl $0\n"
    "  pushl $0\n"
    "  pushl 36(%esp)\n"  // value
    "  pushl %edx\n"
    "  pushl %ecx\n"
    "  pushl $0\n"
    "  movl $0x56C350, %ecx\n"
    "  call *%ecx\n"
    "  addl $36, %esp\n"
    "  ret\n"
    // Dvar_SetBool: eax=dvar, cl=value, push source 0 (the engine itself: a latched dvar changes at once)
    ".globl _cod4o_SetBool\n"
    "_cod4o_SetBool:\n"
    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %ecx\n"
    "  pushl $0\n"
    "  movl $0x56C8B0, %edx\n"
    "  call *%edx\n"
    "  addl $4, %esp\n"
    "  ret\n");

namespace mac {

// ntdll of Wine exports wine_get_host_version ("Darwin" on macOS); Windows has no such export.
bool OnMac() {
    static const bool mac = [] {
        using HostFn = void(__cdecl*)(const char**, const char**);
        auto host = reinterpret_cast<HostFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_host_version"));
        const char *system = nullptr, *release = nullptr;
        if (host) host(&system, &release);
        return system && std::strcmp(system, "Darwin") == 0;
    }();
    return mac;
}

// The game's first start picks its settings itself and saves r_vsync 0. On a Mac's fixed 60 Hz screen that tears. So vsync goes on once;
// cod4o_macVsyncDone, saved in the same config, remembers it and after that only the player's choice counts.
void VsyncOnce(void* d3d) {
    struct Dvar {
        const char *name, *description;
        WORD flags;
        BYTE type, modified;
        BYTE on;
    };
    static const unsigned char kRegister[] = {0x53, 0x8B, 0x5C, 0x24, 0x10}, kSet[] = {0x83, 0xEC, 0x10, 0x80, 0x78, 0x0A};
    constexpr int kArchive = 1;
    if (!OnMac() || !d3d) return;
    if (std::memcmp(reinterpret_cast<void*>(0x56C350), kRegister, sizeof(kRegister)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(0x56C8B0), kSet, sizeof(kSet)) != 0) {
        util::Log(L"mod", "mac: vsync overgeslagen (andere exe-versie?)");
        return;
    }
    Dvar* vsync = *reinterpret_cast<Dvar**>(0xD5695DC);  // r_vsync, once the renderer registered it
    D3DADAPTER_IDENTIFIER9 id{};
    if (!vsync || vsync->type != 0 || FAILED(static_cast<IDirect3D9*>(d3d)->GetAdapterIdentifier(0, 0, &id)) ||
        std::strcmp(id.Driver, "mtld3d") != 0)
        return;
    auto* done = static_cast<Dvar*>(cod4o_RegisterBool("cod4o_macVsyncDone", kArchive, "Vsync was turned on once for the Mac", 0));
    if (!done || done->on) return;
    // A start that says itself what vsync must be ("+set r_vsync 0") is a choice too.
    const bool chosen = StrStrIA(GetCommandLineA(), "r_vsync") != nullptr;
    if (!chosen) cod4o_SetBool(vsync, 1);
    cod4o_SetBool(done, 1);
    util::Log(L"mod", chosen ? "mac: eerste start, vsync gelaten zoals gekozen" : "mac: eerste start, vsync aangezet; hierna telt de keuze van de speler");
}

}  // namespace mac
