# Exercise the real shortcut file in a private folder, without registering a global hotkey.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$MpvDirectory,
    [Parameter(Mandatory)][string]$Video)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationTypes,UIAutomationClient
$repo=Split-Path (Split-Path $PSScriptRoot)
$folder=Join-Path $repo ('out\mpv-cold-'+[guid]::NewGuid().ToString('N'))
$target="$folder\copy"
& "$Package\Install.ps1" -MpvDirectory $MpvDirectory -Destination $target
. "$Package\MpvDiagnostics.ps1"
Set-SetupLanguage en-US
Set-MpvShortcut $target $true $folder
$path=Get-MpvLink $folder
$program="$target\app\PotTrace.exe"
$policy="$target\Data\capture-policy.json"
function Wait-ForCheck([scriptblock]$Condition,[string]$Reason){
    for($i=0;$i -lt 90;$i++){if(& $Condition){return};Start-Sleep -Milliseconds 100}
    throw $Reason
}
function Get-WindowControl([string]$Name){
    $condition=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty,$Name)
    $window.FindFirst([Windows.Automation.TreeScope]::Descendants,$condition)
}
function Get-HostProcess {
    Get-Process -Name PotTrace -ErrorAction SilentlyContinue|Where-Object {$_.Path -eq $program -and $_.MainWindowHandle -ne 0}
}
function Switch-Tracking([bool]$Paused){
    (Get-WindowControl 'PauseButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Wait-ForCheck { (Get-Content -LiteralPath $policy -Raw | ConvertFrom-Json).RecordingPaused -eq $Paused } 'Host policy not updated'
}
try{
    Start-Process -FilePath $path -WindowStyle Hidden -WorkingDirectory "$target\app"
    Wait-ForCheck {Get-HostProcess} 'Cold launch failed'
    $app=Get-HostProcess
    $window=[Windows.Automation.AutomationElement]::FromHandle($app.MainWindowHandle)
    Wait-ForCheck {Get-WindowControl 'PauseButton'} 'Missing pause button'
    Switch-Tracking $true
    $media=(Resolve-Path -LiteralPath $Video).Path
    $player=Start-Process -FilePath "$target\mpv.exe" -WorkingDirectory $target -WindowStyle Hidden -ArgumentList @('--vo=null','--ao=null','--pause','--no-osc','--',('"'+$media+'"')) -PassThru
    Start-Sleep -Milliseconds 1900
    $name=[IO.Path]::GetFileName($media)
    if($player.HasExited -or (Get-WindowControl 'CurrentText').Current.Name.Contains($name)){throw 'Media visible while disabled'}
    Switch-Tracking $false
    Wait-ForCheck {(Get-WindowControl 'CurrentText').Current.Name.Contains($name)} 'Paused media was not reacquired'
    Switch-Tracking $true
    Wait-ForCheck {!(Get-WindowControl 'CurrentText').Current.Name.Contains($name)} 'Stale current item'
    Switch-Tracking $false
    Wait-ForCheck {(Get-WindowControl 'CurrentText').Current.Name.Contains($name)} 'Resume failed'
    'PASS staged shortcut cold launch, pause before load, resume, pause, resume'
}finally{
    if($player -and !$player.HasExited){$player.Kill();$player.WaitForExit()}
    if($app -and !$app.HasExited){Start-Process -FilePath $program -ArgumentList '--exit' -WindowStyle Hidden -Wait;[void]$app.WaitForExit(5000)}
    Set-MpvShortcut $target $false $folder
}
