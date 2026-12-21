# Only operate on new test copies under the repository's out directory.
param([Parameter(Mandatory)][string]$MpvDirectory,[Parameter(Mandatory)][string]$Standard,
      [Parameter(Mandatory)][string]$Studio,[string]$AssetDirectory,[string]$Previous)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$root=Join-Path $repo ('out\mpv-lifecycle-'+[guid]::NewGuid().ToString('N'))
$player="$root\private copy"
$origin=(Get-FileHash -LiteralPath "$MpvDirectory\mpv.exe").Hash
$source="$root\original"
[void][IO.Directory]::CreateDirectory($source)
[IO.File]::Copy("$MpvDirectory\mpv.exe","$source\mpv.exe")
function Check($x,$why){if(!$x){throw $why}}
function Reject([scriptblock]$fn){$errorText=$null;try{& $fn | Out-Null}catch{$errorText=$_.Exception.Message};Check $errorText 'Expected rejection'}
function Read-State {Get-Content -LiteralPath "$player\app\installation.json" -Raw -Encoding UTF8|ConvertFrom-Json}
function Verify-Data {
    Check ((Get-FileHash -LiteralPath $history).Hash -eq $historyHash) 'history changed'
    Check ([IO.File]::ReadAllText("$player\app\mpv.id") -ceq $id) 'pipe changed'
    Check ([IO.File]::ReadAllText("$player\portable_config\input.conf") -eq 'custom') 'input settings changed'
    Check ([IO.File]::ReadAllText("$player\portable_config\mpv.conf").Contains('volume=33')) 'custom option lost'
}
$opts=@{MpvDirectory=$player;AssetDirectory=$AssetDirectory;AcceptMetrics=$true}
$first=if($Previous){$Previous}else{$Standard}
& "$first\Install.ps1" -MpvDirectory $source -Destination $player
$id=[IO.File]::ReadAllText("$player\app\mpv.id")
$legacyData=![IO.File]::Exists("$player\Data\pottrace-owner.json")
$history="$player\Data\pottrace.db"
python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.executescript(open(sys.argv[2],encoding='utf-8-sig').read()); c.close()" $history "$repo\src\PotTrace.Storage\Migrations\001_initial.sql"
if($LASTEXITCODE){throw 'Cannot create legacy history fixture'}
$historyHash=(Get-FileHash -LiteralPath $history).Hash
[IO.File]::WriteAllText("$player\portable_config\mpv.conf","volume=33"+[Environment]::NewLine)
[IO.File]::WriteAllText("$player\portable_config\input.conf",'custom')
function Apply-Selection([string[]]$Items){
    & "$Studio\Manage.ps1" -Action Apply @opts -Components $Items -ConfigureEnvironment
    Verify-Data
    $state=Read-State
    Check (($state.Components -join ',') -ceq ($Items -join ',')) 'selection not applied'
    $report="$root\$([guid]::NewGuid().ToString('N')).json"
    & "$Studio\Manage.ps1" -Action Diagnose -MpvDirectory $player -ReportPath $report | Out-Null
    $check=Get-Content $report -Encoding UTF8 -Raw |ConvertFrom-Json
    Check ($check.CoreReady -and !$check.CanFix -and ($check.StudioReady -eq ($Items -contains 'Beauty'))) 'selected components failed diagnosis'
}
$custom="$player\portable_config\mpv.conf"
[IO.File]::AppendAllText($custom,"vo=gpu"+[Environment]::NewLine)
$customHash=(Get-FileHash $custom).Hash
& "$Studio\Manage.ps1" -Action Apply @opts -Components Core,Beauty
Check ((Get-FileHash $custom).Hash -eq $customHash) 'Upgrade overwrote user renderer'
$report="$root\pending.json"
& "$Studio\Manage.ps1" -Action Diagnose -MpvDirectory $player -ReportPath $report | Out-Null
$pending=Get-Content $report -Raw -Encoding UTF8 | ConvertFrom-Json
Check ($pending.CoreReady -and $pending.StudioInstallable -and !$pending.StudioReady) 'Renderer should defer only Studio use'
& "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player
[IO.File]::AppendAllText($custom,"no-load-scripts"+[Environment]::NewLine)
$original=(Get-FileHash $custom).Hash
& "$Studio\Manage.ps1" -Action Apply @opts -Components Core,Beauty -ConfigureEnvironment
Check ([IO.File]::ReadAllText($custom).Contains('load-scripts=yes')) 'Plugin loading not restored'
& "$Studio\Manage.ps1" -Action RestoreEnvironment -MpvDirectory $player
Check ((Get-FileHash $custom).Hash -eq $original) 'One-click restore lost user script loading preference'
& "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player
[IO.File]::WriteAllText($custom,"volume=33"+[Environment]::NewLine)
Reject {& "$Studio\Manage.ps1" -Action Apply @opts -Components Core,Body}
Reject {& "$Studio\Manage.ps1" -Action Apply -MpvDirectory $player -Components Core,Beauty,Face}
$extra="$player\app\user-note.txt"
[IO.File]::WriteAllText($extra,'keep')
Reject {& "$Studio\Manage.ps1" -Action Uninstall -MpvDirectory $player}
Check ([IO.File]::ReadAllText($extra) -eq 'keep') 'unmanaged data lost'
[IO.File]::Delete($extra)
Apply-Selection Core,Beauty
Check (!(Test-Path "$player\app\models") -and !(Test-Path "$player\app\PotTrace.FaceHost.exe")) 'unwanted AI installed'
if($Previous){
    $updated=(Read-State).Version
    $over="$player\.pottrace-previous\unexpected"
    [IO.File]::WriteAllText($over,'changed')
    Reject {& "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player}
    [IO.File]::Delete($over)
    Verify-Data
    $locked=[IO.File]::Open("$player\portable_config\scripts\PotTrace.dll",'Open','Read','Read')
    try{Reject {& "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player}}finally{$locked.Dispose()}
    Check ((Read-State).Version -eq $updated) 'failure lost active application'
    Verify-Data
    & "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player
    Check ((Read-State).Version -ne $updated) 'version rollback'
    Verify-Data
    Apply-Selection Core,Beauty
}
Apply-Selection Core,Beauty,Face,Body
Check ((Test-Path "$player\app\models\pose_landmarker_lite.task") -and !(Test-Path "$player\app\models\*.onnx")) 'wrong body selection'
Apply-Selection Core,Beauty,Face,Person
Check (!(Test-Path "$player\app\models\pose_landmarker_lite.task") -and (Test-Path "$player\app\models\*.onnx")) 'wrong identity selection'
& "$Standard\Manage.ps1" -Action Apply -MpvDirectory $player
Check ((Read-State).Product -eq 'Standard' -and !(Test-Path "$player\PotTraceFace.addon64")) 'Standard switch failed'
Verify-Data
& "$Studio\Manage.ps1" -Action Rollback -MpvDirectory $player
Check ((Read-State).Components -contains 'Person') 'previous selection lost'
Verify-Data
Reject { & "$Studio\Manage.ps1" -Action Uninstall -MpvDirectory $source }
$shortcut="$root\links"
[void][IO.Directory]::CreateDirectory($shortcut)
. "$Studio\MpvDiagnostics.ps1"
Set-MpvShortcut $player $true $shortcut
$link=Get-ChildItem -LiteralPath $shortcut -Filter '*.lnk'
$shell=New-Object -ComObject WScript.Shell
$info=$shell.CreateShortcut($link.FullName)
Check ($info.TargetPath -eq "$player\app\PotTrace.exe" -and !$info.Hotkey) 'Start menu shortcut without a hotkey'
Set-MpvShortcut $player $false $shortcut
Check (!(Test-Path -LiteralPath $link.FullName)) 'shortcut left behind'
& "$Studio\Manage.ps1" -Action Uninstall -MpvDirectory $player
Check ([IO.File]::ReadAllText($custom) -ceq ("volume=33"+[Environment]::NewLine)) 'Renderer not restored by uninstall'
Check (!(Test-Path "$player\Data\pottrace-environment.json")) 'Environment backup remains after uninstall'
Check (!(Test-Path "$player\app\PotTrace.exe") -and !(Test-Path "$player\portable_config\scripts\PotTrace.dll")) 'plugin not removed'
Check ((Get-FileHash -LiteralPath $history).Hash -eq $historyHash) 'uninstall lost history'
Check ([IO.File]::ReadAllText("$player\portable_config\input.conf") -eq 'custom') 'uninstall lost profile'
if($legacyData){
    $receipt=Get-Content -LiteralPath "$player\Data\pottrace-owner.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    Check ($receipt.ReconnectId -ceq $id -and !$receipt.Owner) 'legacy receipt should allow reconnect only'
}
& "$Standard\Manage.ps1" -Action Reconnect -MpvDirectory $player -Components Core
Verify-Data
Check ((Read-State).Product -eq 'Standard') 'retained data was not reconnected'
Check (!(Test-Path "$player\.pottrace-previous")) 'reconnect created a nonexistent previous installation'
if($legacyData){
    Reject {& "$Standard\Manage.ps1" -Action Uninstall -MpvDirectory $player -DeleteData}
    Verify-Data
}
& "$Standard\Manage.ps1" -Action Uninstall -MpvDirectory $player
$erase="$root\erase"
& "$Standard\Install.ps1" -MpvDirectory $source -Destination $erase
[void][IO.Directory]::CreateDirectory("$erase\Data\test")
[IO.File]::WriteAllText("$erase\Data\pottrace.db",'disposable')
[IO.File]::WriteAllText("$erase\Data\test\settings.json",'personal')
[IO.File]::WriteAllText("$erase\Data\pottrace.db.before-v2-0123456789abcdef0123456789abcdef",'personal')
& "$Standard\Manage.ps1" -Action Uninstall -MpvDirectory $erase -DeleteData
Check (!(Test-Path -LiteralPath "$erase\Data\pottrace.db") -and (Test-Path -LiteralPath "$erase\mpv.exe")) 'explicit removal failed'
Check ([IO.File]::ReadAllText("$erase\Data\test\settings.json") -eq 'personal') 'personal file deleted'
Check ([IO.File]::ReadAllText("$erase\Data\pottrace.db.before-v2-0123456789abcdef0123456789abcdef") -eq 'personal') 'unproven backup deleted'
Check ((Get-FileHash -LiteralPath "$MpvDirectory\mpv.exe").Hash -eq $origin) 'original player modified'
"PASS component dependencies, version rollback, profile, plain shortcut and uninstall"
