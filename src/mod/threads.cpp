// With r_gpuSync "adaptive" (the default) the game ties its game thread to the first processor core and its render thread
// to the last one (0x50b710; CoD4x calls the same code). When another program uses that first core, the game waits for it
// while other cores are free, and the picture stops for 10-30 ms.
// It does so because adaptive compares rdtsc values between those two threads (0x5f513a, 0x630f66). In 2007 every core could
// have its own count; today's processors have one for all cores. The game clock itself is timeGetTime, the same on every core.
#include "threads.h"

#include <windows.h>

#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "mac.h"

namespace threads {
namespace {

decltype(&SetThreadAffinityMask) oSetThreadAffinityMask;

DWORD_PTR WINAPI hkSetThreadAffinityMask(HANDLE thread, DWORD_PTR mask) {
    struct Dvar {
        const char *name, *description;
        WORD flags;
        BYTE type, modified;
        int value;
    };
    const HANDLE game = *reinterpret_cast<HANDLE*>(0x14E89C0), render = *reinterpret_cast<HANDLE*>(0x14E89C4);
    const Dvar* lock = *reinterpret_cast<Dvar**>(0x1476EE8);  // sys_lockThreads: a player who sets it asks for fixed cores
    const bool oneCore = mask && !(mask & (mask - 1));
    if (oneCore && render && (thread == game || thread == render) && lock && lock->value == 0) {
        // The cores the process may use now, so a choice made in Task Manager stays.
        DWORD_PTR process = 0, system = 0;
        if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) {
            static bool logged = false;
            if (!logged) util::Log(L"mod", "speldraad en renderdraad niet vast op een processorkern");
            logged = true;
            mask = process;
        }
    }
    return oSetThreadAffinityMask(thread, mask);
}

}  // namespace

void Install() {
    if (mac::OnMac()) return;  // macOS has no fixed cores: Wine only remembers the mask there
    if (MH_CreateHookApi(L"kernel32", "SetThreadAffinityMask", reinterpret_cast<LPVOID>(&hkSetThreadAffinityMask),
                         reinterpret_cast<LPVOID*>(&oSetThreadAffinityMask)) != MH_OK)
        util::Log(L"mod", "processorkernen: hook mislukt");
}

}  // namespace threads
