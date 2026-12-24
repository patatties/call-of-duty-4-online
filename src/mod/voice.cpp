// Voice chat recording (DirectSoundCapture). The game opens the recording device at the end of its sound start (0x4ed355; CoD4x has its own
// copy of that code) and records from then on, also for a player who never talks.
//  * Without a recording device the game prints the error code as a text (%s) and crashes. It now gets a stand-in without a device, says so
//    in its console and goes on without a microphone.
//  * On a Mac, macOS asks for the microphone at that moment and the game waits behind a black window for the answer. There the game always
//    gets a stand-in that hears nothing yet; the real device is opened the first time the player talks, on a thread of its own, so
//    the game goes on while macOS asks.
// Windows with a recording device: the real device at once, as before.
#include "voice.h"

#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <objbase.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/util.h"
#include "mac.h"

namespace voice {
namespace {

using CreateFn = HRESULT(WINAPI*)(LPCGUID, LPDIRECTSOUNDCAPTURE*, LPUNKNOWN);
CreateFn oCreate = nullptr;

std::string Hex(HRESULT hr) {
    char b[16];
    std::snprintf(b, sizeof(b), "0x%08lX", static_cast<unsigned long>(hr));
    return b;
}

// The game's own test before it sends voice (0x46c850): in a game, voice chat on, and the talk key is held.
bool Talking() { return (reinterpret_cast<int(__cdecl*)()>(0x46C850)() & 0xFF) != 0; }

class Buffer final : public IDirectSoundCaptureBuffer {
    volatile LONG refs_ = 1;
    bool opening_ = false;
    DSCBUFFERDESC desc_;
    WAVEFORMATEX format_;
    IDirectSoundCapture* device_ = nullptr;
    IDirectSoundCaptureBuffer* volatile real_ = nullptr;

    ~Buffer() {
        if (real_) {
            real_->Stop();
            real_->Release();
        }
        if (device_) device_->Release();
    }

    static DWORD WINAPI Open(LPVOID self) {
        auto* b = static_cast<Buffer*>(self);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IDirectSoundCaptureBuffer* real = nullptr;
        HRESULT hr = oCreate(nullptr, &b->device_, nullptr);
        if (SUCCEEDED(hr)) hr = b->device_->CreateCaptureBuffer(&b->desc_, &real, nullptr);
        if (SUCCEEDED(hr)) hr = real->Start(DSCBSTART_LOOPING);
        util::Log(L"mod", SUCCEEDED(hr) ? "voicechat: microfoon geopend" : "voicechat: microfoon openen mislukt " + Hex(hr));
        if (SUCCEEDED(hr))
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&b->real_), real);
        else if (real)
            real->Release();
        b->Release();
        return 0;
    }

public:
    explicit Buffer(const DSCBUFFERDESC& d) : desc_(d), format_(*d.lpwfxFormat) { desc_.lpwfxFormat = &format_; }

    STDMETHOD(QueryInterface)(REFIID, void** out) override {
        if (out) *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&refs_); }
    STDMETHOD_(ULONG, Release)() override {
        LONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return n;
    }
    // The game asks this every frame and only locks when it got further.
    STDMETHOD(GetCurrentPosition)(DWORD* capture, DWORD* read) override {
        if (real_) return real_->GetCurrentPosition(capture, read);
        if (capture) *capture = 0;
        if (read) *read = 0;
        if (!opening_ && Talking()) {
            opening_ = true;
            AddRef();
            HANDLE t = CreateThread(nullptr, 0, Open, this, 0, nullptr);
            if (t)
                CloseHandle(t);
            else
                Release();
        }
        return DS_OK;
    }
    STDMETHOD(Lock)(DWORD at, DWORD bytes, void** p1, DWORD* n1, void** p2, DWORD* n2, DWORD flags) override {
        return real_ ? real_->Lock(at, bytes, p1, n1, p2, n2, flags) : DSERR_INVALIDCALL;
    }
    STDMETHOD(Unlock)(void* p1, DWORD n1, void* p2, DWORD n2) override {
        return real_ ? real_->Unlock(p1, n1, p2, n2) : DSERR_INVALIDCALL;
    }
    STDMETHOD(Start)(DWORD flags) override { return real_ ? real_->Start(flags) : DS_OK; }
    STDMETHOD(Stop)() override { return real_ ? real_->Stop() : DS_OK; }
    STDMETHOD(GetCaps)(DSCBCAPS* caps) override { return real_ ? real_->GetCaps(caps) : DSERR_INVALIDCALL; }
    STDMETHOD(GetFormat)(WAVEFORMATEX* f, DWORD n, DWORD* used) override { return real_ ? real_->GetFormat(f, n, used) : DSERR_INVALIDCALL; }
    STDMETHOD(GetStatus)(DWORD* status) override { return real_ ? real_->GetStatus(status) : DSERR_INVALIDCALL; }
    STDMETHOD(Initialize)(LPDIRECTSOUNDCAPTURE, LPCDSCBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
};

class Device final : public IDirectSoundCapture {
    volatile LONG refs_ = 1;
    const bool later_;  // false: there is no recording device

public:
    explicit Device(bool later) : later_(later) {}
    STDMETHOD(QueryInterface)(REFIID, void** out) override {
        if (out) *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&refs_); }
    STDMETHOD_(ULONG, Release)() override {
        LONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return n;
    }
    STDMETHOD(CreateCaptureBuffer)(LPCDSCBUFFERDESC d, LPDIRECTSOUNDCAPTUREBUFFER* out, LPUNKNOWN) override {
        if (!out || !d || !d->lpwfxFormat) return DSERR_INVALIDPARAM;
        *out = later_ ? new Buffer(*d) : nullptr;
        return later_ ? DS_OK : DSERR_NODRIVER;
    }
    STDMETHOD(GetCaps)(DSCCAPS*) override { return DSERR_NODRIVER; }
    STDMETHOD(Initialize)(LPCGUID) override { return DSERR_ALREADYINITIALIZED; }
};

HRESULT WINAPI hkCreate(LPCGUID guid, LPDIRECTSOUNDCAPTURE* out, LPUNKNOWN outer) {
    if (!out) return oCreate(guid, out, outer);
    if (mac::OnMac()) {
        util::Log(L"mod", "voicechat: microfoon gaat pas open als de speler praat");
        *out = new Device(true);
        return DS_OK;
    }
    HRESULT hr = oCreate(guid, out, outer);
    if (SUCCEEDED(hr)) return hr;
    util::Log(L"mod", "voicechat: geen opnameapparaat (" + Hex(hr) + "), spel gaat door zonder microfoon");
    *out = new Device(false);
    return DS_OK;
}

}  // namespace

void Install() {
    static const unsigned char kTalking[] = {0xA1, 0x08, 0x3A, 0xAA, 0x0C, 0x80, 0x78, 0x0C, 0x00};
    if (std::memcmp(reinterpret_cast<void*>(0x46C850), kTalking, sizeof(kTalking)) != 0 ||
        MH_CreateHookApi(L"dsound", "DirectSoundCaptureCreate", reinterpret_cast<LPVOID>(&hkCreate), reinterpret_cast<LPVOID*>(&oCreate)) != MH_OK)
        util::Log(L"mod", "voicechat: opname blijft zoals in het spel (andere exe-versie?)");
}

}  // namespace voice
