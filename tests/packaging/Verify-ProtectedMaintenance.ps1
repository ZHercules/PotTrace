# Run with unpacked packages and a disposable copy of real player binaries.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('mpv','PotPlayer')][string]$Backend,
    [Parameter(Mandatory)][string]$PlayerDirectory,
    [Parameter(Mandatory)][string]$Previous,
    [Parameter(Mandatory)][string]$Standard,
    [Parameter(Mandatory)][string]$Studio,
    [string]$Assets
)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$case=Join-Path $repo ('out\protected-install-'+[guid]::NewGuid().ToString('N'))
$player="$case\player"
$root="$case\Programs"
$mpv=$Backend -eq 'mpv'
$data=if($mpv){"$player\Data"}else{"$case\Data"}
$record=if($mpv){"$player\app\installation.json"}else{"$player\Extension\Playback\Statistics\pottrace-install.json"}
function Assert-Refused([scriptblock]$Operation){
    $before=(Get-FileHash -LiteralPath $record).Hash
    $reason=$null
    try{& $Operation | Out-Null}catch{$reason=$_.Exception.Message}
    if($reason -notmatch '数据目录的兼容性|data compatibility'){throw "Expected compatibility refusal, got '$reason'"}
    if((Get-FileHash -LiteralPath $record).Hash -ne $before){throw 'Refusal changed registration'}
    Assert-Data
}
function Assert-Data {
    if((Get-FileHash -LiteralPath "$data\vault\sentinel").Hash -ne $digest -or
       [IO.File]::ReadAllText("$data\privacy.enabled") -cne 'PTC1'){throw 'Data changed during maintenance'}
}
function Assert-Selection([bool]$Beauty){
    $state=Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json
    if('Core' -notin $state.Components -or ('Beauty' -in $state.Components) -ne $Beauty){throw 'Wrong component selection'}
    Assert-Data
}
function Install-Edition([string]$Bundle,[string]$Selection){
    if($mpv){
        & "$Bundle\Manage.ps1" -Action Apply -MpvDirectory $player -Components $Selection -AssetDirectory $Assets | Out-Null
    }else{
        & "$Bundle\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data -Components $Selection -AssetDirectory $Assets | Out-Null
    }
}
function Assert-Protection {
    if($mpv){$preview=& "$Standard\Manage.ps1" -MpvDirectory $player -Action Uninstall -Preview -DeleteData}
    else{$preview=& "$Standard\QuickSetup.ps1" -PotPlayerPath $player -Action Uninstall -Preview}
    if(!$preview.KeepData -or $preview.CanDelete -or ($mpv -and $preview.Allowed)){throw 'Unsafe cleanup preview'}
    $state=Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json
    if($state.Rollback -or $state.PreviousAppDigest -or (Test-Path -LiteralPath "$player\.pottrace-previous")){throw 'Rollback point remains'}
}
function Test-Repair([string]$Bundle,[string]$Selection){
    $plugin=if($mpv){"$player\portable_config\scripts\PotTrace.dll"}else{"$player\Extension\Playback\Statistics\PotTrace.Bridge.dll"}
    $expected=(Get-FileHash -LiteralPath $plugin).Hash
    [IO.File]::Delete($plugin)
    if($mpv){
        & "$Bundle\Manage.ps1" -Action Repair -MpvDirectory $player -AssetDirectory $Assets | Out-Null
    }else{
        Install-Edition $Bundle $Selection
    }
    if((Get-FileHash -LiteralPath $plugin).Hash -ne $expected){throw 'Repair did not restore the plugin'}
    Assert-Selection ($Selection -eq 'Beauty')
}
function Test-MpvProtectedUndo {
    $manager="$Standard\Manage.ps1"
    $library="$player\app\e_sqlcipher.dll"
    $expected=(Get-FileHash -LiteralPath $library).Hash
    [IO.File]::Delete($library)
    & $manager -MpvDirectory $player -Action Repair | Out-Null
    if((& $manager -MpvDirectory $player -Action Undo -Preview).Allowed){throw 'Unsafe undo offered'}
    $refused=$false
    try{& $manager -MpvDirectory $player -Action Undo | Out-Null}catch{$refused=$true}
    if(!$refused -or (Get-FileHash -LiteralPath $library).Hash -ne $expected){throw 'Storage repair lost'}
    Assert-Selection $false
}
function Remove-Edition([bool]$Delete){
    if($mpv){& "$Standard\Manage.ps1" -Action Uninstall -MpvDirectory $player -DeleteData:$Delete | Out-Null}
    else{& "$Standard\Uninstall.ps1" -PotPlayerPath $player -RemoveHistory:$Delete | Out-Null}
}
$priorLocal=$env:LOCALAPPDATA
try{
    $null=New-Item -ItemType Directory -Path $case
    $env:LOCALAPPDATA=$case
    if($mpv){
        $null=New-Item -ItemType Directory -Path "$case\source"
        Copy-Item -LiteralPath "$PlayerDirectory\mpv.exe" -Destination "$case\source"
        & "$Previous\Install.ps1" -MpvDirectory "$case\source" -Destination $player | Out-Null
    }else{
        $null=New-Item -ItemType Directory -Path $player,$data
        foreach($name in 'PotPlayerMini64.exe','PotPlayer64.dll'){
            Copy-Item -LiteralPath "$PlayerDirectory\$name" -Destination $player
        }
        Set-Content -LiteralPath "$player\PotPlayerMini64.ini" -Value '[Settings]','VideoRen2=15' -Encoding Unicode
        Install-Edition $Previous 'Core'
    }
    Install-Edition $Standard 'Core'
    # Simulate enabling protection after upgrading from a pre-PTC1 release.
    $null=New-Item -ItemType Directory -Path "$data\vault"
    [IO.File]::WriteAllBytes("$data\vault\sentinel",[guid]::NewGuid().ToByteArray())
    [IO.File]::WriteAllText("$data\privacy.enabled",'PTC1')
    $digest=(Get-FileHash -LiteralPath "$data\vault\sentinel").Hash
    Assert-Selection $false
    Assert-Protection
    Install-Edition $Studio 'Beauty'
    Assert-Selection $true
    Install-Edition $Standard 'Core'
    Assert-Selection $false
    Test-Repair $Standard 'Core'
    if($mpv){Test-MpvProtectedUndo}
    Install-Edition $Studio 'Beauty'
    Test-Repair $Studio 'Beauty'
    Assert-Protection
    Assert-Refused {Remove-Edition $true}
    Remove-Edition $false
    if(Test-Path -LiteralPath $record){throw 'Uninstall did not remove registration'}
    Assert-Data
    "Protected maintenance passed for $Backend ($Standard)"
}finally{
    $env:LOCALAPPDATA=$priorLocal
}
