[CmdletBinding()]
param([string]$GameDir = 'E:\Games\Cyberpunk2077')
$ErrorActionPreference = 'Stop'
$modRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path
$scc = Join-Path $GameDir 'engine\tools\scc.exe'
$baseBlob = Join-Path $GameDir 'r6\cache\final.redscripts'
if (-not (Test-Path -LiteralPath $scc)) { throw "scc.exe not found at '$scc'." }
if (-not (Test-Path -LiteralPath $baseBlob)) { throw "Base redscript blob not found at '$baseBlob'." }

$tmp = [IO.Path]::GetFullPath((Join-Path $modRoot 'build\reds-check'))
$allowedPrefix = [IO.Path]::GetFullPath((Join-Path $modRoot 'build')) + [IO.Path]::DirectorySeparatorChar
if (-not $tmp.StartsWith($allowedPrefix, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to clean unexpected path: $tmp"
}
if (Test-Path -LiteralPath $tmp) {
    Remove-Item -LiteralPath $tmp -Recurse -Force
}
$fakeR6 = Join-Path $tmp 'r6'
$fakeScripts = Join-Path $fakeR6 'scripts'
$fakeCache = Join-Path $fakeR6 'cache'
$fakeModded = Join-Path $fakeCache 'modded'
New-Item -ItemType Directory -Force -Path $fakeScripts, $fakeModded, (Join-Path $fakeR6 'logs') | Out-Null
Copy-Item -LiteralPath $baseBlob -Destination (Join-Path $fakeCache 'final.redscripts') -Force
Get-ChildItem -LiteralPath (Join-Path $modRoot 'src\redscript') -Filter '*.reds' -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $fakeScripts $_.Name) -Force
}
$paths = @()
$pluginsRoot = Join-Path $GameDir 'red4ext\plugins'
Get-ChildItem -LiteralPath $pluginsRoot -Directory -ErrorAction SilentlyContinue | ForEach-Object {
    $scriptsDir = Join-Path $_.FullName 'Scripts'
    if (Test-Path -LiteralPath $scriptsDir) { $paths += $scriptsDir }
}
$pathsFile = Join-Path $tmp 'paths.txt'
[IO.File]::WriteAllLines($pathsFile, $paths)
$outputBlob = Join-Path $tmp 'final.redscripts.modded'
& $scc -compile $fakeScripts -customCacheDir $fakeModded -compilePathsFile $pathsFile -outputCacheFile $outputBlob
if ($LASTEXITCODE -ne 0) { throw "redscript compilation failed with exit code $LASTEXITCODE." }
if (-not (Test-Path -LiteralPath $outputBlob)) { throw "redscript did not produce expected output blob." }
Write-Host "[LiveView] redscript compile check passed ($((Get-Item -LiteralPath $outputBlob).Length) bytes)."
