#pragma once

namespace overlay {

// Called with the IDirect3D9 the game just created; hooks device creation to draw the version.
void OnDirect3DCreated(void* d3d);

// Borderless window instead of exclusive fullscreen: the game runs windowed (r_fullscreen 0)
// and the mod turns its window into a borderless window over the whole monitor. Alt-tab is
// then instant and never loses the Direct3D device.
void SetBorderless(bool on);

// The device comes from Direct3DCreate9Ex (no managed pool).
void SetEx(bool on);

}  // namespace overlay