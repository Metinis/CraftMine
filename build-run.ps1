# Builds CraftMine and runs it on Windows. Needs CMake and Visual Studio 2022 (or its Build Tools)
# with "Desktop development with C++".
#
# Usage (in PowerShell):
#   .\build-run.ps1                      # build and start the menu
#   .\build-run.ps1 -Singleplayer        # skip the menu
#   .\build-run.ps1 -HostGame            # skip the menu, players on the local network can join
#   .\build-run.ps1 -Name Bob -Server 192.168.1.5   # join a server
#   .\build-run.ps1 -Time night -FreezeTime
#   .\build-run.ps1 -Clean -DebugBuild -Validate -NoSteam
# If scripts are blocked: powershell -ExecutionPolicy Bypass -File build-run.ps1
param(
    [switch]$Singleplayer,
    [switch]$HostGame,
    [string]$Name,
    [string]$Server,
    [string]$Time,
    [switch]$FreezeTime,
    [switch]$DebugBuild,
    [switch]$Validate,   # needs the Vulkan SDK
    [switch]$NoSteam,
    [switch]$Clean
)
$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot
$Build = Join-Path $Root "build"
$Type = if ($DebugBuild) { "Debug" } else { "RelWithDebInfo" }

if ($Clean -and (Test-Path $Build)) { Remove-Item -Recurse -Force $Build }

$Steam = if ($NoSteam) { "OFF" } else { "ON" }
cmake -S $Root -B $Build -A x64 "-DCRAFTMINE_STEAM=$Steam"
if ($LASTEXITCODE -ne 0) { exit 1 }
cmake --build $Build --config $Type --parallel --target CraftMine
if ($LASTEXITCODE -ne 0) { exit 1 }

# The game saves chunks to ..\save relative to its working directory.
New-Item -ItemType Directory -Force (Join-Path $Root "save\chunkData") | Out-Null

$GameArgs = @()
if ($Singleplayer) { $GameArgs += "--singleplayer" }
if ($HostGame) { $GameArgs += "--host" }
if ($Name) { $GameArgs += "--name=$Name" }
if ($Server) { $GameArgs += "--server=$Server" }
if ($Time) { $GameArgs += "--time=$Time" }
if ($FreezeTime) { $GameArgs += "--freeze-time" }
if ($Validate) { $env:CRAFTMINE_VALIDATE = "1" }

# Resource paths are relative ("../resources/..."), so run from the build directory.
Push-Location $Build
try { & .\CraftMine.exe @GameArgs } finally { Pop-Location }
