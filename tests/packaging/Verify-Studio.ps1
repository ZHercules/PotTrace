# Real x64 binaries, disposable directories. No playback, no shared registry keys or shortcuts.
param([Parameter(Mandatory)][string]$Standard,[Parameter(Mandatory)][string]$Studio,
      [Parameter(Mandatory)][string]$PlayerDirectory,[string]$Assets,[switch]$Registry,[switch]$D3D11Ini)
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
if($Registry){
 Add-Type -TypeDefinition 'using System;using System.Runtime.InteropServices;public static class StudioTestKey{[DllImport("advapi32.dll")] public static extern int RegOverridePredefKey(IntPtr key, IntPtr replacement);}'
 $hkcu=[IntPtr](-2147483647)
 $realKey=[Microsoft.Win32.Registry]::CurrentUser
 $testName="Software\PotTrace-StudioTest-"+[guid]::NewGuid().ToString('N')
 $testKey=$realKey.CreateSubKey($testName)
}
try{
if($Registry){
 $meta=$testKey.CreateSubKey('Software\DAUM\PotPlayer64')
 $meta.SetValue('ProgramPath',"$player\PotPlayerMini64.exe")
 $meta.Dispose()
 $fixtureProfile=$testKey.CreateSubKey('Software\DAUM\PotPlayerMini64')
 $settings=$fixtureProfile.CreateSubKey('Settings')
 $settings.SetValue('VideoRen2',15)
 Assert-Result (([StudioTestKey]::RegOverridePredefKey($hkcu,$testKey.Handle.DangerousGetHandle())) -eq 0) 'Cannot isolate registry'
}else{
 Set-Content $ini '[Settings]' -Encoding Unicode
 if($D3D11Ini){Add-Content $ini 'VideoRen2=15' -Encoding Unicode}
 $before=(Get-FileHash $ini).Hash
}
$env:LOCALAPPDATA=$case
. "$Studio\Components.ps1"
. "$Studio\CollectorConfig.ps1"
$manifest=Get-Content "$Studio\manifest.json" -Encoding UTF8 -Raw | ConvertFrom-Json
if($Registry){
 $settings.SetValue('VideoRen2','15',[Microsoft.Win32.RegistryValueKind]::String)
 $diagnosis=Get-PlayerCompatibility $player $manifest
 Assert-Result (!$diagnosis.CanFix -and !$diagnosis.StudioReady) 'Unsafe registry type'
 $settings.DeleteValue('VideoRen2')
 $settings.SetValue('Volume',17)
 foreach($previousValue in $null,1){
  if($null -ne $previousValue){$settings.SetValue('VideoRen2',$previousValue)}
  $diagnosis=Get-PlayerCompatibility $player $manifest
  Assert-Result ($diagnosis.CanFix -and $diagnosis.CoreReady) 'No safe registry fix'
  Invoke-RendererChange $player $manifest $diagnosis
  Assert-Result ($settings.GetValue('VideoRen2') -eq 15) 'Renderer not changed'
  $diagnosis=Get-PlayerCompatibility $player $manifest
  Invoke-RendererChange $player $manifest $diagnosis -Undo
  Assert-Result ($settings.GetValue('VideoRen2') -eq $previousValue -and $settings.GetValue('Volume') -eq 17) 'Failed registry undo'
 }
 $settings.SetValue('VideoRen2',15)
 $meta=$testKey.OpenSubKey('Software\DAUM\PotPlayer64',$true)
 try{
  $meta.SetValue('ProgramPath','different')
  $diagnosis=Get-PlayerCompatibility $player $manifest
  Assert-Result (!$diagnosis.CanFix -and !$diagnosis.CoreReady) 'Accepted wrong ProgramPath'
  $meta.SetValue('ProgramPath',"$player\PotPlayerMini64.exe")
 }finally{$meta.Dispose()}
}elseif(!$D3D11Ini){
 Add-Content $ini 'VideoRen2=1' -Encoding Unicode
 Invoke-RendererChange $player $manifest (Get-PlayerCompatibility $player $manifest)
 Assert-Result ((Get-FileHash $ini).Hash -eq $before) 'Failed EVR repair'
 Invoke-RendererChange $player $manifest (Get-PlayerCompatibility $player $manifest) -Undo
 Assert-Result ((Read-PlayerIni $ini).Contains('VideoRen2=1')) 'Failed EVR undo'
 Set-Content $ini '[Settings]' -Encoding Unicode
}
python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.executescript(open(sys.argv[2],encoding='utf-8-sig').read()); c.close()" "$data\pottrace.db" "$repo\src\PotTrace.Storage\Migrations\001_initial.sql"
Assert-Result ($LASTEXITCODE -eq 0) 'Could not seed SQLite'
$historyHash=(Get-FileHash -LiteralPath "$data\pottrace.db").Hash
Set-Content "$data\settings.json" 'original'
& "$Standard\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data
# Returning to Core activates the current package's statistics extension.
$stats=(Get-FileHash "$Studio\plugin\PlaybackStatistics - PotTrace.as").Hash
Assert-Result ((Get-FileHash "$plugin\PlaybackStatistics - PotTrace.as").Hash -eq
 (Get-FileHash "$Standard\plugin\PlaybackStatistics - PotTrace.as").Hash) 'Original statistics extension mismatch'
function Install-PendingStudio {
 $wrongText=if(!$Registry){Remove-CollectorOverride (Read-PlayerIni $ini) "$plugin\PotTrace.Collector.ax" ([bool](Read-State).HadTerminator) ([bool](Read-State).StudioFeed)}
 $priorRenderer=if($Registry){$settings.GetValue('VideoRen2')}else{$wrongText}
 Install-Components 'Beauty'
 $d=Get-PlayerCompatibility $player $manifest
 Assert-Result ($d.CoreReady -and $d.StudioInstallable -and !$d.StudioReady -and (Read-State).Components -contains 'Beauty') 'Pending Studio was not installed'
 $currentRenderer=if($Registry){$settings.GetValue('VideoRen2')}else{
  Remove-CollectorOverride (Read-PlayerIni $ini) "$plugin\PotTrace.Collector.ax" ([bool](Read-State).HadTerminator) ([bool](Read-State).StudioFeed)
 }
 Assert-Result ($priorRenderer -eq $currentRenderer) 'Renderer silently changed'
 Install-Components 'Core'
 $savedPrefs=[IO.File]::ReadAllBytes("$data\settings.json")
 [IO.File]::Delete("$data\settings.json")
 & "$Studio\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data -Components Beauty -AssetDirectory $Assets -ConfigureEnvironment
 Assert-Result ((Get-PlayerCompatibility $player $manifest).StudioReady) 'One-click renderer setup failed'
 Assert-Result ((Get-Content "$data\settings.json" -Raw|ConvertFrom-Json).Mode -eq 1) 'Missing detail mode'
 if($Registry){
  $selection=$fixtureProfile.OpenSubKey('ExtensionSection')
  try{Assert-Result ($selection.GetValue('PlaybackStatistics') -eq 'PlaybackStatistics - PotTrace.as') 'Extension not selected'}finally{$selection.Dispose()}
 }
 & "$Studio\QuickSetup.ps1" -Action RestoreEnvironment -PotPlayerPath $player
 Assert-Result (!(Test-Path "$data\pottrace-environment.json") -and !(Test-Path "$data\capture-policy.json")) 'One-click restore did not finish'
 Assert-Result (!(Get-PlayerCompatibility $player $manifest).StudioReady -and (Read-State).Components -contains 'Beauty') 'Restore must retain installed components and recheck renderer'
 & "$Studio\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data -Components Beauty -AssetDirectory $Assets -ConfigureEnvironment
 & "$Studio\Uninstall.ps1" -PotPlayerPath $player
 Assert-Result (!(Test-Path "$data\capture-policy.json")) 'Uninstall retained enabled policy'
 if($Registry){
  Assert-Result ($settings.GetValue('VideoRen2') -eq $priorRenderer) 'Did not restore registry'
  Assert-Result (!$fixtureProfile.OpenSubKey('ExtensionSection') -and !$fixtureProfile.OpenSubKey('ExtensionInfoList')) 'Empty keys retained'
 }else{Assert-Result ((Read-PlayerIni $ini) -ceq $wrongText) 'Failed INI restoration'}
 [IO.File]::WriteAllBytes("$data\settings.json",$savedPrefs)
 & "$Standard\Install.ps1" -PotPlayerPath $player -InstallRoot $root -DataRoot $data
}
if($Registry){
 $settings.SetValue('VideoRen2',1)
 Install-PendingStudio
 $settings.SetValue('VideoRen2',15)
}elseif($D3D11Ini){
 $saved=[IO.File]::ReadAllText($ini)
 [IO.File]::WriteAllText($ini,$saved.Replace('VideoRen2=15','VideoRen2=1'),[Text.Encoding]::Unicode)
 Install-PendingStudio
 [IO.File]::WriteAllText($ini,$saved,[Text.Encoding]::Unicode)
}else{
 $saved=Read-PlayerIni $ini
 $wrong=$saved.Replace('[Settings]','[Settings]'+[Environment]::NewLine+'VideoRen2=15')
 [IO.File]::WriteAllText($ini,$wrong,[Text.Encoding]::Unicode)
 Install-PendingStudio
 [IO.File]::WriteAllText($ini,$saved,[Text.Encoding]::Unicode)
}
Set-Content "$player\ReShade.ini" 'user-owned'
Assert-Rejected {Install-Components 'Body'} 'ReShade'
Assert-Result ((Get-Content "$player\ReShade.ini") -eq 'user-owned') 'Changed foreign config'
[IO.File]::Delete("$player\ReShade.ini")
Install-Components 'Beauty'
$basic=Read-State
Assert-Result ([bool]$basic.StudioFeed -eq [bool]($Registry -or $D3D11Ini)) 'Wrong Studio sample filter selection'
if($D3D11Ini){
 Assert-Result ((Get-Content "$plugin\pottrace-collector.ini") -contains 'ConfirmPlaybackPath=1') 'INI lost D3D11 confirmation'
 Assert-Result (!$basic.RegistryBackend -and $basic.StudioRenderer -eq 'D3D11') 'Wrong renderer or profile'
 Assert-Result ((Get-Content "$plugin\pottrace-bridge.ini") -contains 'StudioRenderer=D3D11') 'Missing D3D11 marker'
}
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
Assert-Result (!(Read-State).Rollback -and !(Test-Path -LiteralPath "$($basic.ActiveDirectory)\PotTrace.exe")) 'Obsolete program retained'
Install-Components 'Body'
Assert-Result (!(Test-Path "$((Read-State).ActiveDirectory)\models\face_recognition_sface_2021dec.onnx")) 'Unexpected person model'
Install-Components 'Core'
Assert-Result ((Read-State).Product -eq 'Standard') 'Component removal failed'
Assert-Result ((Get-FileHash "$plugin\PlaybackStatistics - PotTrace.as").Hash -eq $stats) 'Extension not restored'
foreach($path in "$player\PotTraceFace.addon64","$plugin\ReShade64.dll","$player\ReShade.ini","$plugin\PotTrace.StudioStart.dll"){
 Assert-Result (!(Test-Path $path)) "Left active $path"
}
Install-Components 'Face'
& "$Studio\Uninstall.ps1" -PotPlayerPath $player
Assert-Result (!(Test-Path $record) -and !(Test-Path "$player\PotTraceFace.addon64")) 'Did not uninstall Studio'
if($Registry){
 Assert-Result (!(Test-Path -LiteralPath $ini) -and $settings.GetValue('VideoRen2') -eq 15 -and $fixtureProfile.GetSubKeyNames() -notcontains 'Override') 'Registry not restored'
}else{Assert-Result ((Get-FileHash $ini).Hash -eq $before) 'INI changed'}
Assert-Result ((Get-FileHash -LiteralPath "$data\pottrace.db").Hash -eq $historyHash -and (Get-Content "$data\settings.json") -eq 'original') 'User data changed'
Assert-Result (@(Get-ChildItem $root -Recurse -File).Count -eq 0) 'Left program files'
"PASS Standard -> Studio -> Core -> Studio -> uninstall ($case)"

}finally{
 if($Registry){
  [void][StudioTestKey]::RegOverridePredefKey($hkcu,[IntPtr]::Zero)
  if($settings){$settings.Dispose()}
  if($fixtureProfile){$fixtureProfile.Dispose()}
  $testKey.Dispose()
  $realKey.DeleteSubKeyTree($testName,$false)
 }
}
