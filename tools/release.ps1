# Puts the files of a release in -Out. Publishes nothing. Only our own files, never game files.
#   powershell -ExecutionPolicy Bypass -File tools\release.ps1 -Build <folder with CoD4 MW 1.7.exe and d3d9.dll>
#       -Previous <folder of the last release> -Out <folder>
# The pins of CoD4x and the files of the Mac app come from the last release; mac\app\build.py makes new Mac files.
param([Parameter(Mandatory)][string]$Build, [Parameter(Mandatory)][string]$Previous, [Parameter(Mandatory)][string]$Out,
    [string]$SignTool = "C:\DEV\GamesDev\twofly\tools\sign.ps1")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$version = (Get-Content "$root\VERSION" -TotalCount 1).Trim()
$v = (Get-Item "$Build\CoD4 MW 1.7.exe").VersionInfo.ProductVersion
if ($v -ne $version) { throw "the launcher says version $v, not ${version}: build first" }

# The mod file is signed before anything is hashed: every byte written to it later breaks the signature. The launcher
# is not: updaters still put the game's icon into it on the player's PC.
if ((Get-AuthenticodeSignature -LiteralPath "$Build\d3d9.dll").Status -ne "Valid") {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $SignTool "$Build\d3d9.dll"
    if ($LASTEXITCODE) { throw "signing failed or is not set up (exit $LASTEXITCODE): no release without signatures" }
}

if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory $Out | Out-Null
Copy-Item "$Build\CoD4 MW 1.7.exe" "$Out\cod4-online-launcher.exe"
Copy-Item "$Build\d3d9.dll", "$root\twofly.json" $Out
$mac = "CoD4Online-mac-app.zip", "twofly-mac.json", "cod4-mac-launcher.sh"
foreach ($f in $mac) { Copy-Item "$Previous\$f" $Out }
function Get-Sha([string]$file) { (Get-FileHash "$Out\$file" -Algorithm SHA256).Hash.ToLower() }
function Get-Line([string]$file) { "{0} {1}" -f (Get-Sha $file), (Get-Item "$Out\$file").Length }
$lines = @(
    "version $version"
    "launcher $version $(Get-Line 'cod4-online-launcher.exe') cod4-online-launcher.exe"
    "file $(Get-Line 'd3d9.dll') __mod__\d3d9.dll d3d9.dll"
) + @(Get-Content "$Previous\mod-manifest.txt" | Where-Object { $_ -match "^cod4x(file)? " })
[IO.File]::WriteAllText("$Out\mod-manifest.txt", ($lines -join "`n") + "`n")
$sums = @("mod-manifest.txt", "cod4-online-launcher.exe", "d3d9.dll", "twofly.json") + $mac | ForEach-Object { "$(Get-Sha $_) *$_" }
[IO.File]::WriteAllText("$Out\checksums.txt", ($sums -join "`n") + "`n")
Get-ChildItem $Out | Select-Object Name, Length
