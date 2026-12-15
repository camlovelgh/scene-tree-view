param(
    [Parameter(Mandatory)][string]$ObsPath,
    [Parameter(Mandatory)][string]$ObsSourceDir,
    [Parameter(Mandatory)][string]$QtPath
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$obsBin = Join-Path $ObsPath 'bin/64bit'
$fileVersion = (Get-Item -LiteralPath (Join-Path $obsBin 'obs.dll')).VersionInfo
if ($fileVersion.FileMajorPart -ne 33) {
    throw 'OBS 33 x64 is required.'
}
$obsVersion = '{0}.{1}.{2}' -f $fileVersion.FileMajorPart, $fileVersion.FileMinorPart, $fileVersion.FileBuildPart
$targetRoot = Join-Path $projectRoot ".local/scene-build/$obsVersion"
$imports = Join-Path $targetRoot 'imports'
New-Item -ItemType Directory -Path $imports -Force | Out-Null

$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$toolset = Get-ChildItem "$vsPath/VC/Tools/MSVC" -Directory | Sort-Object Name -Descending | Select-Object -First 1
$toolBin = Join-Path $toolset.FullName 'bin/Hostx64/x64'

foreach ($module in @('obs', 'obs-frontend-api')) {
    $exports = & "$toolBin/dumpbin.exe" /nologo /exports "$obsBin/$module.dll"
    if ($LASTEXITCODE -ne 0) { throw "Could not inspect $module.dll." }
    $symbols = @($exports | ForEach-Object {
        if ($_ -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(\S+)') { $Matches[1] }
    })
    if ($symbols.Count -lt 10) { throw "Could not read exports for $module.dll." }
    @("LIBRARY $module.dll", 'EXPORTS') + $symbols | Set-Content -LiteralPath "$imports/$module.def" -Encoding ascii
    & "$toolBin/lib.exe" /nologo "/def:$imports/$module.def" /machine:x64 "/out:$imports/$module.lib"
    if ($LASTEXITCODE -ne 0) { throw "Could not create import library for $module.dll." }
}

$buildDir = Join-Path $targetRoot 'build'
cmake -S "$projectRoot/cmake/obs33" -B $buildDir -G 'Visual Studio 17 2022' -A x64 `
    "-DOBS_SOURCE_DIR=$ObsSourceDir" "-DOBS_IMPORT_DIR=$imports" "-DCMAKE_PREFIX_PATH=$QtPath"
if ($LASTEXITCODE -ne 0) { throw "Configure failed for OBS $obsVersion." }
cmake --build $buildDir --config Release --parallel 2
if ($LASTEXITCODE -ne 0) { throw "Build failed for OBS $obsVersion." }
