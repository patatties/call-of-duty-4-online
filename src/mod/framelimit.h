#pragma once

#include <windows.h>

namespace framelimit {

// Vsync is on in the borderless window: the game's own limit of 85 may not be what holds the frames back.
void AboveRefreshOnce(HWND window);

}  // namespace framelimit
