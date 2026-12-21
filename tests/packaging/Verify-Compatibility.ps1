# Read only real binaries. Mutations are confined to disposable copies.
param([Parameter(Mandatory)][string]$PlayerDirectory,[string]$Package)
if(!$Package){$Package="$PSScriptRoot\..\..\packaging"}
$ErrorActionPreference='Stop'
. "$Package\Components.ps1"
. "$Package\CollectorConfig.ps1"
function Check($ok,$reason){if(!$ok){throw $reason}}
function Denied([scriptblock]$action){
 try{& $action}catch{return}
 throw 'Unexpected success'
}
$case=Join-Path (Split-Path (Split-Path $PSScriptRoot)) ('out\compat-'+[guid]::NewGuid().ToString('N'))
$player="$case\private-target"
[void][IO.Directory]::CreateDirectory($player)
$env:LOCALAPPDATA=$case
$ini="$player\PotPlayerMini64.ini"
$manifest=[pscustomobject]@{Product='Studio';Edition='Full';Version='0.3.2-compat.1'}
function Diagnose {Get-PlayerCompatibility $player $manifest}
function Save-Ini($text){[IO.File]::WriteAllText($ini,$text,[Text.Encoding]::Unicode)}
foreach($file in 'PotPlayerMini64.exe','PotPlayer64.dll'){Copy-Item -LiteralPath "$PlayerDirectory\$file" -Destination $player}
$nl=[Environment]::NewLine
$original="[Settings]$nl" + "Volume=49$nl" + "[Paths]$nl" + "Secret=user-private.mp4$nl"
Save-Ini ($original.Replace('Volume','VideoRen2=15'+$nl+'Volume'))
Assert-StudioPlayer $player
Check ((Diagnose).StudioReady) '23172 INI D3D11 rejected'
$plugin="$player\Extension\Playback\Statistics"
[void][IO.Directory]::CreateDirectory($plugin)
$record="$plugin\pottrace-install.json"
Check ((Diagnose).VersionAction -eq 'Install') 'Expected first installation'
foreach($sample in @(
 @{Version='0.3.1';Expected='Upgrade'},
 @{Version=$manifest.Version;Expected='Same'},
 @{Version='0.3.2';Expected='Downgrade'},
 @{Version='private-target\secret';Expected='Unknown'}
)){
 @{Player=$player;InstallRoot=$case;Version=$sample.Version} | ConvertTo-Json | Set-Content $record -Encoding UTF8
 $result=Diagnose
 Check ($result.VersionAction -eq $sample.Expected) "Version plan $($sample.Expected)"
 $outFile="$case\$($sample.Expected).json"
 Export-CompatibilityReport $result $outFile
 $raw=Get-Content $outFile -Raw -Encoding UTF8
 $exported=$raw | ConvertFrom-Json
 Check ($exported.VersionAction -eq $sample.Expected -and $raw -notmatch 'private-target|secret') 'Incorrect version report'
 Check ($exported.Version -eq '1.7.23172.0') 'Player version lost'
 if($sample.Expected -ne 'Unknown'){Check ($exported.InstalledVersion -eq $sample.Version) 'Missing installed version'}
}
Set-Content -LiteralPath $record -Value '{bad json'
$broken=Diagnose
Check (!$broken.CoreReady -and $broken.VersionAction -eq 'Unknown') 'Misidentified corrupt record as new install'
[IO.File]::Delete($record)
Save-Ini $original
$hash=(Get-FileHash $ini).Hash
$first=Diagnose
Check (($first.Checks | Where-Object {$_.Id -eq 'Library'}).Message -match '[0-9a-f]{12}') 'Missing build fingerprint'
$d=Diagnose
Check ($d.CoreReady -and $d.StudioInstallable -and !$d.StudioReady -and $d.CanFix -and $d.Backend -eq 'INI') 'Renderer mismatch should only affect Studio'
Assert-StudioPlayer $player
Check (($d.Checks | Where-Object Id -eq Renderer).Advice -match 'F5') 'Missing renderer path'
Check ($d.Checks.Id -contains 'GPU' -and $d.Checks.Id -contains 'Live') 'Missing renderer diagnostics'
$private=[UnauthorizedAccessException]::new("denied $player\private.mp4")
$fail=Get-SetupFailure Install $private
Check ($fail.Id -eq 'Setup.Access') 'Incorrect setup failure code'
$d.Checks=@($fail)+$d.Checks
$report="$case\report.json"
Export-CompatibilityReport $d $report
$json=Get-Content $report -Raw -Encoding UTF8
Check ($json -notmatch 'private-target|private.mp4|\\Users\\|[A-Za-z]:\\|Secret|ProgramPath.*exe.*exe' -and ($json|ConvertFrom-Json).Checks.Id -contains 'Renderer') 'Report leak or missing checks'
Check ((Get-FileHash $ini).Hash -eq $hash) 'Diagnostic wrote INI'
Denied {Export-CompatibilityReport $d $ini}
Save-Ini ($original.Replace('49','42'))
Denied {Invoke-RendererChange $player $manifest $d}
Save-Ini $original
Invoke-RendererChange $player $manifest (Diagnose)
$d=Diagnose
Check ($d.StudioReady -and $d.CanUndo -and (Read-PlayerIni $ini).Contains('VideoRen2=15')) 'Failed repair'
Save-Ini ((Read-PlayerIni $ini).Replace('VideoRen2=15','VideoRen2=2'))
Denied {Invoke-RendererChange $player $manifest $d -Undo}
Check (!(Diagnose).CanUndo) 'Restore allowed after external change'
Save-Ini ((Read-PlayerIni $ini).Replace('VideoRen2=2','VideoRen2=15').Replace('49','43'))
Invoke-RendererChange $player $manifest (Diagnose) -Undo
Check ((Read-PlayerIni $ini) -ceq $original.Replace('49','43')) 'Undo overwrote unrelated settings'
foreach($bad in 'VideoRen2=bad',("VideoRen2=15"+$nl+"VideoRen2=2"),'[Settings]',('[Preset]'+$nl+'VideoRen2=15')){
 Save-Ini $original.Replace('Volume',$bad+$nl+'Volume')
 $d=Diagnose
 Check (!$d.CanFix -and !$d.StudioInstallable -and !$d.StudioReady) "Unsafe INI accepted $bad"
 Denied {Assert-StudioPlayer $player}
}
[IO.File]::WriteAllText($ini,$original)
Check (!(Diagnose).CoreReady) 'UTF8 INI accepted'
Save-Ini $original
@{Player=$player;InstallRoot=$case;Collector=$true;RegistryBackend=$true} | ConvertTo-Json | Set-Content $record -Encoding UTF8
Check (!(Diagnose).CanFix -and !(Diagnose).CoreReady) 'Changed backend accepted'
[IO.File]::Delete($record)
Set-Content -LiteralPath "$plugin\PotTrace.Bridge.dll" -Value 'not-ours'
Check (!(Diagnose).CoreReady) 'Unregistered core files ignored'
[IO.File]::Delete("$plugin\PotTrace.Bridge.dll")
Set-Content -LiteralPath "$player\dxgi.dll" -Value 'foreign'
$d=Diagnose
Check ($d.CoreReady -and !$d.CanFix -and ($d.Checks | Where-Object {$_.Id -eq 'Graphics'}).Status -eq 'Fail') 'Graphics conflict missed'
[IO.File]::AppendAllText("$player\PotPlayer64.dll",'changed')
$d=Diagnose
Check (!$d.CoreReady -and !$d.CanFix) 'Changed hash accepted'
Denied {Invoke-RendererChange $player $manifest $d}
Check ((Get-FileHash $ini).Hash -eq $hash) 'Unsafe repair modified INI'
"PASS diagnostic privacy, INI, conflict, stale state, repair and undo ($case)"
