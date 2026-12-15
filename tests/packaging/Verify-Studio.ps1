# Real x64 binaries, disposable directories. No playback, no shared registry keys or shortcuts.
param([Parameter(Mandatory)][string]$Standard,[Parameter(Mandatory)][string]$Studio,
      [Parameter(Mandatory)][string]$PlayerDirectory,[string]$Assets)
$ErrorActionPreference='Stop'
function Assert-Result($ok,$reason){if(!$ok){throw $reason}}
function Assert-Rejected([scriptblock]$operation,[string]$pattern){
 $errorText=$null
 try{& $operation}catch{$errorText=$_.Exception.Message}
 if(!$errorText -or $errorText -notmatch $pattern){throw "Expected refusal ($pattern), got $errorText"}
}
$repo=Split-Path (Split-Path $PSScriptRoot)
$case=Join-Path $repo ('out\studio-'+[guid]::NewGuid().ToString('N'))
$player=Join-Path $case 'test player'
$root=Join-Path $case 'Programs'
$data=Join-Path $case 'Data'
$plugin=Join-Path $player 'Extension\Playback\Statistics'
$record="$plugin\pottrace-install.json"
function Read-State {Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json}
function Install-Components([string]$choice){
 & "$Studio\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data -Components $choice -AssetDirectory $Assets
}
$null=New-Item -Path $player,$data -ItemType Directory
foreach($file in 'PotPlayerMini64.exe','PotPlayer64.dll'){Copy-Item -LiteralPath "$PlayerDirectory\$file" -Destination $player}
$ini="$player\PotPlayerMini64.ini"
Set-Content $ini '[Settings]' -Encoding Unicode
$before=(Get-FileHash $ini).Hash
Set-Content "$data\pottrace.db" 'original'
Set-Content "$data\settings.json" 'original'
Set-Content "$player\ReShade.ini" 'user-owned'
& "$Standard\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data
$stats=(Get-FileHash "$plugin\PlaybackStatistics - PotTrace.as").Hash
Add-Content $ini 'VideoRen2=15' -Encoding Unicode
Assert-Rejected {Install-Components 'Body'} 'EVR'
[IO.File]::WriteAllText($ini,([IO.File]::ReadAllText($ini) -replace 'VideoRen2=15\r?\n',''),[Text.Encoding]::Unicode)
Assert-Rejected {Install-Components 'Body'} 'ReShade'
Assert-Result ((Get-Content "$player\ReShade.ini") -eq 'user-owned') 'Changed foreign config'
[IO.File]::Delete("$player\ReShade.ini")
Install-Components 'Beauty'
$basic=Read-State
Assert-Result ($basic.Product -eq 'Studio' -and ($basic.Components -join ',') -eq 'Core,Beauty') 'Wrong basic selection'
Assert-Result (!(Test-Path "$($basic.ActiveDirectory)\models")) 'Basic installed AI'
Assert-Result (Test-Path "$player\PotTraceFace.addon64") 'Missing addon'
Assert-Result (Test-Path "$plugin\ReShade64.dll") 'Missing rendering library'
$prior=(Get-FileHash $record).Hash
if($Assets -and $basic.Edition -eq 'Lite'){
 $cache=$Assets
 $Assets=Join-Path $case 'wrong'
 [void][IO.Directory]::CreateDirectory($Assets)
 Set-Content "$Assets\ReShade64.dll" 'wrong version'
 Assert-Rejected {Install-Components 'Face'} 'ReShade64'
 $Assets=$cache
 Assert-Result ((Get-FileHash $record).Hash -eq $prior) 'Invalid asset changed activation'
}
$locked=[IO.File]::Open("$plugin\ReShade64.dll",'Open','Read','None')
try{
 Assert-Rejected {& "$Studio\Uninstall.ps1" -PotPlayerPath $player} 'ReShade64|访问|access|another process|另一个进程'
 Assert-Result ((Get-FileHash $record).Hash -eq $prior -and (Test-Path "$player\PotTraceFace.addon64")) 'Locked file left partial uninstall'
}finally{$locked.Dispose()}
$registration=Get-Item $record
$registration.IsReadOnly=$true
try{Assert-Rejected {Install-Components 'Core'} 'pottrace-install'}finally{$registration.IsReadOnly=$false}
Assert-Result ((Get-FileHash $record).Hash -eq $prior -and (Test-Path "$player\PotTraceFace.addon64")) 'Failed change not rolled back'
Install-Components 'Body,Person'
$state=Read-State
Assert-Result (($state.Components -join ',') -eq 'Core,Beauty,Face,Body,Person') 'Dependencies not resolved'
foreach($file in 'pose_landmarker_lite.task','face_landmarker.task','face_recognition_sface_2021dec.onnx','libmediapipe.dll'){
 Assert-Result (Test-Path "$($state.ActiveDirectory)\models\$file") "Missing $file"
}
Add-Content "$player\PotTraceFace.addon64" 'modified'
Assert-Rejected {& "$Studio\Uninstall.ps1" -PotPlayerPath $player} 'PotTraceFace'
Assert-Result (Test-Path "$plugin\PotTrace.Collector.ax") 'Partial uninstall'
Copy-Item -LiteralPath "$Studio\studio\PotTraceFace.addon64" -Destination $player -Force
& "$Studio\Rollback.ps1" -PotPlayerPath $player
Assert-Result ((Read-State).ActiveDirectory -eq $basic.ActiveDirectory) 'Rollback missed previous version'
Install-Components 'Body'
Assert-Result (!(Test-Path "$((Read-State).ActiveDirectory)\models\face_recognition_sface_2021dec.onnx")) 'Unexpected person model'
Install-Components 'Core'
Assert-Result ((Read-State).Product -eq 'Standard') 'Downgrade failed'
Assert-Result ((Get-FileHash "$plugin\PlaybackStatistics - PotTrace.as").Hash -eq $stats) 'Extension not restored'
foreach($path in "$player\PotTraceFace.addon64","$plugin\ReShade64.dll","$player\ReShade.ini","$plugin\PotTrace.StudioStart.dll"){
 Assert-Result (!(Test-Path $path)) "Left active $path"
}
Install-Components 'Face'
& "$Studio\Uninstall.ps1" -PotPlayerPath $player
Assert-Result (!(Test-Path $record) -and !(Test-Path "$player\PotTraceFace.addon64")) 'Did not uninstall Studio'
Assert-Result ((Get-FileHash $ini).Hash -eq $before) 'INI changed'
Assert-Result ((Get-Content "$data\pottrace.db") -eq 'original' -and (Get-Content "$data\settings.json") -eq 'original') 'User data changed'
Assert-Result (@(Get-ChildItem $root -Recurse -File).Count -eq 0) 'Left program files'
"PASS Standard -> Studio -> rollback -> Core -> Studio -> uninstall ($case)"
