# Start het spel kort op de achtergrond (venster, zonder geluid) en verzamelt de logs.
#   powershell -ExecutionPolicy Bypass -File tools\smoke-test.ps1 -Exe "W:\GamesDev\call-of-duty-4\work\out\CoD4 MW 1.7.exe" [-Map mp_backlot] [-Seconds 45]
param([Parameter(Mandatory=$true)][string]$Exe, [string]$Map = "", [int]$Seconds = 45)
$ErrorActionPreference = "Stop"
$mygames = Join-Path ([Environment]::GetFolderPath("MyDocuments")) "My Games\Call of Duty 4 - Modern Warfare"
$gameArgs = @("+set", "r_fullscreen", "0", "+set", "r_mode", "640x480", "+set", "logfile", "2",
          "+set", "com_introPlayed", "1", "+set", "vid_xpos", "40", "+set", "vid_ypos", "40")
if ($Map) { $gameArgs += @("+map", $Map) }
$env:COD4ONLINE_TESTMODE = "1"
Start-Process -FilePath $Exe -ArgumentList $gameArgs -WindowStyle Normal
Start-Sleep -Seconds $Seconds
$p = Get-Process iw3mp -ErrorAction SilentlyContinue
$running = [bool]$p
if ($p) { $p | Stop-Process -Force }
Remove-Item (Join-Path $mygames "__iw3mp") -ErrorAction SilentlyContinue
Write-Host "Spel draaide na $Seconds s: $running"
foreach ($f in @("logs\launcher.log", "logs\mod.log", "logs\update.log", "main\console_mp.log")) {
  $path = Join-Path $mygames $f
  Write-Host "===== $f"
  if (Test-Path $path) { Get-Content $path -Tail 80 } else { Write-Host "(ontbreekt)" }
}
Write-Host "===== inhoud profielmap"
Get-ChildItem $mygames -Recurse -Depth 2 | Where-Object { $_.FullName -notlike "*\cache\*" } | Select-Object -First 60 FullName
