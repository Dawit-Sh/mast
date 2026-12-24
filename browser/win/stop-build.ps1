# Stops a running build the way Ctrl+C (or Ctrl+Break) in its window would, so the build tool (siso) finishes
# cleanly and writes down what it has done. A killed build can lose that record and redo hours.
#   powershell -ExecutionPolicy Bypass -File browser\win\stop-build.ps1            # the siso that is running
#   powershell -ExecutionPolicy Bypass -File browser\win\stop-build.ps1 -ProcessId 1234
#   ... -List     only shows which processes share the build's console (they all get the
#                 Ctrl+C), and stops nothing
# Use it for a build started in the background (no window to press Ctrl+C in), for example
# to start again with another -Jobs. Then run build.ps1 again: it goes on where this stopped.
param([int]$ProcessId = 0, [int]$WaitSeconds = 180, [switch]$List)
$ErrorActionPreference = 'Stop'

if (-not $ProcessId) {
    $siso = @(Get-Process siso -ErrorAction SilentlyContinue)
    if ($siso.Count -eq 0) { Write-Output 'No siso is running.'; exit 0 }
    if ($siso.Count -gt 1) { throw "More than one siso is running ($($siso.Id -join ', ')): pass -ProcessId." }
    $ProcessId = $siso[0].Id
}
$target = Get-Process -Id $ProcessId

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class MastConsole {
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool FreeConsole();
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool AttachConsole(uint pid);
    public delegate bool Handler(uint ctrlEvent);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool SetConsoleCtrlHandler(Handler handler, bool add);
    // This process sits on the build's console while it sends, so it gets the event too:
    // swallow it here (Ctrl+Break can't be switched off any other way).
    static readonly Handler swallow = delegate(uint ctrlEvent) { return true; };
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool GenerateConsoleCtrlEvent(uint ctrlEvent, uint group);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern uint GetConsoleProcessList(uint[] list, uint count);
    // Every process on the target's console: Ctrl+C reaches all of them.
    public static uint[] Members(uint pid) {
        FreeConsole();
        if (!AttachConsole(pid)) return new uint[0];
        uint[] list = new uint[512];
        uint n = GetConsoleProcessList(list, 512);
        FreeConsole();
        uint[] found = new uint[Math.Min(n, 512u)];
        Array.Copy(list, found, found.Length);
        return found;
    }
    // Joins the target's console, sends Ctrl+C (0) or Ctrl+Break (1) to everything on it,
    // and leaves again.
    public static int Send(uint pid, uint ctrlEvent) {
        FreeConsole();
        if (!AttachConsole(pid)) return Marshal.GetLastWin32Error();
        SetConsoleCtrlHandler(swallow, true);
        bool sent = GenerateConsoleCtrlEvent(ctrlEvent, 0);
        int error = sent ? 0 : Marshal.GetLastWin32Error();
        System.Threading.Thread.Sleep(1500);
        FreeConsole();
        SetConsoleCtrlHandler(swallow, false);
        return error;
    }
}
'@
$members = [MastConsole]::Members([uint32]$ProcessId) | Where-Object { $_ -ne $PID } |
    ForEach-Object { $p = Get-Process -Id $_ -ErrorAction SilentlyContinue; if ($p) { "$($p.Name) ($_)" } else { "gone ($_)" } }
if ($List) {
    Write-Output "On the console of $($target.Name) ($ProcessId): $($members -join ', ')"
    exit 0
}
# Only a build's own tools may be on that console: anything else would be stopped too.
$known = 'siso|clang-cl|lld-link|ninja|python|python3|cmd|powershell|pwsh|bash|sh|conhost|OpenConsole|node|gn|vpython3|ping|PING'
$strangers = @($members | Where-Object { $_ -notmatch "^($known) \(" -and $_ -notmatch '^gone ' })
if ($strangers.Count) { throw "Not sending Ctrl+C: the console is shared with $($strangers -join ', ')." }
# Ctrl+C first. A build started in the background by another program often has Ctrl+C
# switched off (it was started as its own process group), so Ctrl+Break follows: that one
# can't be switched off, and siso takes both as the same request to stop.
foreach ($try in @(@(0, 'Ctrl+C', 10), @(1, 'Ctrl+Break', $WaitSeconds))) {
    $err = [MastConsole]::Send([uint32]$ProcessId, [uint32]$try[0])
    if ($err -ne 0) { throw "Could not send $($try[1]) to $($target.Name) ($ProcessId): Windows error $err. Nothing was stopped." }
    if ($target.WaitForExit($try[2] * 1000)) {
        Write-Output "$($target.Name) ($ProcessId) stopped cleanly on $($try[1])."
        exit 0
    }
}
Write-Output "$($target.Name) ($ProcessId) got Ctrl+C and Ctrl+Break and is still running after $WaitSeconds s. Not killed."
exit 1
