# Presses a button in a window of one process by the words on it, the way a screen reader
# does (UI Automation). For the browser's own bars, strips and bubbles, which a page script
# can't reach. The mouse is not used and no window comes to the front.
#   powershell -File press-button.ps1 -ProcessId 1234 -Name "Bring my tabs back"
#   powershell -File press-button.ps1 -ProcessId 1234 -Name Untile -Index 3
#   powershell -File press-button.ps1 -ProcessId 1234 -Name Untile -Count
# Prints "pressed" or "not found"; with -Count, how many buttons carry these words.
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Name,
    # Which of several buttons with these words, counted from 0 in the order they sit in the
    # window.
    [int]$Index = 0,
    # Press nothing: say how many there are.
    [switch]$Count,
    # The browser builds what a screen reader sees the first time it is asked, so look a few
    # times. One look is enough when none are expected.
    [int]$Tries = 8
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$auto = [System.Windows.Automation.AutomationElement]
$types = [System.Windows.Automation.ControlType]
$scope = [System.Windows.Automation.TreeScope]
$walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker
$ofProcess = New-Object System.Windows.Automation.PropertyCondition($auto::ProcessIdProperty, $ProcessId)

# Everything in the process's windows that carries the words and can be pressed, in the order
# it sits there. Not into the pages themselves: asking for those makes the browser build the
# screen reader's view of every page, which is slow and is not what is being tested.
function Find-Buttons {
    $found = New-Object System.Collections.ArrayList
    $queue = New-Object System.Collections.Queue
    foreach ($window in $auto::RootElement.FindAll($scope::Children, $ofProcess)) { $queue.Enqueue($window) }
    $looked = 0
    while ($queue.Count -gt 0 -and $looked -lt 8000) {
        $one = $queue.Dequeue()
        $looked++
        try {
            $type = $one.Current.ControlType
            if ($one.Current.Name -eq $Name) {
                $pattern = $null
                if ($one.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) {
                    [void]$found.Add($pattern)
                }
            }
            if ($type -eq $types::Document) { continue }
            $child = $walker.GetFirstChild($one)
            while ($child) {
                $queue.Enqueue($child)
                $child = $walker.GetNextSibling($child)
            }
        } catch { }
    }
    return ,$found
}

for ($try = 0; $try -lt $Tries; $try++) {
    $found = Find-Buttons
    if ($Count) {
        if ($found.Count -gt 0 -or $try -eq $Tries - 1) {
            $found.Count
            exit 0
        }
    } elseif ($Index -lt $found.Count) {
        $found[$Index].Invoke()
        'pressed'
        exit 0
    }
    Start-Sleep -Milliseconds 1200
}
'not found'
exit 1
