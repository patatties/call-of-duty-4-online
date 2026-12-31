// Serves the game's own registry key from the profile folder, so nothing is read from
// or written to the Windows registry. The CD-key is stored per user, encrypted with DPAPI.
#include "registry.h"

#include <windows.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "../../third_party/minhook/include/MinHook.h"
#include "../common/cdkey.h"
#include "../common/util.h"

namespace registry {
namespace {

// A fake key handle that never reaches the real registry.
const HKEY kFakeKey = reinterpret_cast<HKEY>(static_cast<uintptr_t>(0x7C0D4F00));

std::wstring g_home;
std::wstring g_installPath;
std::mutex g_lock;

decltype(&RegOpenKeyExA) oRegOpenKeyExA;
decltype(&RegOpenKeyExW) oRegOpenKeyExW;
decltype(&RegOpenKeyA) oRegOpenKeyA;
decltype(&RegOpenKeyW) oRegOpenKeyW;
decltype(&RegCreateKeyA) oRegCreateKeyA;
decltype(&RegCreateKeyW) oRegCreateKeyW;
decltype(&RegCreateKeyExA) oRegCreateKeyExA;
decltype(&RegCreateKeyExW) oRegCreateKeyExW;
decltype(&RegQueryValueExA) oRegQueryValueExA;
decltype(&RegQueryValueExW) oRegQueryValueExW;
decltype(&RegSetValueExA) oRegSetValueExA;
decltype(&RegSetValueExW) oRegSetValueExW;
decltype(&RegCloseKey) oRegCloseKey;

bool IsGameKey(const std::string& subKeyLower) {
    return subKeyLower.find("call of duty 4") != std::string::npos ||
           subKeyLower.find("callofduty4") != std::string::npos;
}

std::string LowerA(const char* s) {
    std::string out = s ? s : "";
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    return out;
}

std::string LoadKey() { return cdkey::Load(g_home); }

// Where the game asked for its key: it gets the fake key, and this is the place of the real one.
HKEY g_askedRoot;
std::string g_askedPath;

HKEY Fake(HKEY root, const std::string& path) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_askedRoot = root, g_askedPath = path;
    return kFakeKey;
}

// The key for the game: the one of cdkey.dat. Only when there is none, the one that the game itself wrote in the registry before 0.6.3
// (RegCreateKeyA went past the hooks then), so nobody has to type his key again. It is only read there. Never the key in the log.
std::string KeyForGame() {
    std::string key = LoadKey();
    const char* from = "cd-key: opgeslagen key (cdkey.dat) aan het spel gegeven";
    HKEY real = nullptr;
    if (key.empty() && !oRegOpenKeyExA(g_askedRoot, g_askedPath.c_str(), 0, KEY_READ, &real)) {
        char v[64] = "";
        DWORD n = sizeof v - 1, type = 0;
        if (!oRegQueryValueExA(real, "codkey", nullptr, &type, reinterpret_cast<BYTE*>(v), &n) && type == REG_SZ) key = v;
        oRegCloseKey(real);
        from = "cd-key: key uit het register aan het spel gegeven";
    }
    if (key.empty()) from = "cd-key: geen key";
    static const char* said;
    if (said != from) util::Log(L"mod", said = from);
    return key;
}

void SaveKey(const std::string& key) {
    if (cdkey::Save(g_home, key)) util::Log(L"mod", "cd-key opgeslagen in het profiel");
}

// Returns the value as raw bytes and its type, or false if the game key has no such value.
bool GetValue(const std::string& nameLower, std::string* bytes, DWORD* type) {
    if (nameLower == "codkey") {
        std::string key = KeyForGame();
        if (key.empty()) return false;
        *bytes = key;
        bytes->push_back('\0');
        *type = REG_SZ;
        return true;
    }
    if (nameLower == "installpath" || nameLower == "installdrive" || nameLower == "path") {
        *bytes = util::Narrow(g_installPath, CP_ACP);
        if (nameLower == "installdrive") *bytes = bytes->substr(0, 3);
        bytes->push_back('\0');
        *type = REG_SZ;
        return true;
    }
    if (nameLower == "version") {
        *bytes = std::string("1.7.568") + '\0';
        *type = REG_SZ;
        return true;
    }
    return false;
}

LSTATUS Answer(const std::string& bytes, DWORD type, LPDWORD outType, LPBYTE data, LPDWORD cb) {
    if (outType) *outType = type;
    if (!cb) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    DWORD need = static_cast<DWORD>(bytes.size());
    if (!data) {
        *cb = need;
        return ERROR_SUCCESS;
    }
    if (*cb < need) {
        *cb = need;
        return ERROR_MORE_DATA;
    }
    memcpy(data, bytes.data(), need);
    *cb = need;
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out) {
    if (sub && IsGameKey(LowerA(sub))) {
        *out = Fake(root, sub);
        return ERROR_SUCCESS;
    }
    return oRegOpenKeyExA(root, sub, opt, sam, out);
}

LSTATUS APIENTRY hkRegOpenKeyExW(HKEY root, LPCWSTR sub, DWORD opt, REGSAM sam, PHKEY out) {
    if (sub && IsGameKey(LowerA(util::Narrow(sub).c_str()))) {
        *out = Fake(root, util::Narrow(sub));
        return ERROR_SUCCESS;
    }
    return oRegOpenKeyExW(root, sub, opt, sam, out);
}

LSTATUS APIENTRY hkRegCreateKeyExA(HKEY root, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt, REGSAM sam,
                                   const LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp) {
    if (sub && IsGameKey(LowerA(sub))) {
        *out = Fake(root, sub);
        if (disp) *disp = REG_OPENED_EXISTING_KEY;
        return ERROR_SUCCESS;
    }
    return oRegCreateKeyExA(root, sub, res, cls, opt, sam, sa, out, disp);
}

LSTATUS APIENTRY hkRegCreateKeyExW(HKEY root, LPCWSTR sub, DWORD res, LPWSTR cls, DWORD opt, REGSAM sam,
                                   const LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp) {
    if (sub && IsGameKey(LowerA(util::Narrow(sub).c_str()))) {
        *out = Fake(root, util::Narrow(sub));
        if (disp) *disp = REG_OPENED_EXISTING_KEY;
        return ERROR_SUCCESS;
    }
    return oRegCreateKeyExW(root, sub, res, cls, opt, sam, sa, out, disp);
}

// The game itself uses these older four, not the Ex ones. Do not count on them ending up in the Ex function that is hooked above: under
// Wine (Mac) they do not, and the game then asked the real registry for its key and never saw cdkey.dat.
LSTATUS APIENTRY hkRegOpenKeyA(HKEY root, LPCSTR sub, PHKEY out) {
    if (!sub || !out || !IsGameKey(LowerA(sub))) return oRegOpenKeyA(root, sub, out);
    *out = Fake(root, sub);
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegOpenKeyW(HKEY root, LPCWSTR sub, PHKEY out) {
    if (!sub || !out || !IsGameKey(LowerA(util::Narrow(sub).c_str()))) return oRegOpenKeyW(root, sub, out);
    *out = Fake(root, util::Narrow(sub));
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegCreateKeyA(HKEY root, LPCSTR sub, PHKEY out) {
    if (!sub || !out || !IsGameKey(LowerA(sub))) return oRegCreateKeyA(root, sub, out);
    *out = Fake(root, sub);
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegCreateKeyW(HKEY root, LPCWSTR sub, PHKEY out) {
    if (!sub || !out || !IsGameKey(LowerA(util::Narrow(sub).c_str()))) return oRegCreateKeyW(root, sub, out);
    *out = Fake(root, util::Narrow(sub));
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegQueryValueExA(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD cb) {
    if (key != kFakeKey) return oRegQueryValueExA(key, name, reserved, type, data, cb);
    std::lock_guard<std::mutex> lock(g_lock);
    std::string bytes;
    DWORD t = 0;
    if (!GetValue(LowerA(name), &bytes, &t)) return ERROR_FILE_NOT_FOUND;
    return Answer(bytes, t, type, data, cb);
}

LSTATUS APIENTRY hkRegQueryValueExW(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD cb) {
    if (key != kFakeKey) return oRegQueryValueExW(key, name, reserved, type, data, cb);
    std::lock_guard<std::mutex> lock(g_lock);
    std::string bytes;
    DWORD t = 0;
    if (!GetValue(LowerA(name ? util::Narrow(name).c_str() : ""), &bytes, &t)) return ERROR_FILE_NOT_FOUND;
    std::wstring w = util::Widen(bytes.substr(0, bytes.size() - 1), CP_ACP);
    std::string wbytes(reinterpret_cast<const char*>(w.c_str()), (w.size() + 1) * sizeof(wchar_t));
    return Answer(wbytes, t, type, data, cb);
}

LSTATUS APIENTRY hkRegSetValueExA(HKEY key, LPCSTR name, DWORD reserved, DWORD type, const BYTE* data, DWORD cb) {
    if (key != kFakeKey) return oRegSetValueExA(key, name, reserved, type, data, cb);
    std::lock_guard<std::mutex> lock(g_lock);
    if (LowerA(name) == "codkey" && data) {
        std::string v(reinterpret_cast<const char*>(data), cb);
        while (!v.empty() && v.back() == '\0') v.pop_back();
        SaveKey(v);
    }
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegSetValueExW(HKEY key, LPCWSTR name, DWORD reserved, DWORD type, const BYTE* data, DWORD cb) {
    if (key != kFakeKey) return oRegSetValueExW(key, name, reserved, type, data, cb);
    std::lock_guard<std::mutex> lock(g_lock);
    if (name && LowerA(util::Narrow(name).c_str()) == "codkey" && data) {
        std::wstring v(reinterpret_cast<const wchar_t*>(data), cb / sizeof(wchar_t));
        while (!v.empty() && v.back() == L'\0') v.pop_back();
        SaveKey(util::Narrow(v, CP_ACP));
    }
    return ERROR_SUCCESS;
}

LSTATUS APIENTRY hkRegCloseKey(HKEY key) {
    if (key == kFakeKey) return ERROR_SUCCESS;
    return oRegCloseKey(key);
}

template <typename T>
bool Hook(const char* name, T detour, T* original) {
    // Hook in advapi32 and, where it exists, in kernelbase (where advapi32 forwards to).
    MH_STATUS s = MH_CreateHookApi(L"advapi32", name, reinterpret_cast<LPVOID>(detour),
                                   reinterpret_cast<LPVOID*>(original));
    if (s != MH_OK) util::Log(L"mod", std::string("registry-hook mislukt: ") + name + " (" + MH_StatusToString(s) + ")");
    return s == MH_OK;
}

}  // namespace

bool Install(const std::wstring& homeDir, const std::wstring& installPath) {
    g_home = homeDir;
    g_installPath = installPath;
    LoadLibraryW(L"advapi32.dll");
    bool ok = true;
    ok &= Hook("RegOpenKeyExA", &hkRegOpenKeyExA, &oRegOpenKeyExA);
    ok &= Hook("RegOpenKeyExW", &hkRegOpenKeyExW, &oRegOpenKeyExW);
    ok &= Hook("RegOpenKeyA", &hkRegOpenKeyA, &oRegOpenKeyA);
    ok &= Hook("RegOpenKeyW", &hkRegOpenKeyW, &oRegOpenKeyW);
    ok &= Hook("RegCreateKeyA", &hkRegCreateKeyA, &oRegCreateKeyA);
    ok &= Hook("RegCreateKeyW", &hkRegCreateKeyW, &oRegCreateKeyW);
    ok &= Hook("RegCreateKeyExA", &hkRegCreateKeyExA, &oRegCreateKeyExA);
    ok &= Hook("RegCreateKeyExW", &hkRegCreateKeyExW, &oRegCreateKeyExW);
    ok &= Hook("RegQueryValueExA", &hkRegQueryValueExA, &oRegQueryValueExA);
    ok &= Hook("RegQueryValueExW", &hkRegQueryValueExW, &oRegQueryValueExW);
    ok &= Hook("RegSetValueExA", &hkRegSetValueExA, &oRegSetValueExA);
    ok &= Hook("RegSetValueExW", &hkRegSetValueExW, &oRegSetValueExW);
    ok &= Hook("RegCloseKey", &hkRegCloseKey, &oRegCloseKey);
    return ok;
}

bool HasCdKey() { return !LoadKey().empty(); }

}  // namespace registry
