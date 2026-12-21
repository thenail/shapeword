<#
.SYNOPSIS
    Configures and builds Shapeword with MSVC and Ninja.
.EXAMPLE
    ./build.ps1                 # debug build
    ./build.ps1 -Test           # debug build, then run the tests
    ./build.ps1 release -Run    # release build, then start the viewer
    ./build.ps1 asan -Test      # AddressSanitizer build of the tests (no viewer)
    ./build.ps1 release -Package # release build, then the ZIP with shapeword.exe and install.ps1
    ./build.ps1 -Store          # release build, then build/store/Shapeword-store-<version>.msix
                                # for the Microsoft Store (see packaging/store/README.md)
#>
param(
    [ValidateSet('debug', 'release', 'asan')]
    [string]$Preset = 'debug',
    [switch]$Test,
    [switch]$Run,
    [switch]$Package,
    [switch]$Store
)

$ErrorActionPreference = 'Stop'
if ($Store) { $Preset = 'release' }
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
    if ($Store) {
        # The ZIP's files (less install.ps1: the Store installs it), the package manifest and its
        # logos, packed as an MSIX. Unsigned: the Store signs what it publishes.
        $version = ((Get-Content CMakeLists.txt -Raw) -replace '(?s).*?project\(Shapeword\s+VERSION\s+(\d+\.\d+\.\d+).*', '$1') + '.0'
        if ($version -notmatch '^\d+\.\d+\.\d+\.0$') { throw 'could not read the version from CMakeLists.txt' }
        $outDir = Join-Path $PSScriptRoot 'build\store'
        $layout = Join-Path $outDir 'layout'
        if (Test-Path $layout) { Remove-Item $layout -Recurse -Force }
        cmake --install "build/$Preset" --component Shapeword --prefix $layout
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        Remove-Item (Join-Path $layout 'install.ps1')
        Copy-Item packaging\store\Images $layout -Recurse
        (Get-Content packaging\store\Package.appxmanifest -Raw).Replace('$Version$', $version) |
            Set-Content (Join-Path $layout 'AppxManifest.xml') -Encoding utf8 -NoNewline

        # makeappx and makepri from the newest Windows SDK.
        $bin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\makeappx.exe" -ErrorAction SilentlyContinue |
            Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1 -ExpandProperty DirectoryName
        if (-not $bin) { throw 'makeappx.exe was not found: install the Windows SDK.' }

        # resources.pri, so that Windows finds the logos' scale and target-size variants. One
        # package, not a bundle: the default config would split those into resource packages.
        $priConfig = Join-Path $outDir 'priconfig.xml'
        $output = & "$bin\makepri.exe" createconfig /cf $priConfig /dq en-US /pv 10.0.0 /o
        if ($LASTEXITCODE) { $output; exit $LASTEXITCODE }
        $config = [xml](Get-Content $priConfig -Raw)
        $packaging = $config.resources.SelectSingleNode('packaging')
        if ($packaging) { [void]$config.resources.RemoveChild($packaging) }
        $config.Save($priConfig)
        $output = & "$bin\makepri.exe" new /pr $layout /cf $priConfig /mn (Join-Path $layout 'AppxManifest.xml') /of (Join-Path $layout 'resources.pri') /o
        if ($LASTEXITCODE) { $output; exit $LASTEXITCODE }

        $msix = Join-Path $outDir "Shapeword-store-$version.msix"
        $output = & "$bin\makeappx.exe" pack /o /d $layout /p $msix
        if ($LASTEXITCODE) { $output; exit $LASTEXITCODE }
        Write-Host "Wrote $msix"
    }
    if ($Run) {
        & "build/$Preset/app/shapeword.exe"
    }
}
finally {
    Pop-Location
}
