# Use freshly assembled release packages and disposable player copies only.
param([Parameter(Mandatory)][string]$Directory,[Parameter(Mandatory)][string]$Previous,
      [Parameter(Mandatory)][string]$PlayerDirectory,[Parameter(Mandatory)][string]$Prefix,
      [string]$Edition='Full',[switch]$UpdateOnly,[string]$AssetDirectory,[switch]$FullInstaller,[string]$HistoryFixture)
$ErrorActionPreference='Stop'
$mpv=$Prefix -match '-x64-mpv-'
$repo=Split-Path (Split-Path $PSScriptRoot)
$root="$repo\out\jump-$([guid]::NewGuid().ToString('N'))"
$player="$root\private copy"
$source="$root\source"
[void][IO.Directory]::CreateDirectory($source)
$env:LOCALAPPDATA=$root
$env:TMP=$env:TEMP=$root
$setup=@{}
$oldManifest=[IO.File]::ReadAllText("$Previous\manifest.json")|ConvertFrom-Json
if($oldManifest.Product -eq 'Studio'){
 $setup.Components=@('Beauty')
 if($AssetDirectory){$setup.AssetDirectory=$AssetDirectory}
}
function Verify($actual,$why){if(!$actual){throw $why}}
if($mpv){
 [IO.File]::Copy("$PlayerDirectory\mpv.exe","$source\mpv.exe")
 & "$Previous\Install.ps1" -MpvDirectory $source -Destination $player @setup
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
 & "$Previous\Install.ps1" -PotPlayerPath $player -InstallRoot "$root\app" -DataRoot $data @setup
}
function Read-Registration {Get-Content -LiteralPath $record -Raw -Encoding UTF8|ConvertFrom-Json}
$start=Read-Registration
$update="$Directory\$Prefix-update\MaintenanceEntry.ps1"
$upgrade="$Directory\$Prefix-upgrade\MaintenanceEntry.ps1"
$target=([IO.File]::ReadAllText("$Directory\$Prefix-update\maintenance.json")|ConvertFrom-Json).Version
[IO.File]::WriteAllText("$data\personal.txt",'personal')
$proof=(Get-FileHash -LiteralPath $record).Hash
if($mpv -and $UpdateOnly -and $start.Product -eq 'Standard' -and $Edition -eq 'Lite'){
 $base=Join-Path $Directory "$Prefix-standard-lite"
 if([IO.File]::Exists("$base\Manage.ps1")){
  $change=& "$base\Manage.ps1" -MpvDirectory $player -Action Apply -Components Core -Preview
  Verify $change.Allowed "Preflight rejected a valid update: $($change.Blocker.Id)"
 }
}
if(!$mpv){
 $personal=Join-Path $start.ActiveDirectory 'personal.txt'
 [IO.File]::WriteAllText($personal,'keep')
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
 if($HistoryFixture){
  [IO.File]::Copy($HistoryFixture,$db)
 }else{
  python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.executescript(open(sys.argv[2],encoding='utf-8-sig').read()); c.close()" $db "$repo\src\PotTrace.Storage\Migrations\001_initial.sql"
  if($LASTEXITCODE){throw 'Cannot create history fixture'}
 }
 $oldHash=(Get-FileHash -LiteralPath $db).Hash
}
$empty="$root\empty"
[void][IO.Directory]::CreateDirectory($empty)
$offline=& $update -PlayerDirectory $player -Preview -AssetDirectory $empty
if($start.Version -in '0.3.3','0.3.4'){
 Verify ($offline.DownloadBytes -gt 0 -and $offline.Missing -match '^pottrace-sqlite-') 'Missing new SQLite dependencies not reported'
 try{& $update -PlayerDirectory $player -AssetDirectory $empty -Apply;throw 'Missing resource accepted'}catch{if($_.Exception.Message -notmatch '\[Offline\]'){throw}}
 if($offline.Missing.Count -eq 1){
  $bad="$empty\$($offline.Missing[0])"
  [IO.File]::WriteAllText($bad,'wrong digest')
  try{& $update -PlayerDirectory $player -AssetDirectory $empty -Apply -Download;throw 'Invalid digest accepted'}catch{if($_.Exception.Message -notmatch '\[Digest\]'){throw}}
 }
}
$plan=& $update -PlayerDirectory $player -Preview
Verify ($plan.DownloadBytes -eq 0 -and !$plan.Missing -and $plan.Version -eq $target) 'Update did not reuse dependencies'
Verify ($proof -eq (Get-FileHash -LiteralPath $record).Hash) 'Preview wrote registration'
if($FullInstaller){
 $package="$Directory\$Prefix-$($start.Product.ToLowerInvariant())-$($Edition.ToLowerInvariant())"
 if($mpv){& "$package\Manage.ps1" -Action Apply -MpvDirectory $player -AssetDirectory $AssetDirectory}
 else{& "$package\Install.ps1" -PotPlayerPath $player -InstallRoot "$root\app" -DataRoot $data -AssetDirectory $AssetDirectory}
}else{& $update -PlayerDirectory $player -Apply}
$after=Read-Registration
Verify ($after.Version -ceq $target -and $after.Edition -eq $Edition -and $after.Product -eq $start.Product -and
 ($after.Components -join ',') -ceq ($start.Components -join ',')) 'Update changed product, edition or components'
if(!$mpv){
 Verify (![IO.File]::Exists("$($start.ActiveDirectory)\PotTrace.exe")) 'Expired program files retained'
 Verify ([IO.File]::ReadAllText($personal) -eq 'keep') 'Unowned file removed'
}
try{ & $update -PlayerDirectory $player -Apply;throw 'reapplied'}catch{if($_.Exception.Message -notlike '*Only a newer*'){throw}}
function Verify-ForwardOnly {
 $active=Read-Registration
 $hash=(Get-FileHash -LiteralPath $record).Hash
 Verify (!$active.Rollback -and !$active.PreviousAppDigest -and !(Test-Path -LiteralPath "$player\.pottrace-previous")) 'Retained rollback point'
 foreach($arg in 'Apply','Preview'){
  $opts=@{Rollback=$true}
  $opts[$arg]=$true
  try{& $update -PlayerDirectory $player @opts;throw 'Rollback accepted'}catch [Management.Automation.ParameterBindingException]{}
 }
 Verify ($hash -eq (Get-FileHash -LiteralPath $record).Hash) 'Blocked command changed activation'
}
Verify-ForwardOnly
if($UpdateOnly){
 Verify ($oldHash -eq (Get-FileHash -LiteralPath $db).Hash) 'Rehearsal mutated history'
 Verify ([IO.File]::ReadAllText("$data\personal.txt") -eq 'personal') 'Data changed'
 if($mpv){Verify ([IO.File]::ReadAllText("$player\app\mpv.id") -ceq $id) 'mpv identity changed'}
 $remove=& $update -PlayerDirectory $player -Uninstall -Preview
 Verify ($remove.KeepData -and $remove.Version -eq $target) 'Unexpected removal preview'
 & $update -PlayerDirectory $player -Uninstall -Apply
 Verify (![IO.File]::Exists($record) -and (Get-FileHash -LiteralPath $db).Hash -eq $oldHash) 'Removal lost data'
 "PASS $Prefix $Edition jump, rejected damaged history, history rehearsal, forward only, safe uninstall"
 return
}
$extra=& $upgrade -PlayerDirectory $player -Preview
Verify ($extra.DownloadBytes -eq 0 -and !$extra.Missing -and ($extra.Components -join ',') -eq 'Core,Beauty') 'Wrong Upgrade selection'
& $upgrade -PlayerDirectory $player -Apply
$final=Read-Registration
Verify ($final.Product -eq 'Studio' -and $final.Edition -eq $Edition -and $final.Version -ceq $target) 'Wrong Upgrade result'
Verify ([IO.File]::Exists("$player\PotTraceFace.addon64")) 'Missing Studio payload'
Verify-ForwardOnly
Verify ([IO.File]::ReadAllText("$data\personal.txt") -eq 'personal') 'Data changed'
if($mpv){
 Verify ([IO.File]::ReadAllText("$player\app\mpv.id") -ceq $id) 'mpv identity changed'
 Verify ([IO.File]::ReadAllText("$player\portable_config\input.conf") -eq 'personal') 'Configuration changed'
}
"PASS $Prefix $Edition update, unchanged dependencies, same-version Studio upgrade, forward only"
