# Shared by sync.ps1 and build.ps1: paths, depot_tools and git settings, for this process only.
param([string]$Root = 'C:\src')
$ErrorActionPreference = 'Stop'

$M = Split-Path -Parent $PSScriptRoot   # browser/
$Repo = Split-Path -Parent $M           # the Mast repo
$C = Join-Path $Root 'chromium'
$S = Join-Path $C 'src'
$Out = Join-Path $S 'out\Mast'
$Version = (Get-Content "$M\chromium_version.txt" -Raw).Trim()

# Use the Visual Studio installed on this machine, not Google's internal toolchain package.
$env:DEPOT_TOOLS_WIN_TOOLCHAIN = '0'
$env:DEPOT_TOOLS_METRICS = '0'
$env:PATH = "$Root\depot_tools;$env:PATH"

# The git settings Chromium's checkout needs on Windows. Set through the environment so the
# machine's own git config stays as it is.
$gitConfig = [ordered]@{
    'core.autocrlf'     = 'false'
    'core.filemode'     = 'false'
    'core.longpaths'    = 'true'
    'core.fscache'      = 'true'
    'core.preloadindex' = 'true'
    # Give up on a connection that has stalled for ten minutes, so a retry can start. (Not
    # less: a server can take minutes to put a pack together before its first byte.)
    'http.lowSpeedLimit' = '1000'
    'http.lowSpeedTime'  = '600'
}
$i = 0
foreach ($key in $gitConfig.Keys) {
    Set-Item "env:GIT_CONFIG_KEY_$i" $key
    Set-Item "env:GIT_CONFIG_VALUE_$i" $gitConfig[$key]
    $i++
}
$env:GIT_CONFIG_COUNT = "$i"

function Say($text) { Write-Host "`n== $text" }

# Run a program and stop the script if it fails.
function Run {
    $exe, $rest = $args
    & $exe @rest
    if ($LASTEXITCODE -ne 0) { throw "$exe $rest failed ($LASTEXITCODE)" }
}

# Run a download step again when the line drops. Nothing here resumes a half-finished
# download, so each step is kept small enough to lose.
function Retry([int]$Times, [scriptblock]$Step) {
    for ($try = 1; ; $try++) {
        & $Step
        if ($LASTEXITCODE -eq 0) { return }
        if ($try -ge $Times) { throw "failed $Times times: $Step" }
        $wait = [Math]::Min(20 * $try, 120)
        Write-Host "  failed ($LASTEXITCODE): try $($try + 1) of $Times in $wait s"
        Start-Sleep -Seconds $wait
    }
}
