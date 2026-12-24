#pragma once

// What only a Mac needs. OnMac() is false on Windows and with Wine on Linux; nothing here does anything there.
namespace mac {

bool OnMac();

// Gets the Direct3D object before the game makes its device with it. The first start with mtld3d (Mach9) turns vsync on, once.
void VsyncOnce(void* d3d);

}  // namespace mac
