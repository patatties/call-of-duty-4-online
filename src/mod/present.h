// Even frames with vsync on, in a window and in fullscreen. Windows only; see present.cpp.
#pragma once

#include <d3d9.h>

#include <string>

namespace present {

// Where the note of Avoid goes.
void SetHome(const std::wstring& folder);
// Wine, so also the Mac app: shows frames in its own way, nothing here does anything there.
bool Wine();

// The device for the game: flipped frames for a window with vsync, the plain device for everything else and whenever that fails.
// "plain" makes the plain one. Returns what the game must get.
using Maker = HRESULT (*)(void* context, D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** device);
HRESULT Create(UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags, D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** device, Maker plain,
               void* context);
// Before and after the game resets its device.
D3DPRESENT_PARAMETERS* BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params, D3DPRESENT_PARAMETERS* changed);
void AfterReset(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS* params, HRESULT result);
// The device goes away: let go of our surfaces.
void Forget();
// Direct3D 9Ex failed at something the plain device can do: this version uses the plain one from the next start on.
void Avoid(const char* why);

}  // namespace present
