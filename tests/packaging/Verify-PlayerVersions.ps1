# Metadata-only fixtures. No test executable or DLL is started.
param([string]$PlayerDirectory,[string]$TestRoot)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
if(!$TestRoot){$TestRoot=Join-Path $repo 'out'}
$folder=Join-Path $TestRoot ('versions-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($folder)
$env:LOCALAPPDATA=$folder
$failures=[Collections.Generic.List[string]]::new()
function Check($value,$why){if(!$value){$failures.Add($why)}}
function New-VersionFixture($Name,$Product,$Version,$Arch,$Kind,$Label=$Version){
    $file="$folder\$Name"
    $source="$file.cs"
    $text='using System.Reflection;[assembly:AssemblyProduct("'+$Product+'")][assembly:AssemblyCompany("Kakao")][assembly:AssemblyFileVersion("'+$Version+'")][assembly:AssemblyInformationalVersion("'+$Label+'")] class Fixture{static void Main(){}}'
    [IO.File]::WriteAllText($source,$text)
    & "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:$Kind /platform:$Arch /out:$file $source
    if($LASTEXITCODE){throw 'fixture compiler'}
}
. "$repo\packaging\Components.ps1"
. "$repo\packaging\CollectorConfig.ps1"
foreach($file in 'CommonDiagnostics.ps1','Maintenance.ps1','Environment.ps1','ReleaseVersion.cs','GraphicsProbe.cs','Language.ps1','PackageResources.ps1'){
    Copy-Item "$repo\packaging\$file" -Destination $folder
}
Copy-Item "$repo\packaging\mpv\*.ps1" -Destination $folder
. "$folder\MpvDiagnostics.ps1"
function Inspect-MpvFixture([int]$ExitCode){
    # Nothing from the fixtures is executed. Only substitute the two child process boundaries.
    function Get-DesktopRuntimeCheck {[pscustomobject]@{Id='Runtime';Scope='Core';Status='Pass'}}
    function Invoke-MpvConnectionCheck {return $ExitCode}
    $bundle=@{Manifest=@{Product='Standard';Edition='Full';Version='0.3.3'};Base=$folder;Studio=$false}
    Get-MpvCompatibility $folder $bundle -SourceOnly
}
foreach($sample in @(
    @{Label='v0.42.0';Version='0.42.0';Warn=$false}
    @{Label='0.43.1';Version='0.43.1';Warn=$true}
    @{Label='v0.42.0-77-gab12';Version='0.42.0';Warn=$true}
    @{Label='mpv v0.39.0 (custom)';Version='0.39.0';Warn=$true}
    @{Label='0.41.0.2';Version='0.41.0.2';Warn=$true}
    @{Label='git-abc123 private-build';Version='unknown';Warn=$true}
)){
    New-VersionFixture mpv.exe mpv 2.0.0.0 x64 exe $sample.Label
    $r=Inspect-MpvFixture 0
    Check ((Test-MpvPlayer "$folder\mpv.exe") -and $r.CoreReady -and $r.Version -eq $sample.Version -and
        ($r.Checks|Where-Object Id -eq Connection).Status -eq 'Pass') "mpv rejected before handshake: $($sample.Label)"
    Check ([bool]($r.Checks|Where-Object {$_.Status -eq 'Warn' -and $_.Id -in 'Build','Version'}) -eq $sample.Warn) "Incorrect mpv warning: $($sample.Label)"
    Check (($r.Checks|ConvertTo-Json) -notmatch 'private-build|custom|gab12') 'mpv metadata leaked'
}
$failedProbe=Inspect-MpvFixture 20
Check (!$failedProbe.CoreReady -and ($failedProbe.Checks|Where-Object Id -eq Connection).Status -eq 'Fail') 'mpv plugin failure must block unversioned builds'
New-VersionFixture mpv.exe mpv 0.43.1 x86 exe
Check (!(Test-MpvPlayer "$folder\mpv.exe")) '32-bit mpv accepted'
New-VersionFixture mpv.exe other 0.43.1 x64 exe
Check (!(Test-MpvPlayer "$folder\mpv.exe")) 'Unrelated player accepted'
if($PlayerDirectory){Copy-Item -LiteralPath "$PlayerDirectory\PotPlayerMini64.exe" -Destination $folder}
else{New-VersionFixture PotPlayerMini64.exe PotPlayer 0.0.0.0 x64 exe}
[IO.File]::WriteAllLines("$folder\PotPlayerMini64.ini",@('[Settings]','VideoRen2=1'),[Text.Encoding]::Unicode)
$manifest=[pscustomobject]@{Product='Studio';Edition='Full';Version='0.3.3'}
foreach($version in '1.6.63891.0','1.7.24001.0','1.8.500.0','2.0.1'){
    New-VersionFixture PotPlayer.dll Street $version x64 library
    Copy-Item -Force -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
    $r=Get-PlayerCompatibility $folder $manifest
    $expected=if($version -eq '2.0.1'){'2.0.1.0'}else{$version}
    Check ($r.Version -eq $expected -and $r.CoreReady -and $r.StudioInstallable -and !$r.StudioReady) "PotPlayer $version or pending renderer blocked installation"
    Check (($r.Checks|Where-Object Id -eq Version).Status -eq 'Warn') "Incorrect warning for PotPlayer $version"
    Check (!$r.CanRepairRenderer) 'Unknown version must not offer automatic renderer repair'
    if($r.CoreReady){Assert-StudioPlayer $folder}
}
foreach($version in '1.7.23172','1.7.22859.0','0.0.0.0'){
    New-VersionFixture PotPlayer.dll Street $version x64 library
    Copy-Item -Force -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
    Check (!(Get-PlayerCompatibility $folder $manifest).CoreReady) "Unsigned pinned or invalid build accepted: $version"
}
New-VersionFixture PotPlayer.dll other 2.0.1.0 x64 library
Copy-Item -Force -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
Check (!(Get-PlayerCompatibility $folder $manifest).CoreReady) 'Unrelated DLL accepted'
New-VersionFixture PotPlayer.dll Street 1.7.24001.0 x86 library
Copy-Item -Force -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
Check (!(Get-PlayerCompatibility $folder $manifest).CoreReady) '32-bit PotPlayer DLL accepted'
if($failures.Count){throw ($failures -join [Environment]::NewLine)}
"PASS player identities and unverified build classification"
