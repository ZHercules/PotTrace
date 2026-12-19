# Metadata-only fixtures. No test executable or DLL is started.
param([Parameter(Mandatory)][string]$PlayerDirectory)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$folder=Join-Path $repo ('out\versions-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($folder)
$env:LOCALAPPDATA=$folder
function Check($value,$why){if(!$value){throw $why}}
function New-VersionFixture($Name,$Product,$Version,$Arch,$Kind){
    $file="$folder\$Name"
    $source="$file.cs"
    $text='using System.Reflection;[assembly:AssemblyProduct("'+$Product+'")][assembly:AssemblyCompany("Kakao")][assembly:AssemblyFileVersion("'+$Version+'")][assembly:AssemblyInformationalVersion("'+$Version+'")] class Fixture{static void Main(){}}'
    [IO.File]::WriteAllText($source,$text)
    & "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:$Kind /platform:$Arch /out:$file $source
    if($LASTEXITCODE){throw 'fixture compiler'}
}
. "$repo\packaging\Components.ps1"
. "$repo\packaging\CollectorConfig.ps1"
foreach($file in 'CommonDiagnostics.ps1','Environment.ps1','ReleaseVersion.cs','GraphicsProbe.cs','Language.ps1','PackageResources.ps1'){
    Copy-Item "$repo\packaging\$file" -Destination $folder
}
Copy-Item "$repo\packaging\mpv\*.ps1" -Destination $folder
. "$folder\MpvDiagnostics.ps1"
New-VersionFixture mpv.exe mpv 0.43.1 x64 exe
Check (Test-MpvPlayer "$folder\mpv.exe") 'Another x64 mpv release should reach the plugin probe'
New-VersionFixture mpv.exe mpv 0.43.1 x86 exe
Check (!(Test-MpvPlayer "$folder\mpv.exe")) '32-bit mpv accepted'
New-VersionFixture mpv.exe other 0.43.1 x64 exe
Check (!(Test-MpvPlayer "$folder\mpv.exe")) 'Unrelated player accepted'
Copy-Item -LiteralPath "$PlayerDirectory\PotPlayerMini64.exe" -Destination $folder
New-VersionFixture PotPlayer.dll Street 1.7.24001.0 x64 library
Copy-Item -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
[IO.File]::WriteAllLines("$folder\PotPlayerMini64.ini",@('[Settings]','VideoRen2=1'),[Text.Encoding]::Unicode)
$manifest=[pscustomobject]@{Product='Studio';Edition='Full';Version='0.3.3'}
$r=Get-PlayerCompatibility $folder $manifest
Check ($r.Version -eq '1.7.24001.0' -and $r.CoreReady -and $r.StudioInstallable -and !$r.StudioReady) 'New PotPlayer build or pending renderer blocked installation'
Check (($r.Checks|Where-Object Id -eq Version).Status -eq 'Warn') 'Untested player presented as verified'
Check (!$r.CanRepairRenderer) 'Unknown version must not offer automatic renderer writing'
Assert-StudioPlayer $folder
New-VersionFixture PotPlayer.dll Street 1.7.24001.0 x86 library
Copy-Item -Force -LiteralPath "$folder\PotPlayer.dll" -Destination "$folder\PotPlayer64.dll"
Check (!(Get-PlayerCompatibility $folder $manifest).CoreReady) '32-bit PotPlayer DLL accepted'
"PASS player identities and unverified build classification"
