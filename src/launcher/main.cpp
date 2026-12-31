// "CoD4 MW 1.7.exe": starts Call of Duty 4 1.7 multiplayer from the .dat next to it.
//
//   CoD4 MW 1.7.exe                           pre-launcher (play, CD-key, updates, logs)
//   CoD4 MW 1.7.exe --play [game arguments]   play directly
//   CoD4 MW 1.7.exe +<game arguments>         play directly
//   CoD4 MW 1.7.exe --pack <install> [<mod>]  build "<exe name>.dat" from an install
//   CoD4 MW 1.7.exe --update-only             self-update, then exit (0 ok, 1 failed, 2 updates off)
//   CoD4 MW 1.7.exe --join-lobby <id> [--password <pw>]   join a cod4-online Steam lobby
//   CoD4 MW 1.7.exe --lobby-type public|friends|private|none --play +set ... +map ...   host
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#include "../common/dat.h"
#include "../common/util.h"
#include "brand.h"
#include "feedback.h"
#include "pack.h"
#include "prelauncher.h"
#include "steamlobby.h"
#include "update.h"

#ifndef COD4ONLINE_VERSION
#define COD4ONLINE_VERSION "0.0.0-dev"
#endif

namespace {

const wchar_t kTitle[] = L"Call of Duty 4 - Modern Warfare 1.7";

void Fail(const std::wstring& msg) {
    util::Log(L"launcher", "FOUT: " + util::Narrow(msg));
    MessageBoxW(nullptr, msg.c_str(), kTitle, MB_ICONERROR | MB_OK);
}

// Redirected stdout/stderr (file or pipe, e.g. TwoFly reading --version) are kept; otherwise the
// output goes to the parent's console, or a new one.
bool KeepRedirected(DWORD which, FILE* stream, int fd) {
    HANDLE h = GetStdHandle(which);
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    const DWORD type = GetFileType(h);
    if (type != FILE_TYPE_DISK && type != FILE_TYPE_PIPE) return false;
    HANDLE dup = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return false;
    const int osfd = _open_osfhandle(reinterpret_cast<intptr_t>(dup), _O_TEXT);
    if (osfd < 0) {
        CloseHandle(dup);
        return false;
    }
    // In a GUI program the stream has no file descriptor yet: give it one, then point it at the handle.
    std::freopen("NUL", "w", stream);
    const bool ok = _dup2(osfd, fd) == 0;
    _close(osfd);
    setvbuf(stream, nullptr, _IONBF, 0);
    return ok;
}

void AttachOutput() {
    const bool out = KeepRedirected(STD_OUTPUT_HANDLE, stdout, 1);
    const bool err = KeepRedirected(STD_ERROR_HANDLE, stderr, 2);
    if (out && err) return;
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (out) return;  // stdout is what callers read; no console window just for stderr
        AllocConsole();
    }
    if (!out) std::freopen("CONOUT$", "w", stdout);
    if (!err) std::freopen("CONOUT$", "w", stderr);
}

// Files that stay inside the .dat and are served by the mod's virtual file system.
bool StaysVirtual(const std::string& path) {
    auto ends = [&](const char* suf) {
        size_t n = std::strlen(suf);
        return path.size() >= n && path.compare(path.size() - n, n, suf) == 0;
    };
    return ends(".iwd") || ends(".ff") || ends(".bik");
}

std::wstring CacheTarget(const std::wstring& cacheDir, const std::string& path) {
    const std::string modPrefix = "__mod__\\";
    if (path.rfind(modPrefix, 0) == 0) return cacheDir + L"\\" + util::Widen(path.substr(modPrefix.size()));
    return cacheDir + L"\\" + util::Widen(path);
}

bool ExtractEntry(HANDLE datFile, const dat::Entry& e, const std::wstring& target) {
    util::CreateDirs(util::Parent(target));
    std::wstring tmp = target + L".new";
    HANDLE out = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return false;
    std::vector<char> buf(1024 * 1024);
    uint64_t left = e.size, off = e.offset;
    bool ok = true;
    while (left > 0 && ok) {
        DWORD chunk = static_cast<DWORD>(left < buf.size() ? left : buf.size());
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(off);
        ov.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD got = 0, written = 0;
        ok = ReadFile(datFile, buf.data(), chunk, &got, &ov) && got == chunk &&
             WriteFile(out, buf.data(), chunk, &written, nullptr) && written == chunk;
        left -= chunk;
        off += chunk;
    }
    CloseHandle(out);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// Writes executables, DLLs and small files to MyGames\cache, only when they changed.
bool SyncCache(const std::wstring& datPath, const dat::Index& index, const std::wstring& cacheDir) {
    util::CreateDirs(cacheDir);
    const std::wstring stampPath = cacheDir + L"\\.cod4online-cache";
    std::string oldStamp = util::ReadTextFile(stampPath);
    std::string newStamp;

    HANDLE datFile = CreateFileW(datPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (datFile == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (const dat::Entry& e : index.Entries()) {
        if (StaysVirtual(e.path)) continue;
        char line[64];
        std::snprintf(line, sizeof(line), "|%llu|%llu\n", static_cast<unsigned long long>(e.offset),
                      static_cast<unsigned long long>(e.size));
        std::string key = e.path + line;
        newStamp += key;
        std::wstring target = CacheTarget(cacheDir, e.path);
        if (oldStamp.find(key) != std::string::npos && util::FileExists(target)) continue;
        if (!ExtractEntry(datFile, e, target)) {
            util::Log(L"launcher", "kan niet uitpakken: " + e.path);
            ok = false;
        }
    }
    CloseHandle(datFile);
    if (ok) util::WriteTextFile(stampPath, newStamp);
    return ok;
}

std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (wchar_t c : a) {
        if (c == L'"') out += L'\\';
        out += c;
    }
    return out + L"\"";
}

// Marks the game exe large-address-aware (4 GB instead of 2 GB of address space). Without it a
// high resolution with anti-aliasing runs out after a few map loads or a vid_restart (vsync,
// resolution): "DirectX didn't create a ...-byte vertex buffer: Out of video memory".
void EnsureLargeAddressAware(const std::wstring& exe) {
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;  // in use by a running game: it is patched next time
    IMAGE_DOS_HEADER dos{};
    IMAGE_FILE_HEADER fh{};
    DWORD got = 0, sig = 0;
    if (ReadFile(h, &dos, sizeof(dos), &got, nullptr) && got == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        SetFilePointer(h, dos.e_lfanew, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
        ReadFile(h, &sig, sizeof(sig), &got, nullptr) && sig == IMAGE_NT_SIGNATURE &&
        ReadFile(h, &fh, sizeof(fh), &got, nullptr) && got == sizeof(fh) &&
        !(fh.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE)) {
        fh.Characteristics |= IMAGE_FILE_LARGE_ADDRESS_AWARE;
        DWORD wrote = 0;
        SetFilePointer(h, dos.e_lfanew + 4, nullptr, FILE_BEGIN);
        if (WriteFile(h, &fh, sizeof(fh), &wrote, nullptr) && wrote == sizeof(fh))
            util::Log(L"launcher", "iw3mp.exe gemarkeerd als large-address-aware (4 GB)");
    }
    CloseHandle(h);
}

bool GameRunning(const std::wstring& gameExe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"iw3mp.exe") != 0) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(p, 0, path, &n) && _wcsicmp(path, gameExe.c_str()) == 0) found = true;
        CloseHandle(p);
    }
    CloseHandle(snap);
    return found;
}

// Makes sure every profile has PunkBuster off (PunkBuster is no longer available), and
// creates a first profile named after the Windows user when there is none yet.
void PrepareProfiles(const std::wstring& myGames, bool hasPunkBuster) {
    const std::wstring profiles = myGames + L"\\players\\profiles";
    bool any = false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((profiles + L"\\*").c_str(), &fd);
    std::vector<std::wstring> names;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') names.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    any = !names.empty();
    if (!any) {
        wchar_t user[64] = L"Player";
        DWORD n = 64;
        GetUserNameW(user, &n);
        std::wstring name = user;
        for (auto& c : name)
            if (!iswalnum(c) && c != L'_' && c != L'-') c = L'_';
        if (name.empty()) name = L"Player";
        util::CreateDirs(profiles + L"\\" + name);
        util::WriteTextFile(profiles + L"\\active.txt", util::Narrow(name));
        names.push_back(name);
        util::Log(L"launcher", "profiel aangemaakt: " + util::Narrow(name));
    }
    if (hasPunkBuster) return;
    for (const std::wstring& name : names) {
        std::wstring cfg = profiles + L"\\" + name + L"\\config_mp.cfg";
        std::string text = util::ReadTextFile(cfg);
        if (text.find("seta cl_punkbuster \"0\"") != std::string::npos) continue;
        // Drop an old PunkBuster line and append ours.
        std::string out;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size() - 1;
            std::string line = text.substr(pos, eol - pos + 1);
            if (line.find("cl_punkbuster") == std::string::npos) out += line;
            pos = eol + 1;
        }
        if (!out.empty() && out.back() != '\n') out += "\r\n";
        out += "seta cl_punkbuster \"0\"\r\n";
        util::WriteTextFile(cfg, out);
    }
}

std::wstring DatPath() {
    const std::wstring exePath = util::ModulePath(nullptr);
    return exePath.substr(0, exePath.find_last_of(L'.')) + L".dat";
}

// Exit codes of --update-only.
constexpr int kUpdateOk = 0, kUpdateFailed = 1, kUpdatesOff = 2;

// Checks GitHub: first the launcher itself, then the mod files in the .dat.
// Returns false when a new launcher has been started and this one must exit; with restarted set,
// that launcher's process handle goes there. *code gets one of the --update-only exit codes.
bool RunUpdates(std::string* status, int* code = nullptr, void** restarted = nullptr) {
    int dummy;
    if (!code) code = &dummy;
    *code = kUpdateOk;
    const std::wstring myGames = util::MyGamesDir();
    update::Manifest m;
    // Test runs of development builds: COD4ONLINE_NOUPDATE=1 skips the launcher and mod update.
    wchar_t flag[8] = {};
    if (GetEnvironmentVariableW(L"COD4ONLINE_NOUPDATE", flag, 8) && flag[0] == L'1') {
        *status = "updates skipped (COD4ONLINE_NOUPDATE)";
        *code = kUpdatesOff;
        return true;
    }
    if (!update::FetchManifest(&m)) {
        *status = "offline: no update check";
        *code = kUpdateFailed;
        return true;
    }
    if (!m.feedbackUrl.empty()) feedback::SetWebhookUrl(m.feedbackUrl);
    // Never replace a newer local build (or its mod files) with an older release.
    if (update::CompareVersions(m.version, COD4ONLINE_VERSION) < 0) {
        *status = "release is older than this build";
        return true;
    }
    update::SelfResult self =
        update::SelfUpdate(m, myGames + L"\\cache\\iw3mp.exe", COD4ONLINE_VERSION, restarted);
    if (self == update::SelfResult::Restarting) return false;
    const std::wstring datPath = DatPath();
    *status = util::FileExists(datPath) ? update::ApplyMod(m, datPath, myGames) : "data file missing";
    if (*status != "mod is up-to-date" && status->rfind("mod updated", 0) != 0) *code = kUpdateFailed;
    if (prelauncher::Cod4xEnabled()) {
        std::string c = update::ApplyCod4x(m, myGames);
        if (!c.empty()) *status += ", " + c;
        if (c.find("failed") != std::string::npos || c.find("could not") != std::string::npos) *code = kUpdateFailed;
    }
    if (self == update::SelfResult::Failed) {
        *status += ", launcher update failed (see logs)";
        *code = kUpdateFailed;
    }
    return true;
}

// --update-only: the normal self-update, then exit. No window and no message box, so it also
// works started hidden. A self-update restarts the new launcher with the same command line;
// this one waits for it and passes its exit code on.
int UpdateOnly() {
    std::string status;
    int code = kUpdateOk;
    void* restarted = nullptr;
    if (!RunUpdates(&status, &code, &restarted)) {
        DWORD rc = kUpdateFailed;
        if (restarted) {
            if (WaitForSingleObject(restarted, 10 * 60 * 1000) != WAIT_OBJECT_0 || !GetExitCodeProcess(restarted, &rc))
                rc = kUpdateFailed;
            CloseHandle(restarted);
        }
        util::Log(L"launcher", "--update-only: nieuwe launcher gestart, exitcode " + std::to_string(rc));
        return static_cast<int>(rc);
    }
    util::Log(L"launcher", "--update-only: " + status + " (exitcode " + std::to_string(code) + ", " +
                               (code == kUpdateOk ? "up-to-date of bijgewerkt" : code == kUpdatesOff ? "updates uit"
                                                                                                    : "mislukt") +
                               ")");
    return code;
}

// Removes "<name>" from args; true when it was there.
bool TakeFlag(std::vector<std::wstring>& args, const wchar_t* name) {
    for (size_t i = 0; i < args.size(); ++i)
        if (args[i] == name) {
            args.erase(args.begin() + i);
            return true;
        }
    return false;
}

// Removes "<name> <value>" from args; true when it was there (value may be empty when missing).
bool TakeValue(std::vector<std::wstring>& args, const wchar_t* name, std::wstring* value) {
    for (size_t i = 0; i < args.size(); ++i)
        if (args[i] == name) {
            *value = i + 1 < args.size() ? args[i + 1] : std::wstring();
            args.erase(args.begin() + i, args.begin() + std::min(args.size(), i + 2));
            return true;
        }
    return false;
}

// Keeps the console log of the last game session next to the other logs.
void CollectGameLog(const std::wstring& myGames) {
    const std::wstring src = myGames + L"\\main\\console_mp.log";
    if (util::FileExists(src)) {
        util::CreateDirs(myGames + L"\\logs");
        CopyFileW(src.c_str(), (myGames + L"\\logs\\console_mp.log").c_str(), FALSE);
    }
}

// The server tab reads Steam lobbies itself: it gets its own copy of steam_api.dll from the .dat
// (the game's copy in the cache must stay replaceable while the pre-launcher is open).
std::wstring LauncherSteamDll() {
    const std::wstring datPath = DatPath();
    dat::Index index;
    std::string err;
    if (!util::FileExists(datPath) || !index.Load(datPath, &err)) return {};
    const dat::Entry* e = index.Find("__mod__\\steam_api.dll");
    if (!e) return {};
    const std::wstring target = util::MyGamesDir() + L"\\cache\\launcher\\steam_api.dll";
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &fa) &&
        ((static_cast<uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow) == e->size)
        return target;
    HANDLE datFile = CreateFileW(datPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (datFile == INVALID_HANDLE_VALUE) return {};
    bool ok = ExtractEntry(datFile, *e, target);
    CloseHandle(datFile);
    return ok ? target : std::wstring();
}

int Launch(const std::vector<std::wstring>& passArgs, const std::string& extraIni = {}) {
    std::wstring datPath = DatPath();
    const std::wstring myGames = util::MyGamesDir();
    const std::wstring cacheDir = myGames + L"\\cache";

    if (!util::FileExists(datPath)) {
        Fail(L"The data file is missing:\n" + datPath +
             L"\n\nPut the .dat file with the same name next to the .exe.");
        return 1;
    }

    dat::Index index;
    std::string err;
    if (!index.Load(datPath, &err)) {
        Fail(L"The data file cannot be read (" + util::Widen(err) + L"):\n" + datPath);
        return 1;
    }
    if (!index.Find("iw3mp.exe")) {
        Fail(L"The data file does not contain iw3mp.exe.");
        return 1;
    }
    if (GameRunning(cacheDir + L"\\iw3mp.exe")) {
        util::Log(L"launcher", "spel draait al, niet nog een keer gestart");
        MessageBoxW(nullptr, L"Call of Duty 4 is already running.\n\nClose the game first, then start or join again.",
                    kTitle, MB_ICONINFORMATION | MB_OK);
        return 1;
    }
    if (!SyncCache(datPath, index, cacheDir)) {
        // A running game keeps its files locked; only fail if the game is not there at all.
        if (!util::FileExists(cacheDir + L"\\iw3mp.exe")) {
            Fail(L"Cannot prepare the game files in:\n" + cacheDir);
            return 1;
        }
    }

    // Only a genuinely empty Windows installation. An unreadable profile is not a new one.
    auto absent = [](const std::wstring& path) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    };
    const bool fresh = !GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") &&
                       absent(myGames + L"\\players\\profiles") &&
                       absent(myGames + L"\\cod4x\\CallofDuty4MW\\players\\profiles");
    std::wstring gameExe = cacheDir + L"\\iw3mp.exe";
    EnsureLargeAddressAware(gameExe);
    if (!GameRunning(gameExe)) {
        // Left behind when the game was closed hard; without it CoD4 does not ask for "safe mode".
        DeleteFileW((myGames + L"\\__iw3mp").c_str());
        PrepareProfiles(myGames, index.Find("pb\\pbcl.dll") != nullptr);
    }

    // The mod DLL (loaded by the game as d3d9.dll) reads this to find the .dat.
    const bool borderless = prelauncher::BorderlessEnabled();
    // CoD4x: only the DLL pinned (version + SHA-256) by our release manifest is loaded.
    std::wstring cod4xDll;
    if (prelauncher::Cod4xEnabled()) {
        std::string ver;
        cod4xDll = update::VerifiedCod4x(myGames, &ver);
        if (!cod4xDll.empty()) {
            // CoD4x loads the real Miles sound DLL as miles32.dll next to the exe.
            const std::wstring miles = cacheDir + L"\\miles32.dll";
            if (!util::FileExists(miles)) CopyFileW((cacheDir + L"\\mss32.dll").c_str(), miles.c_str(), TRUE);
            util::Log(L"launcher", "CoD4x " + ver + " wordt geladen");
        }
    }
    std::string ini = "dat=" + util::Narrow(datPath) + "\nhome=" + util::Narrow(myGames) +
                      "\nlauncher_version=" + COD4ONLINE_VERSION + "\nborderless=" + (borderless ? "1" : "0") +
                      "\ncod4x=" + util::Narrow(cod4xDll) + "\n";
    util::WriteTextFile(cacheDir + L"\\cod4online.ini", ini);

    // From the server tab: join a Steam game or host (read by the mod, see src/mod/steam.cpp).
    if (!extraIni.empty()) util::WriteTextFile(cacheDir + L"\\cod4online.ini", ini + extraIni);
    SetEnvironmentVariableW(L"SteamAppId", L"480");
    SetEnvironmentVariableW(L"SteamGameId", L"480");

    std::wstring cmd = QuoteArg(gameExe);
    bool hasLogfile = false;
    for (const std::wstring& a : passArgs) hasLogfile |= (a == L"logfile");
    // The game's console log (main\console_mp.log in My Games) makes troubleshooting possible.
    if (!hasLogfile) cmd += L" +set logfile 1";
    // CoD4x has its own config, and on a first start its sv_punkbuster is still on: it then stops at "Unable to
    // initialize Punkbuster" instead of the menu, and only saves "0" for the next start. PunkBuster no longer exists.
    if (!cod4xDll.empty() && !index.Find("pb\\pbcl.dll")) cmd += L" +set sv_punkbuster 0";
    // Borderless: the game runs windowed at the monitor's resolution, the mod removes the frame.
    if (borderless) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
        const int w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        cmd += L" +set r_fullscreen 0 +set r_mode " + std::to_wstring(w) + L"x" + std::to_wstring(h);
    } else if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        // The game saved "windowed" while borderless was on. Without this it would now start in a window with a frame.
        cmd += L" +set r_fullscreen 1";
    }
    if (fresh) {
        auto supplied = [&](const wchar_t* name) {
            for (const auto& a : passArgs)
                if (!_wcsicmp(a.c_str(), name)) return true;
            return false;
        };
        if (!supplied(L"r_vsync")) cmd += L" +set r_vsync 1";
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!supplied(L"r_displayRefresh") && !supplied(L"r_mode") &&
            EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency >= 24) {
            cmd += L" +set r_displayRefresh " + QuoteArg(std::to_wstring(mode.dmDisplayFrequency) + L" Hz");
        }
        util::Log(L"launcher", "eerste Windows-start: schermstand, expliciete keuzes gaan voor");
    }
    for (const std::wstring& a : passArgs) cmd += L" " + QuoteArg(a);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(gameExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, cacheDir.c_str(), &si,
                        &pi)) {
        Fail(L"The game cannot be started (error " + std::to_wstring(GetLastError()) + L").");
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    util::Log(L"launcher", "spel gestart");
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);

    if (!args.empty() && args[0] == L"--pack") {
        AttachOutput();
        if (args.size() < 2) {
            std::fprintf(stderr, "Usage: --pack <install folder> [<mod folder>]\n");
            return 2;
        }
        const std::wstring exePath = util::ModulePath(nullptr);
        std::wstring out = exePath.substr(0, exePath.find_last_of(L'.')) + L".dat";
        return PackDat(args[1], args.size() > 2 ? args[2] : L"", out);
    }
    if (!args.empty() && args[0] == L"--add-mod") {
        // Adds or replaces the mod files in an existing .dat (for development builds).
        AttachOutput();
        if (args.size() < 2) return 2;
        const std::wstring exePath = util::ModulePath(nullptr);
        std::wstring datPath = exePath.substr(0, exePath.find_last_of(L'.')) + L".dat";
        std::vector<std::pair<std::string, std::wstring>> files;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((args[1] + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    files.emplace_back("__mod__\\" + util::Narrow(fd.cFileName), args[1] + L"\\" + fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        int rc = AppendToDat(datPath, files);
        util::Log(L"launcher", "--add-mod: " + std::to_string(files.size()) + " bestanden, code " + std::to_string(rc));
        return rc;
    }
    if (!args.empty() && args[0] == L"--brand") {
        // --brand <iw3mp.exe> <target.exe>: give a copy of this launcher the game's icon.
        AttachOutput();
        if (args.size() < 3) return 2;
        if (!CopyFileW(util::ModulePath(nullptr).c_str(), args[2].c_str(), FALSE)) return 6;
        int rc = BrandWithIcon(args[1], args[2]);
        util::Log(L"launcher", "--brand: code " + std::to_string(rc));
        return rc;
    }
    if (!args.empty() && args[0] == L"--feedback") {
        // --feedback "<text>" [--no-logs]: sends feedback (and logs) without the window.
        AttachOutput();
        if (args.size() < 2) return 2;
        const std::wstring myGames = util::MyGamesDir();
        std::wstring zip;
        if (!(args.size() > 2 && args[2] == L"--no-logs")) {
            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            zip = std::wstring(tmp) + L"cod4online-logs.zip";
            if (!feedback::ZipLogs(myGames, zip)) zip.clear();
        }
        std::string err;
        bool ok = feedback::Send("**Feedback** (launcher v" COD4ONLINE_VERSION ")\n" + util::Narrow(args[1]), zip, &err);
        if (!zip.empty()) DeleteFileW(zip.c_str());
        std::printf("%s\n", ok ? "sent" : err.c_str());
        return ok ? 0 : 1;
    }
    if (!args.empty() && args[0] == L"--version") {
        AttachOutput();
        std::printf("%s\n", COD4ONLINE_VERSION);
        return 0;
    }

    util::Log(L"launcher", std::string("start, versie ") + COD4ONLINE_VERSION);
    update::CleanupOldLauncher();

    // Command-line switches for other launchers (TwoFly); see the README.
    if (TakeFlag(args, L"--update-only")) return UpdateOnly();
    CollectGameLog(util::MyGamesDir());

    std::wstring password, lobbyType, joinLobby;
    // A password never goes to a log; it reaches the game as "+set password".
    if (TakeValue(args, L"--password", &password) && !password.empty())
        args.insert(args.begin(), {L"+set", L"password", password});
    std::string extraIni;
    if (TakeValue(args, L"--lobby-type", &lobbyType)) {
        // Same meaning as lobby_type in cod4online.ini (src/mod/steam.cpp); none = LAN only.
        if (lobbyType == L"public" || lobbyType == L"friends" || lobbyType == L"private" || lobbyType == L"none") {
            extraIni += "lobby_type=" + util::Narrow(lobbyType) + "\n";
            util::Log(L"launcher", "--lobby-type " + util::Narrow(lobbyType));
        } else {
            util::Log(L"launcher", "--lobby-type onbekend, genegeerd: " + util::Narrow(lobbyType));
        }
    }
    bool openServers = false;
    if (TakeValue(args, L"--join-lobby", &joinLobby)) {
        const unsigned long long id = std::wcstoull(joinLobby.c_str(), nullptr, 10);
        steamlobby::LobbyInfo info;
        std::string why;
        if (steamlobby::Lookup(LauncherSteamDll(), id, 10000, &info, &why)) {
            util::Log(L"launcher", "--join-lobby " + std::to_string(id) + ": host " + std::to_string(info.owner) +
                                       " poort " + std::to_string(info.port) + " (" + info.name + ")");
            if (info.password && password.empty())
                util::Log(L"launcher", "--join-lobby: lobby heeft een wachtwoord en --password ontbreekt");
            extraIni += "join_lobby=" + std::to_string(id) + "\njoin_steam=" + std::to_string(info.owner) +
                        "\njoin_ip=" + steamlobby::kJoinIp + "\n";
            args.erase(std::remove(args.begin(), args.end(), std::wstring(L"--play")), args.end());
            args.insert(args.begin(), L"--play");
            args.insert(args.end(), {L"+connect", util::Widen(std::string(steamlobby::kJoinIp) + ":" +
                                                              std::to_string(info.port))});
        } else {
            // Never a dead end: the SERVERS tab shows what can be joined right now.
            util::Log(L"launcher", "--join-lobby " + util::Narrow(joinLobby) + " niet gelukt (" + why +
                                       "), tabblad SERVERS wordt geopend");
            openServers = true;
            args.clear();
        }
    }

    // Game arguments (or --play) start the game directly; otherwise the pre-launcher opens,
    // unless the user chose to skip it (holding Shift shows it anyway).
    bool direct = !args.empty();
    if (direct && args[0] == L"--play") args.erase(args.begin());
    if (!direct && !openServers && prelauncher::SkipRequested() && !(GetAsyncKeyState(VK_SHIFT) & 0x8000))
        direct = true;
    if (!direct) {
        if (openServers) SetEnvironmentVariableW(L"COD4ONLINE_TAB", L"servers");
        prelauncher::Callbacks cb;
        cb.updates = [](std::string* status) { return RunUpdates(status); };
        cb.play = [&args, &extraIni]() { return Launch(args, extraIni); };
        cb.playWith = [&args](const std::vector<std::wstring>& extra, const std::string& ini) {
            std::vector<std::wstring> all = args;
            all.insert(all.end(), extra.begin(), extra.end());
            return Launch(all, ini);
        };
        cb.steamDll = LauncherSteamDll;
        return prelauncher::Run(cb, COD4ONLINE_VERSION);
    }
    std::string status;
    if (!RunUpdates(&status)) return 0;
    return Launch(args, extraIni);
}
