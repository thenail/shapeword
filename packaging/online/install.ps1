<#
.SYNOPSIS
    Downloads the newest Shapeword and installs it for the current user. No administrator rights needed.
.DESCRIPTION
    In PowerShell:
        irm https://shapeword.app/install.ps1 | iex
    It downloads the release's package from GitHub, compares it with the release's checksums, runs the install.ps1
    in it (which registers Shapeword with Claude Desktop and Claude Code) and makes a first picture.
    Run it again to update. With options:
        & ([scriptblock]::Create((irm https://shapeword.app/install.ps1))) -Uninstall
.PARAMETER DryRun
    Say what would be done, and change nothing.
.PARAMETER NoSetup
    Do not register Shapeword with Claude Desktop and Claude Code.
.PARAMETER NoPicture
    Do not make the first picture.
.PARAMETER Uninstall
    Take Shapeword out of the clients' settings and delete it.
#>
param([switch]$DryRun, [switch]$NoSetup, [switch]$NoPicture, [switch]$Uninstall)

# In a block of its own: with "| iex" everything else would stay behind in the user's session. No "exit" for the same
# reason: it would close their window.
& {
    param($DryRun, $NoSetup, $NoPicture, $Uninstall)
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'  # drawing the bar makes downloads many times slower in PowerShell 5
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    if ($env:OS -ne 'Windows_NT') { throw 'This script is for Windows. On Linux and macOS: curl -fsSL https://shapeword.app/install.sh | sh' }
    $folder = Join-Path $env:LOCALAPPDATA 'Programs\Shapeword'
    $exe = Join-Path $folder 'shapeword.exe'

    if ($Uninstall) {
        $script = Join-Path $folder 'install.ps1'
        if (-not (Test-Path $script)) { Write-Host "Shapeword is not installed in $folder."; return }
        if ($DryRun) { Write-Host "Would take Shapeword out of Claude's settings and delete it from $folder."; return }
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script -Uninstall
        if ($LASTEXITCODE) { throw 'Uninstalling did not work; see above.' }
        return
    }

    # The tests put another address here.
    $from = if ($env:SHAPEWORD_DOWNLOADS) { $env:SHAPEWORD_DOWNLOADS } else { 'https://github.com/thenail/shapeword/releases/latest/download' }
    $temp = Join-Path ([IO.Path]::GetTempPath()) "shapeword-$([guid]::NewGuid().ToString('N'))"
    $null = New-Item -ItemType Directory -Path $temp
    try {
        # The list of checksums also names the newest package.
        $sums = Join-Path $temp 'SHA256SUMS.txt'
        Invoke-WebRequest -UseBasicParsing -Uri "$from/SHA256SUMS.txt" -OutFile $sums
        $line = @(Get-Content $sums | Where-Object { $_ -match '^[0-9a-f]{64} [ *]Shapeword-[0-9.]+-windows-x64\.zip$' })
        if ($line.Count -ne 1) { throw 'The newest release has no package for Windows. See https://github.com/thenail/shapeword/releases' }
        $sum = $line[0].Substring(0, 64)
        $name = $line[0].Substring(66)
        $version = $name -replace '^Shapeword-|-windows-x64\.zip$', ''
        if ($DryRun) {
            Write-Host "Would download $from/$name, check it, and install Shapeword $version in $folder."
            if (-not $NoSetup) { Write-Host 'Would register it with Claude Desktop and Claude Code, keeping a copy of the settings.' }
            return
        }

        Write-Host "Downloading Shapeword $version ..."
        $zip = Join-Path $temp $name
        Invoke-WebRequest -UseBasicParsing -Uri "$from/$name" -OutFile $zip
        if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $sum) {
            throw "The download does not match the release's checksum, so nothing was installed. Try again; if it happens twice, please report it at https://github.com/thenail/shapeword/issues"
        }
        # Not Expand-Archive: it takes minutes in Windows PowerShell on a busy computer.
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $temp)
        $script = Get-ChildItem -LiteralPath $temp -Recurse -Filter install.ps1 | Select-Object -First 1
        $options = @()
        if ($NoSetup) { $options += '-NoSetup' }
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script.FullName @options
        if ($LASTEXITCODE) { throw 'Shapeword was not installed; see above.' }

        $picture = $null
        if (-not $NoPicture) {
            Write-Host 'Making a first picture ...'
            $scene = Join-Path $temp 'first.json'
            # Between the marks: packaging/online/first.json, put here by packaging/online/embed.py.
            [IO.File]::WriteAllText($scene, @'
#FIRST SCENE
{"description": "A first picture: a coffee cup on a table.",
 "steps": [
  {"tool": "apply_scene", "arguments": {
    "capture": false,
    "environment": {"sky": "studio", "view_transform": "agx", "ambient": 0.55, "exposure": 0.6},
    "objects": {
      "Table": {"make": {"shape": "box", "dimensions": [2.4, 2.4, 0.04], "bevel": 0.006}, "material": "walnut", "location": [0, 0.6, -0.02]},
      "Saucer": {"make": {"lathe": [[0, 0], [0.045, 0], [0.075, 0.012], [0.074, 0.016], [0.044, 0.005], [0, 0.005]], "segments": 96}, "material": "ceramic", "on": "Table", "location": [0, 0]},
      "Cup": {"make": {"lathe": [[0, 0], [0.024, 0], [0.036, 0.02], [0.041, 0.062], [0.038, 0.062], [0.033, 0.022], [0.022, 0.005], [0, 0.005]], "segments": 96}, "material": "ceramic", "on": "Saucer", "location": [0, 0]},
      "Handle": {"make": {"tube": [[0.037, 0, 0.05], [0.06, 0, 0.052], [0.064, 0, 0.032], [0.036, 0, 0.02]], "radius": 0.0042}, "material": "ceramic", "parent": "Cup"},
      "Coffee": {"make": {"shape": "cylinder", "radius": 0.0385, "depth": 0.002, "segments": 96}, "material": {"color": "#2a1408", "roughness": 0.08}, "parent": "Cup", "location": [0, 0, 0.052]},
      "Window light": {"light": {"type": "area", "power": 22, "size": 0.6, "color": "#fff1dc"}, "location": [-0.9, 0.35, 0.6], "look_at": "Cup"},
      "Camera": {"camera": {"lens": 60, "fstop": 4, "focus_on": "Cup"}, "location": [0.1, -0.52, 0.27], "look_at": "Cup"}
    }}},
  {"tool": "render_image", "arguments": {"path": "first-picture.png", "overwrite": true, "camera": "Camera", "width": 900, "height": 600, "samples": 64, "max_seconds": 30, "device": "auto"}}
 ]}
#END
'@.Replace('#FIRST SCENE', '').Replace('#END', ''))
            $out = Join-Path $env:USERPROFILE 'Shapeword'
            $picture = Join-Path $out 'first-picture.png'
            Remove-Item -LiteralPath $picture -ErrorAction SilentlyContinue
            # What it writes to its error output is no reason to stop here.
            $ErrorActionPreference = 'Continue'
            $said = & $exe --run $scene --out $out 2>&1 | Out-String
            $ErrorActionPreference = 'Stop'
            if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $picture)) {
                $picture = $null
                Write-Host "Shapeword is installed, but the first picture did not work:`n$said"
            }
        }

        Write-Host ''
        Write-Host "Shapeword $version is ready."
        if ($picture) { Write-Host "  First picture:  $picture" }
        if (-not $NoSetup) { Write-Host '  In Claude:      restart it, then ask for something: "Build a coffee cup on a table and render it."' }
        Write-Host '  Watch it build: open Shapeword from the Start menu.'
        Write-Host '  For an AI with a terminal, before that restart: write the tool calls in a file and run'
        Write-Host "                  & `"$exe`" --run scene.json --out pictures"
        Write-Host "                  The tools are in $folder\docs\TOOLS.md, example files in $folder\examples."
    }
    finally {
        Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
    }
} $DryRun $NoSetup $NoPicture $Uninstall
