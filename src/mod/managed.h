// Direct3D 9Ex (needed to flip frames in a window) has no managed textures, and the game puts nearly all its textures there.
// Each one becomes a fixed texture on the video card, filled through a copy in normal memory, as Direct3D itself did.
#pragma once

#include <d3d9.h>

namespace managed {

// After every CreateDevice. Without 9Ex the device has managed textures of its own and nothing changes.
void OnDevice(IDirect3DDevice9* device);
// The game is about to let go of its device.
void Forget();
// A number to fill in for a failed call; test runs only: COD4ONLINE_TEST_FAIL=<call>:<first>[-<last>][,...]
bool TestFails(const char* call);
// One line in mod.log with the free address space of the game.
void LogMemory(const char* when);

}  // namespace managed
