# Sets up and builds everything on Windows. Safe to run again; finished steps are skipped.
#   powershell -ExecutionPolicy Bypass -File build.ps1 [-Test] [-Run] [-NoInstall]
param([switch]$Test, [switch]$Run, [switch]$NoInstall)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
function Test-Msvc {
    (Test-Path $vswhere) -and
        (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
}

if (-not $NoInstall) {
    if (-not (Test-Msvc)) {
        Invoke-Checked winget @("install", "--exact", "--id", "Microsoft.VisualStudio.2022.BuildTools",
            "--accept-package-agreements", "--accept-source-agreements", "--override",
            "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended")
    }
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        Invoke-Checked winget @("install", "--exact", "--id", "Kitware.CMake",
            "--accept-package-agreements", "--accept-source-agreements")
        $env:Path += ";$env:ProgramFiles\CMake\bin"
    }
}

$slangc = "$PSScriptRoot\tools\slang\bin\slangc.exe"
if (-not (Test-Path $slangc)) { Invoke-Checked cmake @("-P", "cmake/get_slangc.cmake") }

# The default generator is the newest installed Visual Studio, so no developer prompt is needed.
Invoke-Checked cmake @("-S", ".", "-B", "build", "-DSLANGC_EXECUTABLE=$slangc")
Invoke-Checked cmake @("--build", "build", "--config", "Release", "--parallel")

if ($Test) { Invoke-Checked ctest @("--test-dir", "build", "-C", "Release", "--output-on-failure") }
if ($Run) { & .\build\Release\shady.exe }
elseif (-not $Test) { Write-Host "Done. Start it with .\build\Release\shady.exe" }
