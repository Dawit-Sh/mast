# Presses a button in a window of one process by the words on it, the way a screen reader
# does (UI Automation). For the browser's own bars and bubbles, which a page script can't reach.
#   powershell -File press-button.ps1 -ProcessId 1234 -Name "Bring my tabs back"
# Prints "pressed" or "not found".
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Name
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$auto = [System.Windows.Automation.AutomationElement]
$scope = [System.Windows.Automation.TreeScope]
$ofProcess = New-Object System.Windows.Automation.PropertyCondition($auto::ProcessIdProperty, $ProcessId)
$named = New-Object System.Windows.Automation.PropertyCondition($auto::NameProperty, $Name)
# The browser builds what a screen reader sees the first time it is asked, so try a few times.
for ($try = 0; $try -lt 8; $try++) {
    foreach ($window in $auto::RootElement.FindAll($scope::Children, $ofProcess)) {
        $button = $window.FindFirst($scope::Descendants, $named)
        if ($button) {
            $pattern = $null
            if ($button.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) {
                $pattern.Invoke()
                'pressed'
                exit 0
            }
        }
    }
    Start-Sleep -Milliseconds 1200
}
'not found'
exit 1
