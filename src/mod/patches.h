#pragma once

#include <cstdint>

namespace patches {

// Applies the iw3mp.exe 1.7 byte patches (only when the original bytes match).
void Apply();

// Points the call at `at` to newTarget, only when it goes to expectTarget now. `what` is the line in mod.log.
bool ReplaceCall(uintptr_t at, uintptr_t expectTarget, void* newTarget, const char* what);

}  // namespace patches
