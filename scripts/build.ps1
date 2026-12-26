[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    [string]$SdkDir = ''
)

$ErrorActionPreference = 'Stop'
$modRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$repoRoot = (Resolve-Path (Join-Path $modRoot '..\..')).Path

if ([string]::IsNullOrWhiteSpace($SdkDir)) {
    $SdkDir = Join-Path $repoRoot 'third_party\red4ext-sdk'
}
$SdkDir = (Resolve-Path -LiteralPath $SdkDir).Path
if (-not (Test-Path -LiteralPath (Join-Path $SdkDir 'include\RED4ext\RED4ext.hpp'))) {
    throw "RED4ext.SDK not found at '$SdkDir'."
}

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw "vswhere.exe not found at '$vswhere'."
}
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw 'Visual Studio with the C++ x64 toolchain was not found.'
}
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    throw "vcvars64.bat not found at '$vcvars'."
}

$buildRoot = Join-Path $modRoot "build\$Configuration"
$binDir = Join-Path $buildRoot 'bin'
$objDir = Join-Path $buildRoot 'obj'
New-Item -ItemType Directory -Force -Path $binDir, $objDir | Out-Null

$nativeSource = Join-Path $modRoot 'src\native\LiveViewCore\LiveViewCore.cpp'
$nativeObj = Join-Path $objDir 'LiveViewCore.obj'
$nativeDll = Join-Path $binDir 'LiveViewCore.dll'
$nativeLib = Join-Path $binDir 'LiveViewCore.lib'
$sdkInclude = Join-Path $SdkDir 'include'
$sdkVendorInclude = Join-Path $SdkDir 'vendor\D3D12MemAlloc'
$optFlag = if ($Configuration -eq 'Release') { '/O2 /DNDEBUG' } else { '/Od /Zi /D_DEBUG' }

$batchPath = Join-Path $objDir ("build-{0}.cmd" -f [Guid]::NewGuid().ToString('N'))
$compileCmd = "cl /nologo /std:c++20 /EHsc $optFlag /MD /W4 /c /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I `"$sdkInclude`" /I `"$sdkVendorInclude`" `"$nativeSource`" /Fo:`"$nativeObj`""
$linkCmd = "link /nologo /DLL /OUT:`"$nativeDll`" /IMPLIB:`"$nativeLib`" `"$nativeObj`" user32.lib"
$lines = @('@echo off', "call `"$vcvars`" >nul", 'if errorlevel 1 exit /b %errorlevel%', "cd /d `"$repoRoot`"", $compileCmd, 'if errorlevel 1 exit /b %errorlevel%', $linkCmd)
[System.IO.File]::WriteAllLines($batchPath, $lines, [System.Text.Encoding]::ASCII)

try {
    & cmd.exe /d /c "`"$batchPath`""
    if ($LASTEXITCODE -ne 0) {
        throw "Native build failed with exit code $LASTEXITCODE."
    }
}
finally {
    Remove-Item -LiteralPath $batchPath -Force -ErrorAction SilentlyContinue
}

if (-not (Test-Path -LiteralPath $nativeDll)) {
    throw "Native plugin was not produced: $nativeDll"
}
Write-Host "[LiveView] Built $nativeDll"
