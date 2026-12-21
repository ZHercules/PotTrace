# Use freshly assembled release packages and disposable player copies only.
param([Parameter(Mandatory)][string]$Directory,[Parameter(Mandatory)][string]$Previous,
      [Parameter(Mandatory)][string]$PlayerDirectory,[Parameter(Mandatory)][string]$Prefix,
      [string]$Edition='Full',[switch]$UpdateOnly)
$ErrorActionPreference='Stop'
$mpv=$Prefix -match '-x64-mpv-'
$repo=Split-Path (Split-Path $PSScriptRoot)
$root="$repo\out\jump-$([guid]::NewGuid().ToString('N'))"
$player="$root\private copy"
$source="$root\source"
[void][IO.Directory]::CreateDirectory($source)
$env:LOCALAPPDATA=$root
$env:TMP=$env:TEMP=$root
function Verify($actual,$why){if(!$actual){throw $why}}
if($mpv){
 [IO.File]::Copy("$PlayerDirectory\mpv.exe","$source\mpv.exe")
 & "$Previous\Install.ps1" -MpvDirectory $source -Destination $player
 $record="$player\app\installation.json"
 $data="$player\Data"
 $id=[IO.File]::ReadAllText("$player\app\mpv.id")
 [IO.File]::WriteAllText("$player\portable_config\input.conf",'personal')
}else{
 [void][IO.Directory]::CreateDirectory($player)
 foreach($key in 'PotPlayerMini64.exe','PotPlayer64.dll'){[IO.File]::Copy("$PlayerDirectory\$key","$player\$key")}
 [IO.File]::WriteAllText("$player\PotPlayerMini64.ini","[Settings]`r`nVideoRen2=15`r`n",[Text.Encoding]::Unicode)
 $record="$player\Extension\Playback\Statistics\pottrace-install.json"
 $data="$root\Data"
 & "$Previous\Install.ps1" -PotPlayerPath $player -InstallRoot "$root\app" -DataRoot $data
}
function Read-Registration {Get-Content -LiteralPath $record -Raw -Encoding UTF8|ConvertFrom-Json}
$start=Read-Registration
$update="$Directory\$Prefix-update\MaintenanceEntry.ps1"
$upgrade="$Directory\$Prefix-upgrade\MaintenanceEntry.ps1"
$target=([IO.File]::ReadAllText("$Directory\$Prefix-update\maintenance.json")|ConvertFrom-Json).Version
[IO.File]::WriteAllText("$data\personal.txt",'personal')
$proof=(Get-FileHash -LiteralPath $record).Hash
if($mpv -and $UpdateOnly){
 $base=Join-Path $Directory "$Prefix-standard-lite"
 if([IO.File]::Exists("$base\Manage.ps1")){
  $change=& "$base\Manage.ps1" -MpvDirectory $player -Action Apply -Components Core -Preview
  Verify $change.Allowed "Preflight rejected a valid update: $($change.Blocker.Id)"
 }
}
if($UpdateOnly){
 $db=Join-Path $data 'pottrace.db'
 if([IO.File]::Exists($db)){throw 'Expected fresh data directory'}
 [IO.File]::WriteAllText($db,'damaged history')
 $oldHash=(Get-FileHash -LiteralPath $db).Hash
 try{& $update -PlayerDirectory $player -Apply;throw 'Invalid history accepted'}catch{if($_.Exception.Message -notmatch '\[History\]'){throw}}
 Verify ($proof -eq (Get-FileHash -LiteralPath $record).Hash) 'Damaged history changed activation'
 Verify ($oldHash -eq (Get-FileHash -LiteralPath $db).Hash) 'Damaged database was modified'
 [IO.File]::Move($db,"$data\damaged.db")
 python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.executescript(open(sys.argv[2],encoding='utf-8-sig').read()); c.close()" $db "$repo\src\PotTrace.Storage\Migrations\001_initial.sql"
 if($LASTEXITCODE){throw 'Cannot create history fixture'}
 $oldHash=(Get-FileHash -LiteralPath $db).Hash
}
$plan=& $update -PlayerDirectory $player -Preview
Verify ($plan.DownloadBytes -eq 0 -and !$plan.Missing -and $plan.Version -eq $target) 'Update did not reuse dependencies'
Verify ($proof -eq (Get-FileHash -LiteralPath $record).Hash) 'Preview wrote registration'
& $update -PlayerDirectory $player -Apply
Verify ((Read-Registration).Version -ceq $target) 'Update failed'
try{ & $update -PlayerDirectory $player -Apply;throw 'reapplied'}catch{if($_.Exception.Message -notlike '*Only a newer*'){throw}}
function Invoke-TestRollback {
 $undo=& $update -PlayerDirectory $player -Rollback -Preview
 Verify ($undo.KeepData -and $undo.Version) 'Missing rollback preview'
 & $update -PlayerDirectory $player -Rollback -Apply
}
if(!$mpv){
 $priorFile="$($start.ActiveDirectory)\PotTrace.exe"
 $original=[IO.File]::ReadAllBytes($priorFile)
 try{
  [IO.File]::AppendAllText($priorFile,'corrupt')
  try{Invoke-TestRollback;throw 'Corrupt host rollback accepted'}catch{if($_.Exception.Message -notmatch '\[Rollback\] Previous host changed'){throw}}
  Verify ((Read-Registration).Version -ceq $target) 'Blocked rollback changed activation'
 }finally{[IO.File]::WriteAllBytes($priorFile,$original)}
}
Invoke-TestRollback
Verify ((Read-Registration).Version -ceq $start.Version) 'Wrong rollback version'
if($UpdateOnly){
 Verify ($oldHash -eq (Get-FileHash -LiteralPath $db).Hash) 'Rehearsal mutated history'
 Verify ([IO.File]::ReadAllText("$data\personal.txt") -eq 'personal') 'Data changed'
 if($mpv){Verify ([IO.File]::ReadAllText("$player\app\mpv.id") -ceq $id) 'mpv identity changed'}
 $remove=& $update -PlayerDirectory $player -Uninstall -Preview
 Verify ($remove.KeepData -and $remove.Version -eq $start.Version) 'Unexpected removal preview'
 & $update -PlayerDirectory $player -Uninstall -Apply
 Verify (![IO.File]::Exists($record) -and (Get-FileHash -LiteralPath $db).Hash -eq $oldHash) 'Removal lost data'
 "PASS $Prefix $Edition jump, rejected damaged history, V1 rehearsal, rollback, safe uninstall"
 return
}
& $update -PlayerDirectory $player -Apply
if(!$mpv){
 $personal=Join-Path $start.ActiveDirectory 'personal.txt'
 [IO.File]::WriteAllText($personal,'keep')
}
$extra=& $upgrade -PlayerDirectory $player -Preview
Verify ($extra.DownloadBytes -eq 0 -and !$extra.Missing -and ($extra.Components -join ',') -eq 'Core,Beauty') 'Wrong Upgrade selection'
& $upgrade -PlayerDirectory $player -Apply
$final=Read-Registration
if(!$mpv){
 Verify (![IO.File]::Exists("$($start.ActiveDirectory)\PotTrace.exe")) 'Expired program files retained'
 Verify ([IO.File]::ReadAllText($personal) -eq 'keep') 'Unowned file removed'
}
Verify ($final.Product -eq 'Studio' -and $final.Edition -eq $Edition -and $final.Version -ceq $target) 'Wrong Upgrade result'
Verify ([IO.File]::Exists("$player\PotTraceFace.addon64")) 'Missing Studio payload'
Invoke-TestRollback
if(!$mpv){Verify (!(Read-Registration).Rollback) 'Exposed outdated rollback point'}
Verify ((Read-Registration).Product -eq 'Standard' -and (Read-Registration).Version -ceq $target) 'Same version rollback failed'
Verify ([IO.File]::ReadAllText("$data\personal.txt") -eq 'personal') 'Data changed'
if($mpv){
 Verify ([IO.File]::ReadAllText("$player\app\mpv.id") -ceq $id) 'mpv identity changed'
 Verify ([IO.File]::ReadAllText("$player\portable_config\input.conf") -eq 'personal') 'Configuration changed'
}
"PASS $Prefix $Edition update, unchanged dependencies, upgrade, both rollbacks"
