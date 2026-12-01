# Compiles and runs BackendStartState.test.cpp with the MSVC that UE 5.8 uses.
# No engine, no editor: the state machine is plain C++ so it can be driven
# headlessly here. Lives outside Source/ on purpose -- UnrealBuildTool compiles
# every .cpp under a module, and this file has a main().
# Usage:  pwsh -NoProfile -File Tests\TestPlatform\run_backend_start_state_test.ps1
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$source = Join-Path $here 'BackendStartState.test.cpp'
# Source/TestPlatform relative to Unreal/CarlaUnreal/Tests/TestPlatform
$publicDir = Join-Path $here '..\..\Source\TestPlatform\Public'
$outDir = Join-Path $env:TEMP 'TestPlatformBackendStartTest'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$exe = Join-Path $outDir 'BackendStartState.test.exe'

$vcvars = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

$cmd = '"{0}" >nul && cl /nologo /TP /std:c++17 /EHsc /W4 /I "{1}" "{2}" /Fe:"{3}" /Fo:"{4}\\"' -f `
    $vcvars, (Resolve-Path $publicDir), $source, $exe, $outDir
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "compile failed ($LASTEXITCODE)" }

& $exe
exit $LASTEXITCODE
