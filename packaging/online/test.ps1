# Installs, updates, refuses a changed download and uninstalls, for real: only for a machine that is thrown away
# afterwards (GitHub's). It replaces the user's Shapeword and touches Claude's settings.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') { throw 'Only for GitHub Actions: this replaces the Shapeword installed here.' }
$text = Get-Content -Raw (Join-Path $PSScriptRoot 'install.ps1')
function Install([hashtable]$options = @{}) { & ([scriptblock]::Create($text)) @options }
function Assert($what, $holds) { if (-not $holds) { throw "FAILED: $what" }; Write-Host "ok: $what" }
$folder = Join-Path $env:LOCALAPPDATA 'Programs\Shapeword'
$exe = Join-Path $folder 'shapeword.exe'
$picture = Join-Path $env:USERPROFILE 'Shapeword\first-picture.png'
$settings = Join-Path $env:APPDATA 'Claude\claude_desktop_config.json'

# Another server is there already, and must stay.
$null = New-Item -ItemType Directory -Force (Split-Path $settings)
[IO.File]::WriteAllText($settings, '{"mcpServers": {"other": {"command": "other.exe"}}, "theme": "dark"}')

Install @{ DryRun = $true }
Assert 'a dry run changes nothing' (-not (Test-Path $folder))

$text | Invoke-Expression  # as the line people paste does
Assert 'the program runs' ((& $exe --version) -match '^shapeword \d')
Assert 'there is a first picture' ((Get-Item $picture).Length -gt 50kb)
$now = Get-Content -Raw $settings | ConvertFrom-Json
Assert 'it is in the settings of Claude Desktop' ($now.mcpServers.shapeword.command -eq $exe)
Assert 'the other server and settings stay' ($now.mcpServers.other.command -eq 'other.exe' -and $now.theme -eq 'dark')

Install @{ NoPicture = $true }
Assert 'installing again works' ((& $exe --version) -match '^shapeword \d')

# A download that is not what the release says.
$served = Join-Path $env:RUNNER_TEMP 'served'
$null = New-Item -ItemType Directory -Force $served
$name = 'Shapeword-9.9.9-windows-x64.zip'
'not the program' | Set-Content (Join-Path $served $name)
"$('0' * 64) *$name" | Set-Content (Join-Path $served 'SHA256SUMS.txt')
$server = Start-Process python -ArgumentList '-m', 'http.server', '8765', '--bind', '127.0.0.1', '--directory', $served -PassThru
try {
    Start-Sleep 3
    $env:SHAPEWORD_DOWNLOADS = 'http://127.0.0.1:8765'
    $before = (Get-FileHash $exe).Hash
    $said = ''
    try { Install } catch { $said = "$_" }
    Assert 'a changed download is refused' ($said -match 'does not match')
    Assert 'and what is installed stays' ((Get-FileHash $exe).Hash -eq $before)
}
finally {
    Remove-Item Env:SHAPEWORD_DOWNLOADS
    Stop-Process -Id $server.Id
}

Install @{ Uninstall = $true }
Assert 'uninstalling removes it' (-not (Test-Path $exe))
$now = Get-Content -Raw $settings | ConvertFrom-Json
Assert 'also from the settings, and only it' (-not $now.mcpServers.shapeword -and $now.mcpServers.other.command -eq 'other.exe')
Assert 'nothing is left in the temporary folder' (-not (Get-ChildItem ([IO.Path]::GetTempPath()) -Filter 'shapeword-*' -Directory))
