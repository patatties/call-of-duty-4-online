// The key of cdkey.dat reaches the game: the calls below are the ones in the import table of iw3mp.exe (RegOpenKeyA, RegCreateKeyA) and of the
// CoD4x client (also the Ex versions). Made-up key, own folder, no real registry value of the game is read or written. Works under Wine too.
// Build: tests/registry-test.sh. Exit code: how many checks failed.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>

#include "../src/common/cdkey.h"
#include "../src/common/util.h"
#include "../src/mod/registry.h"
#include "../third_party/minhook/include/MinHook.h"

// Takes the place of the one in util.cpp (registry-test.sh), which would write in the mod.log of the player who runs this test.
void util::Log(const wchar_t*, const std::string&) {}

static int bad;
static void Check(bool ok, const char* what) { bad += !ok; printf("%s  %s\n", ok ? "PASS" : "FAIL", what); }
static std::string Read(HKEY k) {
    char v[64] = "";
    DWORD n = sizeof v, t = 0;
    return RegQueryValueExA(k, "codkey", nullptr, &t, (BYTE*)v, &n) ? "" : v;
}

int main() {
    const char *kGame = "SOFTWARE\\Activision\\Call of Duty 4", *kTest = "Software\\CoD4-Online-test\\Call of Duty 4";
    const std::string key = "MADEUPKEYNOTREAL0001", other = "MADEUPKEYNOTREAL0002";
    wchar_t home[MAX_PATH];
    GetTempPathW(MAX_PATH, home);
    wcscat(home, L"cod4-registry-test");
    CreateDirectoryW(home, nullptr);
    HKEY k = nullptr;
    const std::string old = "MADEUPKEYNOTREAL0003";
    Check(!RegCreateKeyA(HKEY_CURRENT_USER, kTest, &k) && !RegSetValueExA(k, "codkey", 0, REG_SZ, (const BYTE*)old.c_str(), (DWORD)old.size() + 1), "an old key in the registry");
    RegCloseKey(k);
    Check(cdkey::Save(home, key), "a key is saved in cdkey.dat");
    MH_Initialize();
    Check(registry::Install(home, L"C:\\Game"), "the hooks are there");
    MH_EnableHook(MH_ALL_HOOKS);

    k = nullptr;
    Check(!RegOpenKeyExA(HKEY_LOCAL_MACHINE, kGame, 0, KEY_READ, &k) && Read(k) == key, "RegOpenKeyExA");
    k = nullptr;
    Check(!RegOpenKeyA(HKEY_LOCAL_MACHINE, kGame, &k) && Read(k) == key, "RegOpenKeyA, as the game reads it");
    k = nullptr;
    Check(!RegOpenKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Activision\\Call of Duty 4", &k) && Read(k) == key, "RegOpenKeyW");
    k = nullptr;
    Check(!RegOpenKeyA(HKEY_CURRENT_USER, kTest, &k) && Read(k) == key, "cdkey.dat wins over the key in the registry");
    DeleteFileW((std::wstring(home) + L"\\cdkey.dat").c_str());
    Check(Read(k) == old && cdkey::Load(home).empty(), "without cdkey.dat the game gets the one in the registry");
    k = nullptr;
    const bool made = !RegCreateKeyA(HKEY_CURRENT_USER, kTest, &k) && !RegSetValueExA(k, "codkey", 0, REG_SZ, (const BYTE*)other.c_str(), (DWORD)other.size() + 1);
    RegCloseKey(k);
    Check(made && cdkey::Load(home) == other, "RegCreateKeyA and RegSetValueExA, as the game saves it: in cdkey.dat");
    k = nullptr;
    Check(!RegOpenKeyA(HKEY_CURRENT_USER, "Software", &k) && k, "another key is the real one");
    RegCloseKey(k);

    MH_DisableHook(MH_ALL_HOOKS);
    k = nullptr;
    Check(!RegOpenKeyA(HKEY_CURRENT_USER, kTest, &k) && Read(k) == old, "the registry is as it was");
    if (k) RegCloseKey(k);
    RegDeleteKeyA(HKEY_CURRENT_USER, kTest), RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\CoD4-Online-test");
    DeleteFileW((std::wstring(home) + L"\\cdkey.dat").c_str()), RemoveDirectoryW(home);
    printf("%d failed\n", bad);
    return bad;
}
