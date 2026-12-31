// Mac only: no picture waits for a shader the first time something comes into view.
//
// mtld3d (Direct3D 9 on Metal, Mach9 on a Mac) builds a Metal shader (30-70 ms) and a pipeline (7-12 ms) the first time a draw uses a new
// combination of shaders, vertex layout, blend state and kind of texture. The picture that needs it waits: 83-100 ms at the first look at a
// new kind of wall or model. The game's own r_preloadShaders does not help: it draws without the state bits, the textures and the target of play.
//
// CL_InitCGame (0x45bef0) ends every map load with 0x48a120, called at 0x45c0d0: everything is loaded, the loading screen is still there, and the
// render thread has just stopped drawing it by itself (0x5f78f0 at 0x45c0cb; before that the device is not ours to take). Right behind it this
// file draws each combination that the loaded materials can ask for in play, as one triangle whose corners are the same point: no pixel
// changes, but the driver has to have the combination ready. It uses the renderer's own functions and caches (R_SetupPass and what it calls), so
// the renderer goes on as if nothing happened. Addresses: iw3mp.exe 1.7.568; CoD4x 21.8 leaves these places alone.
#include "shaderwarm.h"

#include <windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_set>
#include <vector>

#include "../common/util.h"
#include "mac.h"
#include "patches.h"

extern "C" {
void __cdecl cod4o_SetupPass(void* source, void* state, unsigned pass);
void __cdecl cod4o_SetVertexShader(void* state);
void __cdecl cod4o_SetSampler(void* source, void* state, const void* image, unsigned sampler, unsigned samplerState);
}

__asm__(
    ".text\n"
    // R_SetupPass: eax=pass, push state, source. State bits, pixel shader and the arguments that stay the same for the whole pass.
    ".globl _cod4o_SetupPass\n"
    "_cod4o_SetupPass:\n"
    "  movl 12(%esp), %eax\n"
    "  pushl 8(%esp)\n"
    "  pushl 8(%esp)\n"
    "  movl $0x64C500, %ecx\n"
    "  call *%ecx\n"
    "  addl $8, %esp\n"
    "  ret\n"
    // esi=state: vertex layout (state+0x98) and vertex shader
    ".globl _cod4o_SetVertexShader\n"
    "_cod4o_SetVertexShader:\n"
    "  pushl %esi\n"
    "  movl 8(%esp), %esi\n"
    "  movl $0x64C460, %ecx\n"
    "  call *%ecx\n"
    "  popl %esi\n"
    "  ret\n"
    // R_SetSampler: eax=image, esi=sampler, push sampler state, state, source
    ".globl _cod4o_SetSampler\n"
    "_cod4o_SetSampler:\n"
    "  pushl %esi\n"
    "  movl 16(%esp), %eax\n"
    "  movl 20(%esp), %esi\n"
    "  pushl 24(%esp)\n"
    "  pushl 16(%esp)\n"
    "  pushl 16(%esp)\n"
    "  movl $0x6324A0, %ecx\n"
    "  call *%ecx\n"
    "  addl $12, %esp\n"
    "  popl %esi\n"
    "  ret\n");

namespace shaderwarm {

bool g_warming = false;

namespace {

// ---- the renderer's data ---------------------------------------------------------------------------------------------------
template <class T> T& At(uintptr_t a) { return *reinterpret_cast<T*>(a); }

struct Image {
    int kind;  // as D3DRESOURCETYPE: 3 = 2D, 4 = volume, 5 = cube
    IDirect3DBaseTexture9* texture;
};
struct Arg {
    uint16_t type, dest;  // 2 = image of the material, 4 = image of the renderer
    uint32_t what;
};
struct Shader {
    const char* name;
    IUnknown* d3d;
};
struct VertexDecl {
    uint8_t a[0x24];
    IDirect3DVertexDeclaration9* of[16];
};
struct Pass {
    const VertexDecl* decl;
    const Shader *vs, *ps;
    uint8_t perPrim, perObject, stable, custom;  // custom: 1 reflection probe, 2 and 4 the two lightmaps (samplers 1, 2, 3)
    const Arg* args;
};
struct Technique {
    const char* name;
    uint16_t flags, passes;  // flag 8: the map's surfaces bring their extra layers along
    Pass pass[1];
};
constexpr int kTechniques = 34;
struct TechniqueSet {
    const char* name;
    uint8_t worldVertexFormat, a[3];
    const TechniqueSet* remapped;
    const Technique* technique[kTechniques];
};
struct MaterialTexture {
    uint32_t hash;
    uint8_t a[2], samplerState, semantic;  // semantic 11 = water, image is something else
    const Image* image;
};
struct Material {
    const char* name;
    uint8_t a[0x14];
    uint8_t stateBitsEntry[kTechniques];
    uint8_t textures, constants, stateBits, stateFlags, cameraRegion, b;
    const TechniqueSet* set;
    const MaterialTexture* texture;
    const void* constant;
    const uint32_t (*stateBitsTable)[2];
};
struct RenderTarget {
    const Image* image;
    IDirect3DSurface9 *color, *depth;
    UINT width, height;
};
static_assert(sizeof(Pass) == 0x14 && offsetof(Technique, pass) == 8 && offsetof(TechniqueSet, technique) == 0xC && sizeof(MaterialTexture) == 12 &&
                  offsetof(Material, stateBitsEntry) == 0x18 && offsetof(Material, textures) == 0x3A && offsetof(Material, set) == 0x40 &&
                  offsetof(Material, stateBitsTable) == 0x4C && sizeof(RenderTarget) == 0x14,
              "renderer structs");

constexpr uintptr_t kLoadedCall = 0x45C0D0, kLoaded = 0x48A120;
constexpr uintptr_t kRenderThread = 0x14E89AC, kRegistered = 0xCC9D290, kThreaded = 0xCC9D141, kMainHasDevice = 0xCC9D140, kTakeDevice = 0x50B550;
constexpr uintptr_t kRemoteUpdates = 0xCC9D148;  // above 0: the render thread draws the loading screen by itself
constexpr uintptr_t kDevice = 0xCC9A408, kWorld = 0xCC9A320, kInScene = 0xCC9D06D;
constexpr uintptr_t kState = 0xD5404F0;       // what the renderer thinks the device has set
constexpr uintptr_t kDefaultInput = 0xD540F00;
constexpr uintptr_t kTargets = 0xD573EB0;     // 2 = the 3D picture, 13 and 14 = the shadow maps
constexpr uintptr_t kModelLighting = 0xD573A24, kWhite = 0xCC9A28C;
constexpr int kCodeImages = 27, kAssetMaterial = 4;

constexpr size_t kSourceSize = 0xF00, kSourceImages = 0xBA0, kSourceSamplers = 0xC0C;  // of the renderer's input for a draw

// Vertex types: 0 2D and simple, 1 models and effects, 2-13 the map with 0 or more extra layers, 14 particle clouds, 15 cached models.
UINT Stride(int type) { return type == 14 ? 0x14 : type >= 2 && type <= 13 ? 0x2C : 0x20; }
UINT LayerStride(int type) { return type >= 2 && type <= 13 ? At<UINT>(0x71C500 + type * 4) : 0; }

void __cdecl CollectMaterial(const Material* m, void* list) { static_cast<std::vector<const Material*>*>(list)->push_back(m); }

bool HasPrefix(const char* s, const char* prefix) { return std::strncmp(s, prefix, std::strlen(prefix)) == 0; }

uint64_t Mix(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull ^ (h >> 29); }

// Bit 0-2 of a sampler state is the filter; 1 = nearest. mtld3d makes another shader for a texture that is read by point.
unsigned Filter(unsigned samplerState) { return (samplerState & 7) <= 1; }

class WarmUp {
public:
    explicit WarmUp(IDirect3DDevice9* dev) : dev_(dev) {}
    void Run();

private:
    void Prepare();
    void Draw(const Material* m, const TechniqueSet* set, int type);
    void DrawPass(const Material* m, const Technique* t, int type, unsigned pass, int vertices);
    void SetTarget(int target);

    IDirect3DDevice9* dev_;
    uint8_t* state_ = &At<uint8_t>(kState);
    std::unique_ptr<uint8_t[]> source_{new uint8_t[kSourceSize]};
    const Image *probe_ = nullptr, *lightmap_[2] = {};
    std::unordered_set<uint64_t> seen_;
    IDirect3DVertexBuffer9* corners_ = nullptr;
    int target_ = -1;
    unsigned drawn_ = 0;
};

// An input like that of a picture, with something of the right kind for the images that only exist inside a picture. The driver looks at the
// kind of a texture, not at what is on it.
void WarmUp::Prepare() {
    reinterpret_cast<void(__cdecl*)(void*, const void*, int)>(0x633430)(source_.get(), &At<uint8_t>(kDefaultInput), 1);
    auto* image = reinterpret_cast<const Image**>(source_.get() + kSourceImages);
    uint8_t* sampler = source_.get() + kSourceSamplers;
    const auto* targets = &At<const RenderTarget>(kTargets);
    const Image* white = At<const Image*>(kWhite);
    if (!image[3]) image[3] = At<const Image*>(kModelLighting);
    if (!image[8]) image[8] = targets[14].image;
    for (int i = 0; i < kCodeImages; ++i) {
        if (image[i]) continue;
        image[i] = white;
        sampler[i] = 0x62;
    }
    const uint8_t* world = At<const uint8_t*>(kWorld);
    probe_ = lightmap_[0] = lightmap_[1] = white;
    if (const uint8_t* probes = *reinterpret_cast<const uint8_t* const*>(world + 0xE8)) probe_ = *reinterpret_cast<const Image* const*>(probes + 0xC);
    if (const auto* maps = *reinterpret_cast<const Image* const* const*>(world + 0x10C)) lightmap_[0] = maps[0], lightmap_[1] = maps[1];
}

void WarmUp::SetTarget(int target) {
    if (target == target_) return;
    const RenderTarget& t = (&At<const RenderTarget>(kTargets))[target];
    dev_->SetRenderTarget(0, t.color);
    dev_->SetDepthStencilSurface(t.depth);
    target_ = target;
}

void WarmUp::DrawPass(const Material* m, const Technique* t, int type, unsigned pass, int vertices) {
    const Pass& p = t->pass[pass];
    if (!p.decl || !p.vs || !p.ps || !p.vs->d3d || !p.ps->d3d || !p.decl->of[vertices]) return;
    const uint32_t* bits = m->stateBitsTable[m->stateBitsEntry[type] + pass];
    uint64_t key = Mix(Mix(Mix(14695981039346656037ull, reinterpret_cast<uintptr_t>(p.vs->d3d)), reinterpret_cast<uintptr_t>(p.ps->d3d)), bits[0] & ~0xC000u);
    key = Mix(Mix(key, reinterpret_cast<uintptr_t>(p.decl->of[vertices])), static_cast<uint64_t>(vertices) << 8 | static_cast<unsigned>(target_));
    const Arg* args = p.args;
    const unsigned count = p.perPrim + p.perObject + p.stable;
    for (unsigned i = 0; i < count; ++i) {
        if (args[i].type != 2) continue;
        for (unsigned k = 0; k < m->textures; ++k) {
            const MaterialTexture& x = m->texture[k];
            if (x.hash != args[i].what) continue;
            key = Mix(key, args[i].dest << 8 | (x.semantic == 11 ? 3 : x.image ? x.image->kind : 0) << 1 | Filter(x.samplerState));
            break;
        }
    }
    if (!seen_.insert(key).second) return;

    At<int>(kState + 0x98) = vertices;
    At<const Material*>(kState + 0xB8) = m;
    At<int>(kState + 0xBC) = type;
    At<const Technique*>(kState + 0xC0) = t;
    cod4o_SetupPass(source_.get(), state_, pass);
    cod4o_SetVertexShader(state_);
    // the images that change per object and per surface
    for (unsigned i = 0; i < static_cast<unsigned>(p.perPrim) + p.perObject; ++i)
        if (args[i].type == 4 && args[i].what < kCodeImages)
            cod4o_SetSampler(source_.get(), state_, reinterpret_cast<const Image**>(source_.get() + kSourceImages)[args[i].what], args[i].dest,
                             source_[kSourceSamplers + args[i].what]);
    if (p.custom & 1) cod4o_SetSampler(source_.get(), state_, probe_, 1, 0x72);
    if (p.custom & 2) cod4o_SetSampler(source_.get(), state_, lightmap_[0], 2, 0x62);
    if (p.custom & 4) cod4o_SetSampler(source_.get(), state_, lightmap_[1], 3, 0x62);
    dev_->SetStreamSource(0, corners_, 0, Stride(vertices));
    dev_->SetStreamSource(1, LayerStride(vertices) ? corners_ : nullptr, 0, LayerStride(vertices));
    dev_->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
    ++drawn_;
}

void WarmUp::Draw(const Material* m, const TechniqueSet* set, int type) {
    const Technique* t = set->technique[type];
    if (!t || m->stateBitsEntry[type] == 0xFF) return;
    int vertices[4], n = 0;
    if (HasPrefix(set->name, "wc_")) {
        vertices[n++] = t->flags & 8 ? 2 + set->worldVertexFormat : 2;
    } else if (type >= 14 && type <= 20) {
        vertices[n++] = 15;
    } else if (HasPrefix(set->name, "mc_")) {
        vertices[n++] = 1;
        vertices[n++] = 15;
    } else {
        vertices[n++] = 0;
        vertices[n++] = 1;
        vertices[n++] = 14;
    }
    SetTarget(2);
    for (int i = 0; i < n; ++i)
        for (unsigned pass = 0; pass < t->passes; ++pass) DrawPass(m, t, type, pass, vertices[i]);
}

void WarmUp::Run() {
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceCounter(&t0);
    std::vector<const Material*> materials;
    reinterpret_cast<void(__cdecl*)(int, void(__cdecl*)(const Material*, void*), void*, bool)>(0x489120)(kAssetMaterial, CollectMaterial, &materials, true);
    void* zero = nullptr;
    if (FAILED(dev_->CreateVertexBuffer(3 * 0x2C, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &corners_, nullptr))) return;
    if (SUCCEEDED(corners_->Lock(0, 0, &zero, 0))) {
        std::memset(zero, 0, 3 * 0x2C);  // three times the same point
        corners_->Unlock();
    }
    Prepare();

    IDirect3DSurface9 *color = nullptr, *depth = nullptr;
    D3DVIEWPORT9 view{};
    RECT scissor{};
    dev_->GetRenderTarget(0, &color);
    dev_->GetDepthStencilSurface(&depth);
    dev_->GetViewport(&view);
    dev_->GetScissorRect(&scissor);
    uint8_t kept[0x34];  // what the renderer was drawing: vertex type ... pass
    std::memcpy(kept, state_ + 0x98, sizeof(kept));
    const bool ownScene = !At<uint8_t>(kInScene);
    if (ownScene) dev_->BeginScene();
    // mtld3d may leave a draw out of a picture that is made anew every time (the loading screen) while its shader is being built, and would
    // build the pipeline at the next such draw: in play. A draw that is counted is never left out. The count, which has to be 0, also tells when
    // the driver is done: it builds on its own threads.
    IDirect3DQuery9* query = nullptr;
    const bool counting = SUCCEEDED(dev_->CreateQuery(D3DQUERYTYPE_OCCLUSION, &query)) && query && SUCCEEDED(query->Issue(D3DISSUE_BEGIN));

    g_warming = true;
    for (const Material* m : materials) {
        const TechniqueSet* set = m && m->set ? m->set->remapped : nullptr;
        if (!set || !m->stateBitsTable) continue;
        // Include dynamic lights (21 spot, 22 omni, 23 shadowed spot). Their
        // INVDESTALPHA/ONE passes first appear on shots and explosions, not
        // necessarily on the surfaces lit while the map is loading.
        for (int type = 4; type <= 23; ++type) Draw(m, set, type);
    }
    g_warming = false;

    if (counting) query->Issue(D3DISSUE_END);
    if (ownScene) dev_->EndScene();
    DWORD pixels = 0;
    HRESULT done = S_FALSE;
    const ULONGLONG limit = GetTickCount64() + 20000;
    while (counting && (done = query->GetData(&pixels, sizeof(pixels), D3DGETDATA_FLUSH)) == S_FALSE && GetTickCount64() < limit) Sleep(1);
    if (query) query->Release();
    // Nothing of ours stays behind: no vertex buffer, and the shader constants count as unknown, because their numbering is that of our own input.
    dev_->SetStreamSource(0, nullptr, 0, 0);
    dev_->SetStreamSource(1, nullptr, 0, 0);
    std::memcpy(state_ + 0x98, kept, sizeof(kept));
    std::memset(state_ + 0x9C, 0, 0x18);
    std::memset(state_ + 0xD8, 0xFF, 0x900);
    dev_->SetRenderTarget(0, color);
    dev_->SetDepthStencilSurface(depth);
    dev_->SetViewport(&view);
    dev_->SetScissorRect(&scissor);
    if (color) color->Release();
    if (depth) depth->Release();
    corners_->Release();
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&f);
    char line[200], note[48] = "";
    if (done != S_OK) std::snprintf(note, sizeof(note), ", niet afgewacht");
    else if (pixels) std::snprintf(note, sizeof(note), ", %lu pixels geraakt", pixels);
    std::snprintf(line, sizeof(line), "mac: %u combinaties van %u materialen voorgetekend aan het eind van het laden (%.0f ms)%s", drawn_,
                  static_cast<unsigned>(materials.size()), static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart),
                  note);
    util::Log(L"mod", line);
}

bool OnMtld3d(IDirect3DDevice9* dev) {
    IDirect3D9* d3d = nullptr;
    D3DADAPTER_IDENTIFIER9 id{};
    if (FAILED(dev->GetDirect3D(&d3d)) || !d3d) return false;
    const bool yes = SUCCEEDED(d3d->GetAdapterIdentifier(0, 0, &id)) && std::strcmp(id.Driver, "mtld3d") == 0;
    d3d->Release();
    return yes;
}

// The functions used here, as they are in 1.7.568. Looked at when the first map is there: CoD4x is loaded after our patches.
bool KnownCode() {
    struct Code { uintptr_t at; unsigned char bytes[8]; };
    static const Code kCode[] = {
        {0x64C500, {0x51, 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24}},
        {0x64C460, {0x53, 0x55, 0x57, 0x8B, 0xBE, 0xC4, 0x00, 0x00}},
        {0x6324A0, {0x53, 0x8A, 0x5C, 0x24, 0x10, 0x55, 0x8B, 0x6C}},
        {0x633430, {0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55, 0x8B, 0x6C}},
        {0x50B550, {0xA1, 0x9C, 0x89, 0x4E, 0x01, 0x56, 0x8B, 0x35}},
        {0x489120, {0x51, 0x53, 0x55, 0x56, 0x57, 0x68, 0xA4, 0x01}},
    };
    for (const Code& c : kCode)
        if (std::memcmp(reinterpret_cast<const void*>(c.at), c.bytes, sizeof(c.bytes)) != 0) return false;
    return true;
}

// The device belongs to the render thread until the main thread asks for it, as the game does everywhere it draws outside a picture (0x5f50bc).
// The game gives it back itself with its next picture.
void TakeDevice() {
    if (GetCurrentThreadId() == At<DWORD>(kRenderThread) || !At<uint8_t>(kRegistered) || !At<uint8_t>(kThreaded) || At<uint8_t>(kMainHasDevice)) return;
    reinterpret_cast<void(__cdecl*)()>(kTakeDevice)();
    At<uint8_t>(kMainHasDevice) = 1;
}

void __cdecl Loaded() {
    reinterpret_cast<void(__cdecl*)()>(kLoaded)();
    IDirect3DDevice9* dev = At<IDirect3DDevice9*>(kDevice);
    if (!dev || !At<const void*>(kWorld) || At<int>(kRemoteUpdates) != 0) return;
    static const bool known = KnownCode();
    static const bool usable = known && OnMtld3d(dev);
    static bool told = false;
    if (!known && !told) util::Log(L"mod", "mac: voortekenen overgeslagen (andere exe-versie?)");
    told = true;
    if (!usable) return;
    TakeDevice();
    WarmUp(dev).Run();
}

}  // namespace

void Install() {
    if (!mac::OnMac()) return;
    // COD4ONLINE_WARMUP=0: for tests, to compare with and without
    char off[4] = {};
    if (GetEnvironmentVariableA("COD4ONLINE_WARMUP", off, sizeof(off)) && off[0] == '0') return;
    patches::ReplaceCall(kLoadedCall, kLoaded, reinterpret_cast<void*>(&Loaded), "mac: shaders klaar aan het eind van het laden");
}

}  // namespace shaderwarm
