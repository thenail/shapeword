<#
.SYNOPSIS
    Installs Shapeword for the current user (no administrator rights needed) and registers it
    with Claude Desktop and Claude Code.
.DESCRIPTION
    Run it from the unpacked Shapeword ZIP:
        powershell -ExecutionPolicy Bypass -File install.ps1
    It copies Shapeword to %LOCALAPPDATA%\Programs\Shapeword (or -Destination), adds Shapeword to
    the Start menu (open it to watch the AI build) and runs "shapeword --setup", which adds Shapeword
    to Claude Desktop's settings (keeping a .bak copy of the old ones) and to Claude Code for all
    projects when the "claude" command is installed.
.PARAMETER Destination
    Folder to install into. Default: %LOCALAPPDATA%\Programs\Shapeword.
.PARAMETER Window
    Register Shapeword to open its own window whenever the AI starts it. Without it, Shapeword starts
    without a window and you watch from the Start menu entry when you want to.
.PARAMETER Headless
    Accepted for older instructions; starting without a window is now the default.
.PARAMETER NoSetup
    Only copy the files; do not change any client settings.
.PARAMETER AddToPath
    Also add the folder to your user PATH, so "shapeword" works in any terminal.
.PARAMETER Uninstall
    Take Shapeword out of the clients' settings and delete the installed folder.
.EXAMPLE
    ./install.ps1
    ./install.ps1 -Window -AddToPath
    ./install.ps1 -Uninstall
#>
param(
    [string]$Destination = (Join-Path $env:LOCALAPPDATA 'Programs\Shapeword'),
    [switch]$Window,
    [switch]$Headless,
    [switch]$NoSetup,
    [switch]$AddToPath,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $Destination 'shapeword.exe'
$files = 'shapeword.exe', 'shapeword-viewer.exe', 'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'install.ps1'
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'Shapeword.lnk'

function Remove-FromUserPath([string]$folder) {
    $path = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (-not $path) { return }
    $kept = ($path -split ';') | Where-Object { $_ -and ($_.TrimEnd('\') -ne $folder.TrimEnd('\')) }
    [Environment]::SetEnvironmentVariable('Path', ($kept -join ';'), 'User')
}

# Ends the process that works off queued renders, if it runs from here; says whether it did.
function Stop-RenderQueue {
    $workers = @(Get-CimInstance Win32_Process -Filter "Name = 'shapeword.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.ExecutablePath -eq $exe -and $_.CommandLine -match '--render-queue' })
    foreach ($worker in $workers) {
        Stop-Process -Id $worker.ProcessId -Force -ErrorAction SilentlyContinue
        Wait-Process -Id $worker.ProcessId -Timeout 10 -ErrorAction SilentlyContinue
    }
    return $workers.Count -gt 0
}

if ($Uninstall) {
    $null = Stop-RenderQueue
    if (Test-Path $exe) {
        & $exe --setup --remove
    }
    Remove-FromUserPath $Destination
    if (Test-Path $Destination) {
        # Only the files this installer puts there.
        foreach ($item in $files + 'docs', 'examples') {
            $target = Join-Path $Destination $item
            if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        }
        if (-not (Get-ChildItem -LiteralPath $Destination -Force)) { Remove-Item -LiteralPath $Destination -Force }
    }
    if (Test-Path $shortcut) { Remove-Item -LiteralPath $shortcut -Force }
    Write-Host "Shapeword was uninstalled."
    $renders = Join-Path $env:LOCALAPPDATA 'Shapeword\renders'
    if (Test-Path $renders) { Write-Host "The queue of renders is still in $renders; delete it if you do not need it." }
    exit 0
}

$source = $PSScriptRoot
if (-not (Test-Path (Join-Path $source 'shapeword.exe'))) {
    throw "shapeword.exe was not found next to install.ps1; run it from the unpacked Shapeword ZIP."
}

# A running Shapeword (started by an AI client, or the watch window) keeps its .exe locked.
# One that only waits with queued renders is stopped: it keeps them on disk and goes on with them afterwards.
$waiting = Stop-RenderQueue
$running = Get-Process -Name shapeword -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and ($_.Path -eq $exe) }
if ($running) {
    throw "Shapeword is running from $Destination. Close the Shapeword window, and quit Claude Desktop (from the tray icon) and Claude Code first."
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null
foreach ($item in $files) {
    $from = Join-Path $source $item
    if (Test-Path $from) { Copy-Item -LiteralPath $from -Destination $Destination -Force }
}
foreach ($folder in 'docs', 'examples') {
    $from = Join-Path $source $folder
    if (Test-Path $from) { Copy-Item -LiteralPath $from -Destination $Destination -Recurse -Force }
}
Write-Host "Installed $(& $exe --version) in $Destination"
if ($waiting) { Start-Process -FilePath $exe -ArgumentList '--render-queue' -WindowStyle Hidden }

# The Start menu entry opens the window that shows what the AI is building.
$viewer = Join-Path $Destination 'shapeword-viewer.exe'
if (Test-Path $viewer) {
    $shell = New-Object -ComObject WScript.Shell
    $link = $shell.CreateShortcut($shortcut)
    $link.TargetPath = $viewer
    $link.WorkingDirectory = $Destination
    $link.Description = 'Watch the AI build in Shapeword'
    $link.Save()
    Write-Host "Added Shapeword to the Start menu: open it to watch the AI build."
}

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
    if ($Window) { $arguments += '--window' }
    & $exe @arguments
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
