#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace update {

struct ManifestFile {
    std::string sha256;
    uint64_t size = 0;
    std::string path;
    std::string asset;
};

struct LauncherAsset {
    std::string version;
    std::string sha256;
    uint64_t size = 0;
    std::string asset;
};

// The official CoD4x client DLL, pinned by version and SHA-256 in our manifest and downloaded
// from the CoD4x project's own GitHub releases (never redistributed by us).
struct Cod4xAsset {
    std::string version;
    std::string sha256;
    uint64_t size = 0;
    std::string name;  // e.g. cod4x_021.dll
    std::string path;  // /callofduty4x/CoD4x_Client_pub/releases/download/...
};

// A data file that belongs to that CoD4x release (cod4x_patchv2.ff, jcod4x_00.iwd), same source.
struct Cod4xFile {
    std::string sha256;
    uint64_t size = 0;
    std::string dir;   // "zone" or "main"
    std::string name;  // e.g. cod4x_patchv2.ff
    std::string path;  // /callofduty4x/CoD4x_Client_pub/releases/download/...
};

struct Manifest {
    bool ok = false;
    std::string version;
    std::vector<ManifestFile> files;
    LauncherAsset launcher;
    std::string feedbackUrl;
    Cod4xAsset cod4x;
    std::vector<Cod4xFile> cod4xFiles;
    // SHA-256 of the manifest text itself, verified against checksums.txt.
    std::string manifestSha256;
    // Asset file name -> SHA-256 from the release's checksums.txt.
    std::unordered_map<std::string, std::string> checksums;
};

// Reads mod-manifest.txt and checksums.txt of the latest GitHub release and verifies that the
// manifest matches checksums.txt and that every asset it installs is listed there with the same
// hash. Every network step times out after a few seconds; false means offline, no release, or
// an untrustworthy release.
bool FetchManifest(Manifest* m);

// The checksums.txt SHA-256 for an asset, or empty when the release does not list it.
std::string ChecksumFor(const Manifest& m, const std::string& asset);

enum class SelfResult { NotNeeded, Restarting, Failed };

// Compares dotted versions (x.y.z): -1 if a < b, 0 if equal, 1 if a > b.
int CompareVersions(const std::string& a, const std::string& b);

// Replaces this exe with the release's launcher when its version is newer, gives it the icon of
// iconSource and starts it with the same command line. Restarting means: exit now. With
// restarted set, it receives the new launcher's process handle (the caller closes it).
SelfResult SelfUpdate(const Manifest& m, const std::wstring& iconSource, const std::string& currentVersion,
                      void** restarted = nullptr);

// Removes "<exe>.old" left by a self-update.
void CleanupOldLauncher();

// Makes sure My Games\cod4x holds the pinned CoD4x DLL, and My Games\zone and \main its data files
// (CoD4x servers refuse clients without the matching cod4x_patchv2.ff). Returns a short status line.
std::string ApplyCod4x(const Manifest& m, const std::wstring& myGames);

// The CoD4x DLL to load, only when its SHA-256 still matches the pinned one; empty otherwise.
std::wstring VerifiedCod4x(const std::wstring& myGames, std::string* version);

// Appends changed mod files to the .dat (all or nothing). Returns a short status line.
std::string ApplyMod(const Manifest& m, const std::wstring& datPath, const std::wstring& myGames);

}  // namespace update
