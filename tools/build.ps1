# Bouwt de launcher en de mod-DLL (32-bit) met MinGW-w64 (WinLibs, i686) en CMake.
#   powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-Toolchain W:\GamesDev\_tools\llvm-mingw]
param([string]$Toolchain = "W:\GamesDev\_tools\llvm-mingw")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$env:PATH = "$Toolchain\bin;$env:PATH"
cmake -S $root -B "$root\build" -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build "$root\build" -j 8
New-Item -ItemType Directory -Force "$root\dist\mod" | Out-Null
Copy-Item "$root\build\CoD4 MW 1.7.exe" "$root\dist\" -Force
Copy-Item "$root\build\d3d9.dll" "$root\dist\mod\" -Force
Write-Host "Klaar: $root\dist"
