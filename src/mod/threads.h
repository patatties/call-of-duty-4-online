// Keeps the game thread and the render thread off a fixed processor core.
#pragma once

namespace threads {
void Install();  // MinHook must be started; before the game runs
}
