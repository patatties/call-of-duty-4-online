// Incremental mod and launcher updates from the GitHub releases of patatties/call-of-duty-4-online.
//
// Each release carries "mod-manifest.txt" plus the mod files as assets. Only mod files
// are ever published; game files never leave the user's own .dat.
//
// mod-manifest.txt:
//   version <x.y.z>
//   file <sha256-hex> <size> <path-in-dat> <asset-name>
//   launcher <x.y.z> <sha256-hex> <size> <asset-name>
//   feedback <discord-webhook-url>          (optional, replaces the built-in one)
//   cod4x <version> <sha256-hex> <size> <dll-name> <path on github.com under /callofduty4x/CoD4x_Client_pub/releases/download/>
//   cod4xfile <sha256-hex> <size> <zone|main>\<name> <path on github.com, as above>
//
// The launcher asset is our own code only (no game icon); the icon is added locally.
//
// Every release also carries checksums.txt (sha256sum format: "<sha256> *<asset>"). The manifest
// and every asset we install (launcher, mod files) must be listed there with the same hash; a
// missing or mismatching entry rejects the whole release.
#include "update.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <cctype>
#include <cstdio>
#include <sstream>
#include <vector>

#include "../common/dat.h"
#include "../common/util.h"
#include "brand.h"
#include "pack.h"

namespace update {
namespace {

const wchar_t kManifestPath[] = L"/patatties/call-of-duty-4-online/releases/latest/download/mod-manifest.txt";
const wchar_t kAssetPrefix[] = L"/patatties/call-of-duty-4-online/releases/latest/download/";
constexpr DWORD kTimeoutMs = 3000;

// Releases come from github.com; UpdateBaseUrl allows a local fake feed for tests
// (COD4ONLINE_UPDATE_URL=http://127.0.0.1:<port>, no trailing slash).
std::wstring UpdateBaseUrl() {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(L"COD4ONLINE_UPDATE_URL", buf, 1024);
    if (n == 0 || n >= 1024) return L"https://github.com";
    std::wstring s(buf, n);
    while (!s.empty() && s.back() == L'/') s.pop_back();
    return s;
}

bool HttpGet(const std::wstring& path, std::string* body, size_t maxBytes) {
    const std::wstring url = UpdateBaseUrl() + path;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256] = {};
    wchar_t urlPath[2048] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = urlPath;
    parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts)) return false;
    HINTERNET session = WinHttpOpen(L"cod4-online-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(L"cod4-online-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) return false;
    }
    WinHttpSetTimeouts(session, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs * 10);
    bool ok = false;
    HINTERNET conn = WinHttpConnect(session, host, parts.nPort, 0);
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, flags)
                         : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(req, &avail)) { ok = false; break; }
                if (avail == 0) break;
                size_t old = body->size();
                if (old + avail > maxBytes) { ok = false; break; }
                body->resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(req, body->data() + old, avail, &got)) { ok = false; break; }
                body->resize(old + got);
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

std::string Sha256Hex(const void* data, size_t size) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0);
        BCryptFinishHash(hash, digest, sizeof(digest), 0);
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    char hex[65];
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

std::string DatEntryHash(const std::wstring& datPath, const dat::Entry& e) {
    if (e.size > 256ull * 1024 * 1024) return {};
    HANDLE h = CreateFileW(datPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::vector<char> buf(static_cast<size_t>(e.size));
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(e.offset);
    ov.OffsetHigh = static_cast<DWORD>(e.offset >> 32);
    DWORD got = 0;
    bool ok = buf.empty() || (ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, &ov) && got == buf.size());
    CloseHandle(h);
    return ok ? Sha256Hex(buf.data(), buf.size()) : std::string();
}

bool SafeAssetName(const std::string& s) {
    if (s.empty() || s.size() > 128) return false;
    for (char c : s)
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')) return false;
    return true;
}

// Returns the lowercase hex string when s is a 64-character SHA-256, otherwise empty.
std::string HexSha256(const std::string& s) {
    if (s.size() != 64) return {};
    std::string out = s;
    for (char& c : out) {
        if (!isxdigit(static_cast<unsigned char>(c))) return {};
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

}  // namespace

std::string ChecksumFor(const Manifest& m, const std::string& asset) {
    auto it = m.checksums.find(asset);
    return it == m.checksums.end() ? std::string() : it->second;
}

bool FetchManifest(Manifest* m) {
    std::string text;
    if (!HttpGet(kManifestPath, &text, 64 * 1024)) {
        util::Log(L"update", "geen update-informatie (offline of geen release)");
        return false;
    }
    // checksums.txt from the same release: the manifest must match its entry, and every asset we
    // install must be listed there with the same hash as in the manifest.
    std::string sumsText;
    if (!HttpGet(std::wstring(kAssetPrefix) + L"checksums.txt", &sumsText, 256 * 1024)) {
        util::Log(L"update", "checksums.txt ontbreekt of is niet op te halen, update geweigerd");
        return false;
    }
    m->checksums.clear();
    {
        std::istringstream sums(sumsText);
        std::string line;
        bool bad = false;
        while (std::getline(sums, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::istringstream ls(line);
            std::string sha, name;
            ls >> sha >> name;
            if (!name.empty() && name[0] == '*') name.erase(0, 1);
            sha = HexSha256(sha);
            if (sha.empty() || !SafeAssetName(name) || m->checksums.count(name)) {
                bad = true;
                break;
            }
            m->checksums[name] = sha;
        }
        if (bad || m->checksums.empty()) {
            util::Log(L"update", "checksums.txt is ongeldig, update geweigerd");
            return false;
        }
    }
    m->manifestSha256 = Sha256Hex(text.data(), text.size());
    const std::string manifestSum = ChecksumFor(*m, "mod-manifest.txt");
    if (manifestSum.empty() || manifestSum != m->manifestSha256) {
        util::Log(L"update", "mod-manifest.txt hash klopt niet met checksums.txt, update geweigerd");
        return false;
    }
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "version") {
            ls >> m->version;
        } else if (kind == "file") {
            ManifestFile f;
            ls >> f.sha256 >> f.size >> f.path >> f.asset;
            f.sha256 = HexSha256(f.sha256);
            f.path = dat::NormalisePath(f.path);
            // Updates may only touch mod files, never game files.
            if (!f.sha256.empty() && f.path.rfind("__mod__\\", 0) == 0 && f.path.find("..") == std::string::npos &&
                SafeAssetName(f.asset))
                m->files.push_back(f);
        } else if (kind == "cod4x") {
            Cod4xAsset c;
            ls >> c.version >> c.sha256 >> c.size >> c.name >> c.path;
            c.sha256 = HexSha256(c.sha256);
            if (!c.sha256.empty() && c.size > 0 && SafeAssetName(c.name) && SafeAssetName(c.version) &&
                c.path.rfind("/callofduty4x/CoD4x_Client_pub/releases/download/", 0) == 0 &&
                c.path.find("..") == std::string::npos && c.path.find_first_of(" ?#%\\") == std::string::npos)
                m->cod4x = c;
        } else if (kind == "cod4xfile") {
            Cod4xFile c;
            std::string rel;
            ls >> c.sha256 >> c.size >> rel >> c.path;
            c.sha256 = HexSha256(c.sha256);
            rel = dat::NormalisePath(rel);
            const size_t slash = rel.find('\\');
            if (slash != std::string::npos) {
                c.dir = rel.substr(0, slash);
                c.name = rel.substr(slash + 1);
            }
            if (!c.sha256.empty() && c.size > 0 && (c.dir == "zone" || c.dir == "main") && SafeAssetName(c.name) &&
                c.path.rfind("/callofduty4x/CoD4x_Client_pub/releases/download/", 0) == 0 &&
                c.path.find("..") == std::string::npos && c.path.find_first_of(" ?#%\\") == std::string::npos)
                m->cod4xFiles.push_back(c);
        } else if (kind == "feedback") {
            ls >> m->feedbackUrl;
        } else if (kind == "launcher") {
            LauncherAsset l;
            ls >> l.version >> l.sha256 >> l.size >> l.asset;
            l.sha256 = HexSha256(l.sha256);
            if (!l.version.empty() && !l.sha256.empty() && l.size > 0 && SafeAssetName(l.asset)) m->launcher = l;
        }
    }
    m->ok = !m->version.empty();
    if (!m->ok) return false;
    // Every installable asset must be covered by checksums.txt with the very same hash.
    for (const ManifestFile& f : m->files) {
        if (ChecksumFor(*m, f.asset) != f.sha256) {
            util::Log(L"update", "checksums.txt mist of wijkt af voor " + f.asset + ", update geweigerd");
            return false;
        }
    }
    if (!m->launcher.asset.empty() && ChecksumFor(*m, m->launcher.asset) != m->launcher.sha256) {
        util::Log(L"update", "checksums.txt mist of wijkt af voor " + m->launcher.asset + ", update geweigerd");
        return false;
    }
    // The manifest version is the release tag; a launcher for another version makes the release
    // inconsistent (partial/mixed upload), so refuse it.
    if (!m->launcher.asset.empty() && CompareVersions(m->version, m->launcher.version) != 0) {
        util::Log(L"update", "manifestversie " + m->version + " wijkt af van launcherversie " + m->launcher.version +
                                 ", update geweigerd");
        return false;
    }
    return true;
}

void CleanupOldLauncher() {
    const std::wstring exe = util::ModulePath(nullptr);
    DeleteFileW((exe + L".old").c_str());
    DeleteFileW((exe + L".new").c_str());
}

int CompareVersions(const std::string& a, const std::string& b) {
    int av[3] = {0, 0, 0}, bv[3] = {0, 0, 0};
    std::sscanf(a.c_str(), "%d.%d.%d", &av[0], &av[1], &av[2]);
    std::sscanf(b.c_str(), "%d.%d.%d", &bv[0], &bv[1], &bv[2]);
    for (int i = 0; i < 3; ++i) {
        if (av[i] != bv[i]) return av[i] < bv[i] ? -1 : 1;
    }
    return 0;
}

SelfResult SelfUpdate(const Manifest& m, const std::wstring& iconSource, const std::string& currentVersion,
                      void** restarted) {
    if (m.launcher.version.empty() || CompareVersions(m.launcher.version, currentVersion) <= 0)
        return SelfResult::NotNeeded;
    // Development builds and a just-updated launcher never replace themselves (no update loops).
    if (currentVersion.find("-dev") != std::string::npos) return SelfResult::NotNeeded;
    wchar_t flag[8];
    if (GetEnvironmentVariableW(L"COD4ONLINE_SELFUPDATED", flag, 8) ||
        GetEnvironmentVariableW(L"COD4ONLINE_NOSELFUPDATE", flag, 8))
        return SelfResult::NotNeeded;

    const std::wstring exe = util::ModulePath(nullptr);
    const std::wstring fresh = exe + L".new", old = exe + L".old";
    const std::string expected = ChecksumFor(m, m.launcher.asset);
    if (expected.empty() || expected != m.launcher.sha256) {
        util::Log(L"update", "launcher niet in checksums.txt of hash wijkt af, launcher niet bijgewerkt");
        return SelfResult::Failed;
    }
    std::string body;
    if (!HttpGet(kAssetPrefix + util::Widen(m.launcher.asset), &body, 64 * 1024 * 1024) ||
        body.size() != m.launcher.size || Sha256Hex(body.data(), body.size()) != expected) {
        util::Log(L"update", "launcher-download mislukt of hash klopt niet, launcher niet bijgewerkt");
        return SelfResult::Failed;
    }
    if (!util::WriteTextFile(fresh, body)) {
        util::Log(L"update", "kan de nieuwe launcher niet naast de oude zetten (map alleen-lezen?)");
        return SelfResult::Failed;
    }
    // The release exe has no icon of its own: the game icon comes from the user's own iw3mp.exe.
    if (util::FileExists(iconSource) && BrandWithIcon(iconSource, fresh) != 0)
        util::Log(L"update", "icoon zetten mislukt, launcher werkt zonder CoD-icoon");
    // A running exe can be renamed but not overwritten.
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        util::Log(L"update", "kan de draaiende launcher niet hernoemen, fout " + std::to_string(GetLastError()));
        DeleteFileW(fresh.c_str());
        return SelfResult::Failed;
    }
    if (!MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        util::Log(L"update", "kan de nieuwe launcher niet plaatsen, oude teruggezet");
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        return SelfResult::Failed;
    }
    util::Log(L"update", "launcher bijgewerkt van " + currentVersion + " naar " + m.launcher.version + ", herstart");
    SetEnvironmentVariableW(L"COD4ONLINE_SELFUPDATED", L"1");
    std::wstring cmd = GetCommandLineW();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        util::Log(L"update", "herstart mislukt, fout " + std::to_string(GetLastError()));
        return SelfResult::Failed;  // the new exe is in place and runs next time
    }
    CloseHandle(pi.hThread);
    if (restarted) *restarted = pi.hProcess;
    else CloseHandle(pi.hProcess);
    return SelfResult::Restarting;
}

namespace {

bool FileHasHash(const std::wstring& path, uint64_t size, const std::string& sha) {
    std::string have = util::ReadTextFile(path);
    return have.size() == size && Sha256Hex(have.data(), have.size()) == sha;
}

// CoD4x's own folder (LocalAppData, moved to My Games\cod4x\CallofDuty4MW) gets every file; the .ff also
// goes to My Games\zone, where the game itself looks for zones.
bool ApplyCod4xFiles(const Manifest& m, const std::wstring& myGames) {
    bool ok = true;
    for (const Cod4xFile& f : m.cod4xFiles) {
        const std::wstring rel = util::Widen(f.dir) + L"\\" + util::Widen(f.name);
        // CoD4x only accepts its jcod4x_*.iwd from fs_savepath (its own folder); one in My Games\main
        // is "invalid" and breaks the game (missing radar images), so an old copy there is removed.
        const std::wstring own = myGames + L"\\cod4x\\CallofDuty4MW\\" + rel;
        std::vector<std::wstring> targets = {own};
        if (f.dir == "zone") targets.push_back(myGames + L"\\" + rel);
        else if (FileHasHash(myGames + L"\\" + rel, f.size, f.sha256)) DeleteFileW((myGames + L"\\" + rel).c_str());
        bool current = true;
        for (const auto& t : targets) current = current && FileHasHash(t, f.size, f.sha256);
        if (current) continue;
        std::string body;
        if (!HttpGet(util::Widen(f.path), &body, 64 * 1024 * 1024) || body.size() != f.size ||
            Sha256Hex(body.data(), body.size()) != f.sha256) {
            util::Log(L"update", "CoD4x-bestand mislukt of hash klopt niet: " + f.name);
            ok = false;
            continue;
        }
        for (const auto& t : targets) {
            util::CreateDirs(util::Parent(t));
            if (!util::WriteTextFile(t, body)) ok = false;
        }
        util::Log(L"update", "CoD4x-bestand opgehaald: " + f.dir + "\\" + f.name);
    }
    return ok;
}

std::string ApplyCod4xDll(const Manifest& m, const std::wstring& myGames);

}  // namespace

std::string ApplyCod4x(const Manifest& m, const std::wstring& myGames) {
    if (m.cod4x.name.empty()) return {};
    const std::string status = ApplyCod4xDll(m, myGames);
    if (!ApplyCod4xFiles(m, myGames)) return "CoD4x files download failed";
    return status;
}

namespace {

std::string ApplyCod4xDll(const Manifest& m, const std::wstring& myGames) {
    const Cod4xAsset& c = m.cod4x;
    const std::wstring dir = myGames + L"\\cod4x";
    const std::wstring dll = dir + L"\\" + util::Widen(c.name);
    std::string have = util::ReadTextFile(dll);
    if (have.size() == c.size && Sha256Hex(have.data(), have.size()) == c.sha256) {
        util::WriteTextFile(dir + L"\\pinned.txt", c.sha256 + " " + c.name + " " + c.version + "\n");
        return "CoD4x " + c.version;
    }
    std::string body;
    if (!HttpGet(util::Widen(c.path), &body, 64 * 1024 * 1024) || body.size() != c.size ||
        Sha256Hex(body.data(), body.size()) != c.sha256) {
        util::Log(L"update", "CoD4x-download mislukt of hash klopt niet, CoD4x niet bijgewerkt");
        return "CoD4x download failed";
    }
    util::CreateDirs(dir);
    if (!util::WriteTextFile(dll, body)) return "CoD4x could not be saved";
    util::WriteTextFile(dir + L"\\pinned.txt", c.sha256 + " " + c.name + " " + c.version + "\n");
    util::Log(L"update", "CoD4x " + c.version + " downloaded");
    return "CoD4x " + c.version + " downloaded";
}

}  // namespace

std::wstring VerifiedCod4x(const std::wstring& myGames, std::string* version) {
    const std::wstring dir = myGames + L"\\cod4x";
    std::istringstream pin(util::ReadTextFile(dir + L"\\pinned.txt"));
    std::string sha, name, ver;
    pin >> sha >> name >> ver;
    if (sha.size() != 64 || !SafeAssetName(name)) return {};
    const std::wstring dll = dir + L"\\" + util::Widen(name);
    std::string have = util::ReadTextFile(dll);
    if (have.empty() || Sha256Hex(have.data(), have.size()) != sha) {
        util::Log(L"launcher", "CoD4x-dll klopt niet met de vastgezette hash, wordt niet geladen");
        return {};
    }
    if (version) *version = ver;
    return dll;
}

std::string ApplyMod(const Manifest& m, const std::wstring& datPath, const std::wstring& myGames) {
    dat::Index index;
    if (!index.Load(datPath, nullptr)) return "data file not readable";

    const std::wstring staging = myGames + L"\\update-staging";
    util::CreateDirs(staging);
    std::vector<std::pair<std::string, std::wstring>> toAppend;
    for (const ManifestFile& f : m.files) {
        const dat::Entry* e = index.Find(f.path);
        if (e && e->size == f.size && DatEntryHash(datPath, *e) == f.sha256) continue;
        const std::string expected = ChecksumFor(m, f.asset);
        if (expected.empty() || expected != f.sha256) {
            util::Log(L"update", "asset niet in checksums.txt of hash wijkt af: " + f.asset + ", update overgeslagen");
            return "mod update failed (see logs)";  // all or nothing
        }
        std::string body;
        if (!HttpGet(kAssetPrefix + util::Widen(f.asset), &body, 64 * 1024 * 1024) || body.size() != f.size ||
            Sha256Hex(body.data(), body.size()) != expected) {
            util::Log(L"update", "download mislukt of hash klopt niet: " + f.asset + ", update overgeslagen");
            return "mod update failed (see logs)";  // all or nothing
        }
        std::wstring local = staging + L"\\" + util::Widen(f.asset);
        util::WriteTextFile(local, body);
        toAppend.emplace_back(f.path, local);
    }
    if (toAppend.empty()) {
        util::WriteTextFile(myGames + L"\\mod-version.txt", m.version);
        util::Log(L"update", "mod is up-to-date (" + m.version + ")");
        return "mod is up-to-date";
    }
    int rc = AppendToDat(datPath, toAppend);
    for (const auto& f : toAppend) DeleteFileW(f.second.c_str());
    if (rc != 0) {
        util::Log(L"update", "bijwerken mislukt, code " + std::to_string(rc));
        return "mod update failed (see logs)";
    }
    util::WriteTextFile(myGames + L"\\mod-version.txt", m.version);
    util::Log(L"update", "bijgewerkt naar " + m.version);
    return "mod updated to " + m.version;
}

}  // namespace update
