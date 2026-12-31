// See managed.h. A texture that cannot be made never becomes an error window: it is tried again, then made smaller, and as a last
// resort it is left out of the picture. The next start then uses plain Direct3D 9 (present::Avoid).
#include "managed.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "present.h"

namespace managed {
namespace {

void Log(const char* format, ...) {
    char text[300];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    util::Log(L"mod", text);
}

// {5D0F1B52-6C1B-4A55-9C0E-0C0D4F9E7A31}
const GUID kCopy = {0x5D0F1B52, 0x6C1B, 0x4A55, {0x9C, 0x0E, 0x0C, 0x0D, 0x4F, 0x9E, 0x7A, 0x31}};

IDirect3DDevice9* g_device = nullptr;  // only while it is a 9Ex device; not a reference

struct Size {
    UINT width, height, depth, levels;  // levels: the real number
    D3DFORMAT format;
    D3DRESOURCETYPE type;
};

bool Compressed(D3DFORMAT f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5; }

// Travels with the texture as private data, so it goes when the texture goes.
struct Copy : IUnknown {
    Size size{};
    UINT skip = 0;                             // the texture on the card misses this many of the largest levels
    IDirect3DBaseTexture9* memory = nullptr;   // system memory, made at the first lock
    CRITICAL_SECTION lock;
    UINT written = 0;
    LONG refs = 1;

    Copy() { InitializeCriticalSection(&lock); }
    virtual ~Copy() {
        if (memory) memory->Release();
        DeleteCriticalSection(&lock);
    }
    HRESULT WINAPI QueryInterface(REFIID, void** out) override {
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return InterlockedIncrement(&refs); }
    ULONG WINAPI Release() override {
        const LONG left = InterlockedDecrement(&refs);
        if (!left) delete this;
        return left;
    }
};

struct Locked {
    CRITICAL_SECTION* s;
    explicit Locked(CRITICAL_SECTION* c) : s(c) { EnterCriticalSection(s); }
    ~Locked() { LeaveCriticalSection(s); }
};

Copy* CopyOf(IDirect3DResource9* texture) {
    if (!g_device) return nullptr;
    Copy* copy = nullptr;
    DWORD bytes = sizeof(copy);
    return SUCCEEDED(texture->GetPrivateData(kCopy, &copy, &bytes)) ? copy : nullptr;  // with a reference
}

using CreateTextureFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CreateVolumeFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
using CreateCubeFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
using CreateVbFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
using CreateIbFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
CreateTextureFn oCreateTexture = nullptr;
CreateVolumeFn oCreateVolume = nullptr;
CreateCubeFn oCreateCube = nullptr;
CreateVbFn oCreateVb = nullptr;
CreateIbFn oCreateIb = nullptr;

HRESULT Make(IDirect3DDevice9* d, const Size& s, UINT skip, DWORD usage, D3DPOOL pool, IDirect3DBaseTexture9** out) {
    *out = nullptr;
    if (pool == D3DPOOL_DEFAULT && TestFails(skip ? "smaller" : "texture")) return E_FAIL;
    const UINT w = std::max(1u, s.width >> skip), h = std::max(1u, s.height >> skip), z = std::max(1u, s.depth >> skip), n = s.levels - skip;
    if (s.type == D3DRTYPE_CUBETEXTURE) return oCreateCube(d, w, n, usage, s.format, pool, reinterpret_cast<IDirect3DCubeTexture9**>(out), nullptr);
    if (s.type == D3DRTYPE_VOLUMETEXTURE) return oCreateVolume(d, w, h, z, n, usage, s.format, pool, reinterpret_cast<IDirect3DVolumeTexture9**>(out), nullptr);
    return oCreateTexture(d, w, h, n, usage, s.format, pool, reinterpret_cast<IDirect3DTexture9**>(out), nullptr);
}

void HookLocks(IDirect3DBaseTexture9* texture, D3DRESOURCETYPE type);

HRESULT Create(IDirect3DDevice9* d, UINT width, UINT height, UINT depth, UINT levels, DWORD usage, D3DFORMAT format, D3DRESOURCETYPE type,
               IDirect3DBaseTexture9** out) {
    UINT full = 1;
    for (UINT n = std::max(width, std::max(height, depth)); n > 1; n /= 2) ++full;
    const Size size{width, height, depth, levels ? std::min(levels, full) : full, format, type};
    UINT skip = 0;
    HRESULT first = Make(d, size, 0, usage, D3DPOOL_DEFAULT, out), hr = first;
    if (FAILED(hr)) {
        Log("beeld: textuur %ux%ux%u formaat %x mislukt: %08lx", width, height, depth, format, first);
        static bool logged = false;
        if (!logged) LogMemory("bij de eerste mislukte textuur");
        logged = true;
        // The card may still be busy freeing the textures of the previous map.
        for (int i = 0; FAILED(hr) && i < 3; ++i) {
            Sleep(20);
            hr = Make(d, size, 0, usage, D3DPOOL_DEFAULT, out);
        }
        while (FAILED(hr) && skip + 1 < size.levels && skip < 4) hr = Make(d, size, ++skip, usage, D3DPOOL_DEFAULT, out);
        if (FAILED(hr)) {
            // Not drawn, but the game can fill it and goes on.
            hr = Make(d, size, 0, 0, D3DPOOL_SYSTEMMEM, out);
            Log("beeld: textuur blijft weg uit het beeld (%08lx)", hr);
            present::Avoid("textuur");
            return FAILED(hr) ? first : hr;
        }
        Log("beeld: textuur alsnog gemaakt, %u niveaus kleiner", skip);
        if (skip) present::Avoid("textuur");
    }
    Copy* copy = new Copy;
    copy->size = size;
    copy->skip = skip;
    hr = (*out)->SetPrivateData(kCopy, static_cast<IUnknown*>(copy), sizeof(IUnknown*), D3DSPD_IUNKNOWN);
    copy->Release();
    if (FAILED(hr)) {
        (*out)->Release();
        *out = nullptr;
        return hr;
    }
    HookLocks(*out, type);
    return S_OK;
}

HRESULT WINAPI hkCreateTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared) {
    if (d == g_device && pool == D3DPOOL_MANAGED && out)
        return Create(d, w, h, 1, levels, usage, f, D3DRTYPE_TEXTURE, reinterpret_cast<IDirect3DBaseTexture9**>(out));
    return oCreateTexture(d, w, h, levels, usage, f, pool, out, shared);
}
HRESULT WINAPI hkCreateVolume(IDirect3DDevice9* d, UINT w, UINT h, UINT z, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DVolumeTexture9** out,
                              HANDLE* shared) {
    if (d == g_device && pool == D3DPOOL_MANAGED && out)
        return Create(d, w, h, z, levels, usage, f, D3DRTYPE_VOLUMETEXTURE, reinterpret_cast<IDirect3DBaseTexture9**>(out));
    return oCreateVolume(d, w, h, z, levels, usage, f, pool, out, shared);
}
HRESULT WINAPI hkCreateCube(IDirect3DDevice9* d, UINT edge, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DCubeTexture9** out, HANDLE* shared) {
    if (d == g_device && pool == D3DPOOL_MANAGED && out)
        return Create(d, edge, edge, 1, levels, usage, f, D3DRTYPE_CUBETEXTURE, reinterpret_cast<IDirect3DBaseTexture9**>(out));
    return oCreateCube(d, edge, levels, usage, f, pool, out, shared);
}
// The game itself has no managed buffers; the font of the version text may have small ones.
void Unmanage(IDirect3DDevice9* d, DWORD& usage, D3DPOOL& pool) {
    if (d != g_device || pool != D3DPOOL_MANAGED) return;
    pool = D3DPOOL_DEFAULT;
    usage |= D3DUSAGE_DYNAMIC;
}
template <class F>
HRESULT Again(F make, const char* what, UINT length) {
    HRESULT hr = make();
    if (SUCCEEDED(hr) || !g_device) return hr;
    Log("beeld: %s van %u bytes mislukt: %08lx", what, length, hr);
    for (int i = 0; FAILED(hr) && i < 3; ++i) {
        Sleep(20);
        hr = make();
    }
    if (FAILED(hr)) present::Avoid(what);
    return hr;
}
HRESULT WINAPI hkCreateVb(IDirect3DDevice9* d, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE* shared) {
    Unmanage(d, usage, pool);
    return Again([&] { return TestFails("vertices") ? E_FAIL : oCreateVb(d, length, usage, fvf, pool, out, shared); }, "vertexbuffer", length);
}
HRESULT WINAPI hkCreateIb(IDirect3DDevice9* d, UINT length, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DIndexBuffer9** out, HANDLE* shared) {
    Unmanage(d, usage, pool);
    return Again([&] { return TestFails("indices") ? E_FAIL : oCreateIb(d, length, usage, f, pool, out, shared); }, "indexbuffer", length);
}

// ---- filling ----
bool Memory(Copy* c) {
    if (c->memory) return true;
    IDirect3DDevice9* d = g_device;
    if (!d || TestFails("copy")) return false;
    if (c->written) {
        static bool logged = false;
        if (!logged) Log("beeld: gevulde textuur %ux%u formaat %x wordt opnieuw beschreven", c->size.width, c->size.height, c->size.format);
        logged = true;
    }
    return SUCCEEDED(Make(d, c->size, 0, 0, D3DPOOL_SYSTEMMEM, &c->memory));
}

// Every level is there now. Only compressed textures lose their copy: those are filled once, from a file.
void Written(Copy* c) {
    ++c->written;
    const UINT all = c->size.levels * (c->size.type == D3DRTYPE_CUBETEXTURE ? 6 : 1);
    if (c->written >= all && Compressed(c->size.format)) {
        c->memory->Release();
        c->memory = nullptr;
    }
}

void Failed(HRESULT hr, const char* what) {
    static int times = 0;
    if (times++ < 5) Log("beeld: %s mislukt: %08lx", what, hr);
    present::Avoid(what);
}

HRESULT Upload(IDirect3DSurface9* from, IDirect3DSurface9* to) {
    IDirect3DDevice9* d = g_device;
    if (!d) return D3D_OK;
    HRESULT hr = TestFails("update") ? E_FAIL : d->UpdateSurface(from, nullptr, to, nullptr);
    if (FAILED(hr)) {
        Sleep(5);
        hr = TestFails("update") ? E_FAIL : d->UpdateSurface(from, nullptr, to, nullptr);
    }
    return hr;
}

using LockFn = HRESULT(WINAPI*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
using UnlockFn = HRESULT(WINAPI*)(IDirect3DTexture9*, UINT);
using CubeLockFn = HRESULT(WINAPI*)(IDirect3DCubeTexture9*, D3DCUBEMAP_FACES, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
using CubeUnlockFn = HRESULT(WINAPI*)(IDirect3DCubeTexture9*, D3DCUBEMAP_FACES, UINT);
using BoxLockFn = HRESULT(WINAPI*)(IDirect3DVolumeTexture9*, UINT, D3DLOCKED_BOX*, const D3DBOX*, DWORD);
using BoxUnlockFn = HRESULT(WINAPI*)(IDirect3DVolumeTexture9*, UINT);
LockFn oLock = nullptr;
UnlockFn oUnlock = nullptr;
CubeLockFn oCubeLock = nullptr;
CubeUnlockFn oCubeUnlock = nullptr;
BoxLockFn oBoxLock = nullptr;
BoxUnlockFn oBoxUnlock = nullptr;

struct Held {
    Copy* c;
    explicit Held(Copy* copy) : c(copy) {}
    ~Held() {
        if (c) c->Release();
    }
};
constexpr DWORD kNotForMemory = D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE;

HRESULT WINAPI hkLock(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) {
    Held h(CopyOf(t));
    if (!h.c) return oLock(t, level, out, rect, flags);
    Locked l(&h.c->lock);
    if (!Memory(h.c)) return E_OUTOFMEMORY;
    return oLock(static_cast<IDirect3DTexture9*>(h.c->memory), level, out, rect, flags & ~kNotForMemory);
}
HRESULT WINAPI hkUnlock(IDirect3DTexture9* t, UINT level) {
    Held h(CopyOf(t));
    if (!h.c) return oUnlock(t, level);
    Locked l(&h.c->lock);
    if (!h.c->memory) return D3DERR_INVALIDCALL;
    auto* memory = static_cast<IDirect3DTexture9*>(h.c->memory);
    HRESULT hr = oUnlock(memory, level);
    if (FAILED(hr)) return hr;
    if (level >= h.c->skip) {
        IDirect3DSurface9 *from = nullptr, *to = nullptr;
        if (SUCCEEDED(memory->GetSurfaceLevel(level, &from)) && SUCCEEDED(t->GetSurfaceLevel(level - h.c->skip, &to))) hr = Upload(from, to);
        if (from) from->Release();
        if (to) to->Release();
        if (FAILED(hr)) Failed(hr, "textuur vullen");
    }
    Written(h.c);
    return D3D_OK;
}
HRESULT WINAPI hkCubeLock(IDirect3DCubeTexture9* t, D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) {
    Held h(CopyOf(t));
    if (!h.c) return oCubeLock(t, face, level, out, rect, flags);
    Locked l(&h.c->lock);
    if (!Memory(h.c)) return E_OUTOFMEMORY;
    return oCubeLock(static_cast<IDirect3DCubeTexture9*>(h.c->memory), face, level, out, rect, flags & ~kNotForMemory);
}
HRESULT WINAPI hkCubeUnlock(IDirect3DCubeTexture9* t, D3DCUBEMAP_FACES face, UINT level) {
    Held h(CopyOf(t));
    if (!h.c) return oCubeUnlock(t, face, level);
    Locked l(&h.c->lock);
    if (!h.c->memory) return D3DERR_INVALIDCALL;
    auto* memory = static_cast<IDirect3DCubeTexture9*>(h.c->memory);
    HRESULT hr = oCubeUnlock(memory, face, level);
    if (FAILED(hr)) return hr;
    if (level >= h.c->skip) {
        IDirect3DSurface9 *from = nullptr, *to = nullptr;
        if (SUCCEEDED(memory->GetCubeMapSurface(face, level, &from)) && SUCCEEDED(t->GetCubeMapSurface(face, level - h.c->skip, &to))) hr = Upload(from, to);
        if (from) from->Release();
        if (to) to->Release();
        if (FAILED(hr)) Failed(hr, "kubustextuur vullen");
    }
    Written(h.c);
    return D3D_OK;
}
HRESULT WINAPI hkBoxLock(IDirect3DVolumeTexture9* t, UINT level, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) {
    Held h(CopyOf(t));
    if (!h.c) return oBoxLock(t, level, out, box, flags);
    Locked l(&h.c->lock);
    if (!Memory(h.c)) return E_OUTOFMEMORY;
    return oBoxLock(static_cast<IDirect3DVolumeTexture9*>(h.c->memory), level, out, box, flags & ~kNotForMemory);
}
HRESULT WINAPI hkBoxUnlock(IDirect3DVolumeTexture9* t, UINT level) {
    Held h(CopyOf(t));
    if (!h.c) return oBoxUnlock(t, level);
    Locked l(&h.c->lock);
    if (!h.c->memory) return D3DERR_INVALIDCALL;
    HRESULT hr = oBoxUnlock(static_cast<IDirect3DVolumeTexture9*>(h.c->memory), level);
    if (FAILED(hr)) return hr;
    Written(h.c);
    // Direct3D copies volumes only as a whole: once every level is there.
    if (h.c->memory && !h.c->skip && h.c->written >= h.c->size.levels) {
        t->AddDirtyBox(nullptr);
        static_cast<IDirect3DVolumeTexture9*>(h.c->memory)->AddDirtyBox(nullptr);
        IDirect3DDevice9* d = g_device;
        hr = d ? (TestFails("update") ? E_FAIL : d->UpdateTexture(h.c->memory, t)) : D3D_OK;
        if (FAILED(hr)) Failed(hr, "volumetextuur vullen");
    }
    return D3D_OK;
}

void Hook(void* target, void* with, void** original) {
    const MH_STATUS made = MH_CreateHook(target, with, original);
    if (made != MH_OK || MH_EnableHook(target) != MH_OK) Log("beeld: haak mislukt (%s)", MH_StatusToString(made));
}

void HookLocks(IDirect3DBaseTexture9* texture, D3DRESOURCETYPE type) {
    static SRWLOCK once = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&once);
    void** vt = *reinterpret_cast<void***>(texture);
    if (type == D3DRTYPE_TEXTURE && !oLock) {
        Hook(vt[19], reinterpret_cast<void*>(&hkLock), reinterpret_cast<void**>(&oLock));
        Hook(vt[20], reinterpret_cast<void*>(&hkUnlock), reinterpret_cast<void**>(&oUnlock));
    } else if (type == D3DRTYPE_CUBETEXTURE && !oCubeLock) {
        Hook(vt[19], reinterpret_cast<void*>(&hkCubeLock), reinterpret_cast<void**>(&oCubeLock));
        Hook(vt[20], reinterpret_cast<void*>(&hkCubeUnlock), reinterpret_cast<void**>(&oCubeUnlock));
    } else if (type == D3DRTYPE_VOLUMETEXTURE && !oBoxLock) {
        Hook(vt[19], reinterpret_cast<void*>(&hkBoxLock), reinterpret_cast<void**>(&oBoxLock));
        Hook(vt[20], reinterpret_cast<void*>(&hkBoxUnlock), reinterpret_cast<void**>(&oBoxUnlock));
    }
    ReleaseSRWLockExclusive(&once);
}

}  // namespace

bool TestFails(const char* call) {
    static const std::string plan = [] {
        char b[200] = {};
        const DWORD n = GetEnvironmentVariableA("COD4ONLINE_TEST_FAIL", b, sizeof(b));
        return n && n < sizeof(b) ? "," + std::string(b) : std::string();
    }();
    if (plan.empty()) return false;
    const std::string key = "," + std::string(call) + ":";
    const size_t at = plan.find(key);
    if (at == std::string::npos) return false;
    static volatile LONG counts[256];
    const int from = std::atoi(plan.c_str() + at + key.size());
    const size_t dash = plan.find('-', at), next = plan.find(',', at + 1);
    const int to = dash != std::string::npos && dash < next ? std::atoi(plan.c_str() + dash + 1) : from;
    const int n = InterlockedIncrement(&counts[at & 255]);
    return n >= from && n <= to;
}

void LogMemory(const char* when) {
    MEMORY_BASIC_INFORMATION m;
    unsigned long long at = 0x10000, open = 0, largest = 0;
    while (at < 0xFFFF0000ull && VirtualQuery(reinterpret_cast<void*>(static_cast<uintptr_t>(at)), &m, sizeof(m)) && m.RegionSize) {
        if (m.State == MEM_FREE) {
            open += m.RegionSize;
            largest = std::max<unsigned long long>(largest, m.RegionSize);
        }
        at = reinterpret_cast<uintptr_t>(m.BaseAddress) + static_cast<unsigned long long>(m.RegionSize);
    }
    Log("geheugen %s: %u MB adresruimte vrij, grootste blok %u MB", when, static_cast<unsigned>(open >> 20), static_cast<unsigned>(largest >> 20));
}

void OnDevice(IDirect3DDevice9* device) {
    IDirect3DDevice9Ex* ex = nullptr;
    g_device = SUCCEEDED(device->QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void**>(&ex))) && ex ? device : nullptr;
    if (ex) ex->Release();
    if (!g_device || oCreateTexture) return;
    void** vt = *reinterpret_cast<void***>(device);
    Hook(vt[23], reinterpret_cast<void*>(&hkCreateTexture), reinterpret_cast<void**>(&oCreateTexture));
    Hook(vt[24], reinterpret_cast<void*>(&hkCreateVolume), reinterpret_cast<void**>(&oCreateVolume));
    Hook(vt[25], reinterpret_cast<void*>(&hkCreateCube), reinterpret_cast<void**>(&oCreateCube));
    Hook(vt[26], reinterpret_cast<void*>(&hkCreateVb), reinterpret_cast<void**>(&oCreateVb));
    Hook(vt[27], reinterpret_cast<void*>(&hkCreateIb), reinterpret_cast<void**>(&oCreateIb));
}

}  // namespace managed
