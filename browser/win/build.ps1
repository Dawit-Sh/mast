# Build Mast on a Windows machine: the local counterpart of remote/build.sh, stage by stage.
# Each stage only reruns when its inputs change.
#
#   powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 [-Root C:\src]
#       [-Target chrome,mini_installer] [-NoBuild]
#
# Needs what sync.ps1 needs, plus Visual Studio and the Windows SDK in the versions this
# Chromium asks for (docs/WINDOWS.md), uv, and Git for Windows (its diff writes the patches).
# Free and local: nothing here rents a server.
param(
    [string]$Root = 'C:\src',
    [string[]]$Target = @('chrome'),
    # Stop after `gn gen`: checks the patches and the configuration without compiling.
    [switch]$NoBuild,
    # How many compiles run at once (0: autoninja decides from the CPU).
    [int]$Jobs = 0,
    # The release kind of build: the whole program optimised as one piece (ThinLTO), guided
    # by Chromium's own record of which code runs hot (PGO). It goes in its own folder,
    # out\Official, so the everyday build in out\Mast stays as it is. Takes hours where the
    # everyday build takes minutes, and its last link wants most of a 32 GB machine.
    [switch]$Official
)
. "$PSScriptRoot\env.ps1" -Root $Root
if ($Official) { $Out = Join-Path $S 'out\Official' }

# The builder's Python scripts, run as on Linux (py.py says why).
function Py { Run uv run --no-project --quiet python -X utf8 "$PSScriptRoot\py.py" @args }

function Sha256([string[]]$Files) {
    $all = New-Object IO.MemoryStream
    foreach ($file in $Files) {
        $bytes = [IO.File]::ReadAllBytes($file)
        $all.Write($bytes, 0, $bytes.Length)
    }
    $all.Position = 0
    (Get-FileHash -InputStream $all -Algorithm SHA256).Hash
}

function Stamp($name) {
    $path = Join-Path $C $name
    if (Test-Path $path) { (Get-Content $path -Raw).Trim() } else { '' }
}

# 1. Chromium at the pinned version
& "$PSScriptRoot\sync.ps1" -Root $Root -Jobs $Jobs
if ($LASTEXITCODE -ne 0) { throw 'sync failed' }
Set-Location $C

# 2. The base Mast's patches are written against: pristine Chromium at the tag (base.txt).
# remote/build.sh also builds on ungoogled-chromium; Mast stopped shipping that base at 0.1.0.
if ((Get-Content "$M\base.txt" -Raw).Trim() -ne 'chromium') {
    throw 'win/build.ps1 builds on the pristine-Chromium base only (base.txt)'
}
$Rev = (git -C $S rev-list -n 1 "refs/tags/$Version").Trim()
if ((git -C $S rev-parse HEAD).Trim() -ne $Rev) {
    Run git -C $S checkout -qf --detach $Rev
    Remove-Item (Join-Path $C '.mast-patches') -ErrorAction SilentlyContinue
}
$exclude = Join-Path $S '.git\info\exclude'
if (-not (Test-Path $exclude) -or -not (Select-String -Path $exclude -Pattern '^/mast$' -Quiet)) {
    Add-Content $exclude "/mast`n" -NoNewline -Encoding ascii
}

# 3. Mast's hook patches, regenerated from make-patches.py against the base (it reads git
# HEAD, not the working tree) and copied into patches/. Re-applied from a clean base only
# when they change.
Say 'Mast patches'
$pw = Join-Path $C 'pw'
$env:MAST_SRC = $S
$env:MAST_PATCH_WORK = $pw
$path = $env:PATH
$env:PATH = "$path;$env:ProgramFiles\Git\usr\bin"   # diff
try { Py "$M\remote\make-patches.py" } finally { $env:PATH = $path }
Remove-Item "$M\patches\mast-*.patch"
Copy-Item "$pw\*.patch" "$M\patches\"
$patches = @(Get-Content "$M\patches\series" |
        ForEach-Object { ($_ -replace '#.*', '').Trim() } |
        Where-Object { $_ -and (Test-Path "$M\patches\$_") })
$sum = Sha256 (@("$M\patches\series") + ($patches | ForEach-Object { "$M\patches\$_" }))
$mtimes = Join-Path $C 'mast-mtimes.json'
if ((Stamp '.mast-patches') -ne $sum) {
    Say "Applying $($patches.Count) Mast patch(es)"
    Py "$M\remote\keep-mtimes.py" save $S $mtimes
    Run git -C $S reset --hard -q
    foreach ($patch in $patches) {
        Write-Host "  $patch"
        Run git -C $S apply -p1 "$M\patches\$patch"
    }
    Set-Content (Join-Path $C '.mast-patches') $sum -Encoding ascii
}

# 4. Mast's own code (robocopy keeps timestamps, so unchanged files don't rebuild), and
# whole-file overrides of upstream files (branding, icons), copied only when they differ.
& robocopy "$M\src\mast" "$S\mast" /MIR /NJH /NJS /NFL /NDL /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE)" }
$overrides = "$M\src\overrides"
if (Test-Path $overrides) {
    foreach ($file in Get-ChildItem $overrides -Recurse -File) {
        $to = Join-Path $S $file.FullName.Substring($overrides.Length + 1)
        if (-not (Test-Path $to) -or (Get-FileHash $file.FullName).Hash -ne (Get-FileHash $to).Hash) {
            New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
            Copy-Item $file.FullName $to -Force
        }
    }
}
# Mast's HTML pages and the blocklist -> C++ strings, in the generated-sources folder so the
# mirror of src/mast above never deletes them.
Py "$M\remote\embed-pages.py" "$S\mast\browser\resources" "$Out\gen\mast\browser\resources" `
    "$Repo\blocklist\blocklist.json" "$S\mast\browser\resources\youtube_music.js"
# Product name in every UI string file (only rewrites files that change).
Py "$M\remote\substitute-names.py" $S
# Files that came back byte-identical keep their old timestamps (no needless recompiles).
Py "$M\remote\keep-mtimes.py" restore $S $mtimes

# 5. Configure: privacy.json's flags, then Mast's, then this platform's (later files win).
New-Item -ItemType Directory -Force $Out | Out-Null
$baseArgs = Join-Path $C 'mast-base-args.gn'
Py "$M\remote\privacy-args.py" "$M\privacy.json" $baseArgs
$argFiles = @($baseArgs, "$M\remote\args.gn", "$PSScriptRoot\args.gn")
if ($Official) {
    # The profile this Chromium version was tuned with (named in chrome\build\win64.pgo.txt),
    # from Chromium's own storage, by Chromium's own script. sync.ps1 leaves it out
    # (checkout_pgo_profiles) because only this kind of build reads it.
    Say 'Profile data for the official build'
    Retry 4 {
        python3 "$S\tools\update_pgo_profiles.py" --target=win64 update `
            --gs-url-base=chromium-optimization-profiles/pgo_profiles
    }
    # And V8's profile of its own built-in functions, by V8's script (the same hook in DEPS).
    Retry 4 {
        python3 "$S\v8\tools\builtins-pgo\download_profiles.py" download `
            --depot-tools "$S\third_party\depot_tools" --check-v8-revision --quiet
    }
    $argFiles += "$PSScriptRoot\official.gn"
}
Py "$M\remote\merge-args.py" "$Out\args.gn" @argFiles
Set-Location $S
Say 'gn gen'
Run gn gen $Out
if ($NoBuild) {
    Say 'Configured. Not building (-NoBuild).'
    exit 0
}

# 6. What the browser reads from beside itself at runtime. Before the build, because the
# installer (mini_installer) packs these folders too.
# The adult and gambling feeds (mast_feeds.cc).
Say 'Feeds'
Py "$M\remote\build-feeds.py" "$Repo\blocklist" "$Out\mast-feeds" (Join-Path $C 'mast-feeds-cache')
# Customize's built-in pictures (wallpapers/CREDITS.md) and Inter, Mast's font, with its
# licence (SIL OFL 1.1).
foreach ($copy in @(@('mast-wallpapers', "$M\wallpapers\*.jpg"), @('mast-fonts', "$M\fonts\*"))) {
    $to = Join-Path $Out $copy[0]
    Remove-Item $to -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $to | Out-Null
    Copy-Item $copy[1] $to
}
# The extensions that ship inside the browser (extensions/README.md): each release zip is
# checked against its SHA-256 and unpacked.
Say 'Bundled extensions'
Py "$M\remote\build-extensions.py" "$M\extensions" "$Out\mast-extensions"
$jobArgs = @(); if ($Jobs -gt 0) { $jobArgs = @('-j', "$Jobs") }

# Preflight: compile Mast's own sources first, so a mistake there fails in minutes rather
# than after the whole browser has built. (Some compile inside upstream targets, e.g. the
# toolbar button, so match by file name.)
$own = @(& ninja -C $Out -t targets all 2>$null |
        ForEach-Object { if ($_ -match '^(obj/[^:]*mast_[a-z_]+\.obj):') { $Matches[1] } } |
        Sort-Object -Unique)
if ($own.Count) {
    Say "Preflight: $($own.Count) Mast object(s)"
    Run autoninja -C $Out -k 0 @jobArgs @own
}
Say "Building $($Target -join ', ') (started $(Get-Date -Format 'MMM d, h:mm tt'))"
# -k 0: keep going past failures so one pass reports every error.
Run autoninja -C $Out -k 0 @jobArgs @Target

Say "Done ($(Get-Date -Format 'MMM d, h:mm tt')): $Out\chrome.exe"
