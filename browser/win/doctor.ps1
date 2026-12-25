# Is this PC ready to build the browser? Checks what sync.ps1 and build.ps1 need and says,
# for everything that is missing, what to install or run. Changes nothing.
#
#   powershell -ExecutionPolicy Bypass -File browser\win\doctor.ps1 [-Root C:\src]
#
# Ends with exit code 0 when nothing is missing.
param([string]$Root = 'C:\src')
$ErrorActionPreference = 'Continue'

$M = Split-Path -Parent $PSScriptRoot
$Version = (Get-Content "$M\chromium_version.txt" -Raw).Trim()
$script:Missing = 0

function Ok($what, $detail) { Write-Host ("  ok       {0}{1}" -f $what, $(if ($detail) { "  ($detail)" } else { '' })) }
function Note($what, $detail) { Write-Host ("  note     {0}  ({1})" -f $what, $detail) }
function Miss($what, $todo) {
    $script:Missing++
    Write-Host ("  MISSING  {0}" -f $what)
    Write-Host ("           -> {0}" -f $todo)
}
function Tool($name) { $c = Get-Command $name -ErrorAction SilentlyContinue; if ($c) { $c.Source } else { $null } }

Write-Host "Checking this PC for a build of Chromium $Version under $Root`n"

# --- The PC
$os = Get-CimInstance Win32_OperatingSystem
if ([Environment]::Is64BitOperatingSystem -and [int]$os.BuildNumber -ge 19041) { Ok 'Windows 10 or 11, 64-bit' $os.Caption }
else { Miss 'Windows 10 or 11, 64-bit' 'Chromium does not build on this Windows.' }

$gb = [math]::Round($os.TotalVisibleMemorySize / 1MB)
if ($gb -ge 15) { Ok '16 GB of memory or more' "$gb GB" }
else { Miss '16 GB of memory or more' "This PC has $gb GB. The link step needs about 12 GB by itself." }

$drive = (Split-Path -Qualifier $Root)
$disk = Get-CimInstance Win32_LogicalDisk -Filter "DeviceID='$drive'"
$synced = Test-Path "$Root\chromium\src\out\Mast\chrome.exe"
if ($disk) {
    $free = [math]::Round($disk.FreeSpace / 1GB)
    $need = if ($synced) { 15 } else { 100 }
    if ($free -ge $need) { Ok "Free space on $drive" "$free GB free, $need GB wanted" }
    else { Miss "Free space on $drive" "$free GB free. A first build wants about 100 GB, a later one 15 GB." }
} else { Miss "Drive $drive" "No such drive. Pass another folder with -Root." }

# --- Tools
$git = Tool git
if ($git) { Ok 'Git for Windows' ((git --version) -replace 'git version ', '') }
else { Miss 'Git for Windows' 'Install it from https://git-scm.com/download/win (its diff writes the patches).' }

$python = Tool python
if ($python -and ((python --version 2>&1) -match 'Python 3')) { Ok 'Python 3' ((python --version 2>&1) -replace 'Python ', '') }
else { Miss 'Python 3' 'Install it from https://www.python.org/downloads/ and tick "Add to PATH".' }

if (Tool uv) { Ok 'uv' ((uv --version) -replace 'uv ', '') }
else { Miss 'uv' 'Install it: powershell -c "irm https://astral.sh/uv/install.ps1 | iex"  (the build runs its Python helpers through it).' }

$node = Tool node
if ($node -and ([int]((node --version) -replace '^v(\d+).*', '$1') -ge 22)) { Ok 'Node 22 or newer (for the tests)' (node --version) }
else { Miss 'Node 22 or newer (for the tests)' 'Install the LTS from https://nodejs.org/. The build itself does not need it.' }

# --- The compiler: the Visual Studio and Windows SDK this Chromium asks for
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json | Select-Object -First 1
}
if ($vs) {
    Ok 'Visual Studio with the C++ tools' "$($vs.displayName) $($vs.catalog.productDisplayVersion)"
    $atl = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.ATLMFC -property installationPath
    if ($atl) { Ok 'Its ATL and MFC component' }
    else { Miss 'The ATL and MFC component of Visual Studio' 'Visual Studio Installer > Modify > Individual components > "C++ ATL" and "C++ MFC" for the newest build tools.' }
} else {
    Miss 'Visual Studio with "Desktop development with C++"' 'Install Visual Studio Community (free) with that workload, plus the ATL and MFC components. The version Chromium wants is in build\vs_toolchain.py of the checkout.'
}

$sdkRoot = "${env:ProgramFiles(x86)}\Windows Kits\10"
$sdks = @()
if (Test-Path "$sdkRoot\Include") { $sdks = Get-ChildItem "$sdkRoot\Include" -Directory | Where-Object { $_.Name -match '^10\.' } | ForEach-Object { $_.Name } }
if ($sdks.Count) {
    Ok 'Windows SDK' ($sdks -join ', ')
    if (Test-Path "$sdkRoot\Debuggers\x64\dbghelp.dll") { Ok "The SDK's Debugging Tools" }
    else { Miss "The SDK's Debugging Tools" 'Settings > Apps > Windows Software Development Kit > Modify > Change > tick "Debugging Tools for Windows".' }
} else {
    Miss 'Windows SDK' 'Install it from https://developer.microsoft.com/windows/downloads/windows-sdk/ with every feature ticked.'
}
$wanted = $null
$toolchain = "$Root\chromium\src\build\vs_toolchain.py"
if (Test-Path $toolchain) {
    $line = Select-String -Path $toolchain -Pattern "^SDK_VERSION = '([^']+)'" | Select-Object -First 1
    if ($line) { $wanted = $line.Matches[0].Groups[1].Value }
}
if ($wanted) {
    if ($sdks | Where-Object { $_ -like "$wanted*" }) { Ok "The SDK version this Chromium asks for" $wanted }
    else { Miss "Windows SDK $wanted" "This Chromium asks for exactly $wanted (build\vs_toolchain.py); installed: $($sdks -join ', ')." }
} else { Note 'SDK version not compared' 'known once Chromium is downloaded; run this again after sync.ps1' }

# --- Chromium
if (Test-Path "$Root\depot_tools\gclient.bat") { Ok 'depot_tools' "$Root\depot_tools" }
else { Miss 'depot_tools' "git clone https://chromium.googlesource.com/chromium/tools/depot_tools.git $Root\depot_tools" }

$stamp = "$Root\chromium\.mast-version"
if ((Test-Path $stamp) -and ((Get-Content $stamp -Raw).Trim() -eq $Version)) { Ok "Chromium $Version is downloaded" }
elseif (Test-Path "$Root\chromium\src\.git") { Note "Chromium is there but not at $Version" 'build.ps1 brings it there' }
else { Note 'Chromium is not downloaded yet' 'build.ps1 does it: about 40 GB, hours on a home line, safe to stop and start again' }

if ($synced) { Ok 'A built browser' "$Root\chromium\src\out\Mast\chrome.exe" }
else { Note 'No built browser yet' 'a first build takes many hours on a laptop; later ones only compile what changed' }

# --- Things that only cost time
try {
    $long = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem' -Name LongPathsEnabled -ErrorAction Stop).LongPathsEnabled
    if ($long -eq 1) { Ok 'Long paths are on' } else { Note 'Long paths are off' 'fine under a short folder like C:\src; a deep folder can hit the 260 character limit' }
} catch { Note 'Long paths: could not read the setting' 'fine under a short folder like C:\src' }
Note 'Antivirus' "scanning every file the compiler writes can double the build time; excluding $Root is the owner's call"

Write-Host ''
if ($script:Missing) {
    Write-Host "$($script:Missing) thing(s) missing. Fix them and run this again."
    exit 1
}
Write-Host 'Ready. Build with:'
Write-Host "  powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Target mini_installer -Jobs 8"
exit 0
