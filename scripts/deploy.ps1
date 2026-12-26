[CmdletBinding()]
param(
    [string]$GameDir = 'E:\Games\Cyberpunk2077',
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [switch]$SkipNative,
    [switch]$SkipRedscript,
    [switch]$SkipCET,
    [switch]$SkipAssets
)

$ErrorActionPreference = 'Stop'
$modRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path

$nativeDll = Join-Path $modRoot "build\$Configuration\bin\LiveViewCore.dll"
$panelArchive = Join-Path $modRoot 'build\archive\LiveView_Panels.archive'
$redsDir = Join-Path $modRoot 'src\redscript'
$cetDir = Join-Path $modRoot 'src\cet\LiveViewDev'

$pluginDest = Join-Path $GameDir 'red4ext\plugins\LiveViewCore'
$redsDest = Join-Path $GameDir 'r6\scripts\LiveView'
$cetDest = Join-Path $GameDir 'bin\x64\plugins\cyber_engine_tweaks\mods\LiveViewDev'
$modArchiveDir = Join-Path $GameDir 'archive\pc\mod'

if (-not $SkipNative) {
    if (-not (Test-Path -LiteralPath $nativeDll)) {
        throw "Native build not found: $nativeDll. Run mods\LiveView\scripts\build.ps1 first."
    }
    New-Item -ItemType Directory -Force -Path $pluginDest | Out-Null
    Copy-Item -LiteralPath $nativeDll -Destination (Join-Path $pluginDest 'LiveViewCore.dll') -Force
    Write-Host "[LiveView] plugin -> $(Join-Path $pluginDest 'LiveViewCore.dll')"
}

if (-not $SkipRedscript) {
    New-Item -ItemType Directory -Force -Path $redsDest | Out-Null
    Get-ChildItem -LiteralPath $redsDir -Filter '*.reds' -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $redsDest $_.Name) -Force
    }
    Write-Host "[LiveView] redscript -> $redsDest"
}

if (-not $SkipCET) {
    New-Item -ItemType Directory -Force -Path $cetDest | Out-Null
    Copy-Item -LiteralPath (Join-Path $cetDir 'init.lua') -Destination (Join-Path $cetDest 'init.lua') -Force
    Write-Host "[LiveView] CET dev -> $cetDest"
}

if (-not $SkipAssets) {
    if (-not (Test-Path -LiteralPath $panelArchive)) {
        throw "Panel archive not found: $panelArchive. Run mods\LiveView\tools\build_assets.py first."
    }
    New-Item -ItemType Directory -Force -Path $modArchiveDir | Out-Null
    Copy-Item -LiteralPath $panelArchive -Destination (Join-Path $modArchiveDir 'LiveView_Panels.archive') -Force
    Write-Host "[LiveView] assets -> $(Join-Path $modArchiveDir 'LiveView_Panels.archive')"
    $sepArchive = Join-Path $modRoot 'build\archive_sep\LiveView_SepProbe.archive'
    if (Test-Path -LiteralPath $sepArchive) {
        Copy-Item -LiteralPath $sepArchive -Destination (Join-Path $modArchiveDir 'LiveView_SepProbe.archive') -Force
        Write-Host "[LiveView] sep probe -> $(Join-Path $modArchiveDir 'LiveView_SepProbe.archive')"
    }
}

Write-Host '[LiveView] Deploy done. Restart the game (native DLL + redscript + archive). CET Lua can hot-reload with F12 Reload Mods.'
