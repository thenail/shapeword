<#
.SYNOPSIS
    Installs Shapeword for the current user (no administrator rights needed) and registers it
    with Claude Desktop and Claude Code.
.DESCRIPTION
    Run it from the unpacked Shapeword ZIP:
        powershell -ExecutionPolicy Bypass -File install.ps1
    It copies Shapeword to %LOCALAPPDATA%\Programs\Shapeword (or -Destination) and runs
    "shapeword --setup", which adds Shapeword to Claude Desktop's settings (keeping a .bak copy of
    the old ones) and to Claude Code for all projects when the "claude" command is installed.
.PARAMETER Destination
    Folder to install into. Default: %LOCALAPPDATA%\Programs\Shapeword.
.PARAMETER Headless
    Register Shapeword to run without its viewer window.
.PARAMETER NoSetup
    Only copy the files; do not change any client settings.
.PARAMETER AddToPath
    Also add the folder to your user PATH, so "shapeword" works in any terminal.
.PARAMETER Uninstall
    Take Shapeword out of the clients' settings and delete the installed folder.
.EXAMPLE
    ./install.ps1
    ./install.ps1 -Headless -AddToPath
    ./install.ps1 -Uninstall
#>
param(
    [string]$Destination = (Join-Path $env:LOCALAPPDATA 'Programs\Shapeword'),
    [switch]$Headless,
    [switch]$NoSetup,
    [switch]$AddToPath,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $Destination 'shapeword.exe'

function Remove-FromUserPath([string]$folder) {
    $path = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (-not $path) { return }
    $kept = ($path -split ';') | Where-Object { $_ -and ($_.TrimEnd('\') -ne $folder.TrimEnd('\')) }
    [Environment]::SetEnvironmentVariable('Path', ($kept -join ';'), 'User')
}

if ($Uninstall) {
    if (Test-Path $exe) {
        & $exe --setup --remove
    }
    Remove-FromUserPath $Destination
    if (Test-Path $Destination) {
        # Only the files this installer puts there.
        foreach ($item in 'shapeword.exe', 'README.md', 'install.ps1', 'docs', 'examples') {
            $target = Join-Path $Destination $item
            if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        }
        if (-not (Get-ChildItem -LiteralPath $Destination -Force)) { Remove-Item -LiteralPath $Destination -Force }
    }
    Write-Host "Shapeword was uninstalled."
    exit 0
}

$source = $PSScriptRoot
if (-not (Test-Path (Join-Path $source 'shapeword.exe'))) {
    throw "shapeword.exe was not found next to install.ps1; run it from the unpacked Shapeword ZIP."
}

# A running Shapeword (started by an AI client) keeps its .exe locked.
$running = Get-Process -Name shapeword -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and ($_.Path -eq $exe) }
if ($running) {
    throw "Shapeword is running from $Destination. Quit Claude Desktop (from the tray icon) and Claude Code first."
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null
foreach ($item in 'shapeword.exe', 'README.md', 'install.ps1') {
    $from = Join-Path $source $item
    if (Test-Path $from) { Copy-Item -LiteralPath $from -Destination $Destination -Force }
}
foreach ($folder in 'docs', 'examples') {
    $from = Join-Path $source $folder
    if (Test-Path $from) { Copy-Item -LiteralPath $from -Destination $Destination -Recurse -Force }
}
Write-Host "Installed $(& $exe --version) in $Destination"

if ($AddToPath) {
    $path = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts = if ($path) { $path -split ';' } else { @() }
    if (-not ($parts | Where-Object { $_.TrimEnd('\') -eq $Destination.TrimEnd('\') })) {
        [Environment]::SetEnvironmentVariable('Path', (($parts + $Destination) | Where-Object { $_ }) -join ';', 'User')
        Write-Host "Added $Destination to your PATH (open a new terminal to use it)."
    }
}

if (-not $NoSetup) {
    $arguments = @('--setup')
    if ($Headless) { $arguments += '--headless' }
    & $exe @arguments
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
