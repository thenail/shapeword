<#
.SYNOPSIS
    Configures and builds Shapeword with MSVC and Ninja.
.EXAMPLE
    ./build.ps1                 # debug build
    ./build.ps1 -Test           # debug build, then run the tests
    ./build.ps1 release -Run    # release build, then start the viewer
    ./build.ps1 asan -Test      # AddressSanitizer build of the tests (no viewer)
    ./build.ps1 release -Package # release build, then the ZIP with shapeword.exe and install.ps1
#>
param(
    [ValidateSet('debug', 'release', 'asan')]
    [string]$Preset = 'debug',
    [switch]$Test,
    [switch]$Run,
    [switch]$Package
)

$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    # Pick up tools installed since this terminal was opened (e.g. CMake or Ninja via winget).
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue) -or -not (Get-Command ninja -ErrorAction SilentlyContinue)) {
        $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' +
                    [Environment]::GetEnvironmentVariable('Path', 'User')
    }

    # Enter the Visual Studio developer environment so cl.exe and the Windows SDK are available.
    if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
        $installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
        $env:Path = "$installer;$env:Path"  # Launch-VsDevShell calls vswhere by name
        $vswhere = "$installer\vswhere.exe"
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (-not $vs) { throw 'Visual Studio with the "Desktop development with C++" workload was not found.' }
        & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
    }

    cmake --preset $Preset
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    cmake --build --preset $Preset
    if ($LASTEXITCODE) { exit $LASTEXITCODE }

    if ($Test) {
        ctest --preset $Preset
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
    if ($Package) {
        # build/<preset>/package/Shapeword-<version>-windows-x64.zip
        cpack --config "build/$Preset/CPackConfig.cmake" -B "build/$Preset/package"
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
    if ($Run) {
        & "build/$Preset/app/shapeword.exe"
    }
}
finally {
    Pop-Location
}
