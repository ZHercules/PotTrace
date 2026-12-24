param(
 [Parameter(Mandatory=$true)][string]$Archive,
 [Parameter(Mandatory=$true)][string]$PlayerDirectory,
 [switch]$Portable,
 [string]$ExpectedVersion='0.4.1',
 [string]$UpgradeArchive
)
$ErrorActionPreference='Stop'
function Check($condition,[string]$message){if(-not $condition){throw $message}}
$repo=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$id=[guid]::NewGuid().ToString('N')
$case=Join-Path $repo "out\release-install-$id"
$player=Join-Path $case 'test player'
$menu=Join-Path $case 'start menu\Programs'
$env:LOCALAPPDATA=Join-Path $case 'local'
$null=New-Item -ItemType Directory -Path $player,$menu -Force
Expand-Archive -LiteralPath $Archive -DestinationPath (Join-Path $case 'zip')
$package=Join-Path "$case\zip" ([IO.Path]::GetFileNameWithoutExtension($Archive))
$upgrade=$package
if($UpgradeArchive){
 Expand-Archive -LiteralPath $UpgradeArchive -DestinationPath (Join-Path $case 'upgrade')
 $upgrade=Join-Path "$case\upgrade" ([IO.Path]::GetFileNameWithoutExtension($UpgradeArchive))
}
foreach($name in 'PotPlayerMini64.exe','PotPlayer64.dll'){Copy-Item -LiteralPath (Join-Path $PlayerDirectory $name) -Destination $player}
$ini=Join-Path $player 'PotPlayerMini64.ini'
if($Portable){[IO.File]::WriteAllText($ini,"[Settings]`r`nVideoRen2=1`r`n",[Text.Encoding]::Unicode);$iniHash=(Get-FileHash $ini).Hash}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ReleaseTestRegistry {
 [DllImport("advapi32.dll")] public static extern int RegOverridePredefKey(IntPtr key, IntPtr replacement);
}
'@
$hkcu=[IntPtr](-2147483647)
$testName="Software\PotTrace-ReleaseTest-$id"
$realUser=[Microsoft.Win32.Registry]::CurrentUser
$testKey=$realUser.CreateSubKey($testName)
try{
 foreach($section in 'Shell Folders','User Shell Folders'){
  $key=$testKey.CreateSubKey("Software\Microsoft\Windows\CurrentVersion\Explorer\$section")
  try{$key.SetValue('Programs',$menu);$key.SetValue('Start Menu',(Split-Path $menu))}finally{$key.Dispose()}
 }
 $key=$testKey.CreateSubKey('Software\DAUM\PotPlayer64')
 try{$key.SetValue('ProgramPath',(Join-Path $player 'PotPlayerMini64.exe'))}finally{$key.Dispose()}
 $profile=$testKey.CreateSubKey('Software\DAUM\PotPlayerMini64')
 $key=$profile.CreateSubKey('Settings')
 try{$key.SetValue('VideoRen2',15)}finally{$key.Dispose()}
 Check (([ReleaseTestRegistry]::RegOverridePredefKey($hkcu,$testKey.Handle.DangerousGetHandle())) -eq 0) 'Could not isolate HKCU'
 $isolatedMenu=[Environment]::GetFolderPath('Programs') -eq $menu
 $recordPath=Join-Path $player 'Extension\Playback\Statistics\pottrace-install.json'
 $data=Join-Path $env:LOCALAPPDATA 'PotTrace'
 $null=New-Item -ItemType Directory -Path $data
 $sentinel=Join-Path $data 'settings.json'
 Set-Content -LiteralPath $sentinel -Value '{"Mode":1}'
 $history=Join-Path $data 'pottrace.db'
 & python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.executescript(open(sys.argv[2],encoding='utf-8-sig').read()); c.close()" $history "$repo\src\PotTrace.Storage\Migrations\001_initial.sql"
 Check ($LASTEXITCODE -eq 0) 'Could not seed SQLite'
 $hash=(Get-FileHash $history).Hash
 $settingsHash=(Get-FileHash $sentinel).Hash
 foreach($step in 'install','upgrade'){
  if($step -eq 'upgrade'){$package=$upgrade}
  $manifest=Get-Content "$package\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
  Check ($manifest.Version -eq $ExpectedVersion) 'Wrong packaged version'
  if($manifest.Edition -eq 'Lite'){
   # An existing .NET root with no shared frameworks isolates the missing-runtime case.
   $emptyRoot=Join-Path $case 'no-desktop-runtime'
   $null=New-Item -ItemType Directory -Path $emptyRoot -Force
   $originalRoot=$env:DOTNET_ROOT_X64
   $before=if(Test-Path $recordPath){(Get-FileHash $recordPath).Hash}
   $failure=$null
   try{
    $env:DOTNET_ROOT_X64=$emptyRoot
    $probe="$case\missing-runtime-$step.json"
    & "$package\QuickSetup.ps1" -Action Diagnose -PotPlayerPath $player -ReportPath $probe | Out-Null
    $check=Get-Content -LiteralPath $probe -Raw -Encoding UTF8|ConvertFrom-Json
    Check (!$check.CoreReady -and ($check.Checks|Where-Object Id -eq 'Runtime').Status -eq 'Fail') 'Lite preflight must detect startup failure'
    try{& "$package\Install.ps1" -PotPlayerPath $player}catch{$failure=$_.Exception.Message}
   }finally{$env:DOTNET_ROOT_X64=$originalRoot}
   Check ($failure -match 'Desktop Runtime x64' -and $failure -match 'Full') 'Lite must explain missing runtime'
   $after=if(Test-Path $recordPath){(Get-FileHash $recordPath).Hash}
   Check ($before -eq $after) 'Failed Lite check changed the installation'
   Check ((Get-FileHash $history).Hash -eq $hash -and (Get-FileHash $sentinel).Hash -eq $settingsHash) 'Lite probe modified history or settings'
  }
  if($isolatedMenu){& "$package\QuickSetup.ps1" -Action Install -PotPlayerPath $player}
  else{& "$package\Install.ps1" -PotPlayerPath $player}
  $record=Get-Content $recordPath -Raw -Encoding UTF8 | ConvertFrom-Json
  Check ($record.Collector -and ([bool]$record.RegistryBackend -eq (-not $Portable))) 'Wrong filter backend'
  Check ($record.Version -eq $manifest.Version) 'Wrong installed version'
  Check ($record.Edition -eq $manifest.Edition) 'Wrong installed edition'
  if($isolatedMenu){Check ((Split-Path $record.MenuShortcut -Parent) -eq $menu -and (Test-Path -LiteralPath $record.MenuShortcut)) 'Wrong shortcut location'}
  Check (Test-Path -LiteralPath $record.Shortcut) 'Missing app shortcut'
  $shortcut=(New-Object -ComObject WScript.Shell).CreateShortcut($record.Shortcut)
  Check (Test-Path -LiteralPath $shortcut.TargetPath) 'Missing shortcut target'
  $probe="$case\after-$step.json"
  & "$package\QuickSetup.ps1" -Action Diagnose -PotPlayerPath $player -ReportPath $probe | Out-Null
  $check=Get-Content -LiteralPath $probe -Raw -Encoding UTF8 | ConvertFrom-Json
  Check ($check.CoreReady -and ($check.Checks|Where-Object Id -eq 'Installed').Status -eq 'Pass' -and
    ($check.Checks|Where-Object Id -eq 'Runtime').Status -eq 'Pass') 'Installed files or runtime not verified'
  $hostDll=Join-Path $record.ActiveDirectory 'PotTrace.dll'
  $bytes=[IO.File]::ReadAllBytes($hostDll)
  try{
   [IO.File]::WriteAllText($hostDll,'damaged')
   $probe="$case\damage-$step.json"
   & "$package\QuickSetup.ps1" -Action Diagnose -PotPlayerPath $player -ReportPath $probe | Out-Null
   $check=Get-Content -LiteralPath $probe -Raw -Encoding UTF8 | ConvertFrom-Json
   Check ($check.CanFix -and ($check.Checks|Where-Object Id -eq 'Installed').Status -eq 'Warn') 'Missing repair option'
  }finally{[IO.File]::WriteAllBytes($hostDll,$bytes)}
  if($manifest.Edition){
   Check ((Test-Path (Join-Path (Split-Path $shortcut.TargetPath) 'coreclr.dll')) -eq ($manifest.Edition -eq 'Full')) 'Wrong runtime deployment'
   $probe=Start-Process -FilePath $shortcut.TargetPath -ArgumentList '--check-runtime' -WindowStyle Hidden -PassThru
   if(-not $probe.WaitForExit(15000)){$probe.Kill();throw 'Runtime probe timed out'}
   Check ($probe.ExitCode -eq 0) 'Installed app could not load WPF'
   Write-Output "PASS $step $($manifest.Edition) runtime"
  }
  foreach($file in $manifest.Files){
   $path=if($file.Path.StartsWith('app/')){Join-Path (Split-Path $shortcut.TargetPath) $file.Path.Substring(4)}else{Join-Path (Split-Path $recordPath) $file.Path.Substring(7)}
   Check ((Get-FileHash -LiteralPath $path).Hash -eq $file.Sha256) "Installed hash mismatch: $($file.Path)"
  }
  if(-not $Portable){
   $ax=$profile.OpenSubKey('Override\0000')
   try{Check ($ax.GetValue('Path') -eq (Join-Path (Split-Path $recordPath) 'PotTrace.Collector.ax')) 'Missing registry filter'}finally{$ax.Dispose()}
  }
 }
 & "$package\QuickSetup.ps1" -Action Uninstall -PotPlayerPath $player
 foreach($path in @($recordPath,$record.Shortcut)+$record.AppFiles){Check (-not (Test-Path -LiteralPath $path)) "Still installed: $path"}
 if($record.MenuShortcut){Check (-not (Test-Path -LiteralPath $record.MenuShortcut)) 'Start menu shortcut remains'}
 foreach($name in $record.PluginFiles){Check (-not (Test-Path -LiteralPath (Join-Path (Split-Path $recordPath) $name))) "Plugin remains: $name"}
 if($Portable){Check ((Get-FileHash $ini).Hash -eq $iniHash) 'INI was not restored'}
 else{Check (-not (Test-Path $ini) -and $profile.GetSubKeyNames() -notcontains 'Override') 'Registry uninstall did not restore profile'}
 Check ((Get-FileHash $history).Hash -eq $hash -and (Get-FileHash $sentinel).Hash -eq $settingsHash) 'History or settings changed'
 Write-Output "PASS install, upgrade, shortcut, payload hashes, uninstall, profile and history preservation: $case"
}finally{
 [void][ReleaseTestRegistry]::RegOverridePredefKey($hkcu,[IntPtr]::Zero)
 if($profile){$profile.Dispose()}
 $testKey.Dispose()
 $realUser.DeleteSubKeyTree($testName,$false)
}
