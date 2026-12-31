// Even frames with vsync in the borderless window. Windows only.
#pragma once

#include <windows.h>

namespace present {

void SetBorderless(bool on);
bool WantsEx();  // the game's Direct3D object must be the Ex variant: only that one has flip presentation

// CreateDevice and Reset. True: use this changed copy of the game's parameters (when that fails: the game's own, and call Off).
bool Adjust(const void* gameParams, void* changed);
void Off();
void OnDevice(void* device, HWND window);

}  // namespace present
