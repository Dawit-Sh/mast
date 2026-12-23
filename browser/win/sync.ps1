# Sync Chromium to the pinned version on a Windows machine: the local counterpart of
# remote/bootstrap.sh and step 1 of remote/build.sh. Safe to re-run.
#
#   powershell -ExecutionPolicy Bypass -File browser\win\sync.ps1 [-Root C:\src] [-NoHooks] [-Jobs 4]
#
# Needs git, and depot_tools cloned at <Root>\depot_tools. The checkout takes about 40 GB.
# -Jobs: how many dependencies download at once (gclient's own default is one per CPU
# thread); a low number when the PC is short of memory.
param([string]$Root = 'C:\src', [switch]$NoHooks, [int]$Jobs = 0)
. "$PSScriptRoot\env.ps1" -Root $Root

New-Item -ItemType Directory -Force $C | Out-Null
Set-Location $C

if (-not (Test-Path .gclient)) {
    Set-Content .gclient -Encoding ascii @'
solutions = [{
  "name": "src",
  "url": "https://chromium.googlesource.com/chromium/src.git",
  "managed": False,
  "custom_deps": {},
  "custom_vars": { "checkout_pgo_profiles": False },
}]
'@
}

if ((Test-Path .mast-version) -and ((Get-Content .mast-version -Raw).Trim() -eq $Version)) {
    Say "Chromium $Version is already synced"
    exit 0
}

Say "Syncing Chromium $Version (slow the first time)"
if (-not (Test-Path src\.git)) {
    Run git init -q src
    Run git -C src remote add origin https://chromium.googlesource.com/chromium/src.git
}
# Fetch only this tag, then sync by commit hash: gclient skips its own fetch when the commit
# is already there (a tag ref makes it fetch every branch with full history).
#
# One commit of chromium/src is a single pack of about 2 GB, and git can't resume a pack: a
# dropped connection throws all of it away. So the commit comes first without file contents
# (a partial clone), then the contents in batches, each retried on its own.
Run git -C src config remote.origin.promisor true
Run git -C src config remote.origin.partialclonefilter blob:none
Retry 8 { git -C src fetch --depth 1 --filter=blob:none origin "+refs/tags/${Version}:refs/tags/${Version}" }
$Rev = (git -C src rev-list -n 1 "refs/tags/$Version").Trim()

# Every file of this commit, minus what this clone already holds (so a second run only
# fetches what the first one didn't get).
$wanted = @(git -C src ls-tree -r --format='%(objecttype) %(objectname)' $Rev) -match '^blob ' -replace '^blob ', ''
$have = New-Object 'System.Collections.Generic.HashSet[string]' (, [string[]]@(
        git -C src cat-file --batch-all-objects --unordered --batch-check='%(objectname)'))
$seen = New-Object 'System.Collections.Generic.HashSet[string]'
$missing = New-Object 'System.Collections.Generic.List[string]'
foreach ($oid in $wanted) {
    if (-not $have.Contains($oid) -and $seen.Add($oid)) { $missing.Add($oid) }
}
$batchSize = 20000
$Mirror = 'https://github.com/chromium/chromium'
$list = Join-Path $C '.mast-blobs.txt'
for ($i = 0; $i -lt $missing.Count; $i += $batchSize) {
    $count = [Math]::Min($batchSize, $missing.Count - $i)
    Write-Host "  files $($i + 1) to $($i + $count) of $($missing.Count)"
    [IO.File]::WriteAllText($list, ($missing.GetRange($i, $count) -join "`n") + "`n")
    # The same request git makes by itself when a partial clone needs a file, sent to
    # Chromium's own mirror on GitHub: chromium.googlesource.com takes about a quarter of a
    # second per file asked for by id (5,000 files: over eight minutes before the first
    # byte), GitHub a few seconds for the lot. Same objects: git checks every hash.
    Retry 12 {
        cmd /c "git -C src -c fetch.negotiationAlgorithm=noop fetch $Mirror --no-tags --no-write-fetch-head --recurse-submodules=no --filter=blob:none --stdin < $list"
    }
}
Remove-Item $list -ErrorAction SilentlyContinue

Run git -C src checkout -qf --detach $Rev
# About 250 dependency repos, each its own download: run again until every one is in.
$jobArgs = @(); if ($Jobs -gt 0) { $jobArgs = @('--jobs', "$Jobs") }
Retry 8 { gclient sync --nohooks --no-history -D --force --reset @jobArgs --revision "src@$Rev" }

if ($NoHooks) {
    Say 'Synced without hooks. Run again without -NoHooks to fetch the toolchains.'
    exit 0
}

Say 'Hooks: toolchains (clang, rust, node)'
Retry 4 { gclient runhooks }
Set-Content .mast-version $Version -Encoding ascii
Say "Chromium $Version synced"
