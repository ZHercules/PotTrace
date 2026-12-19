# Only temporary profiles. Exercise real files, including settings modified after setup.
param([switch]$Mpv)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$root=Join-Path $repo ('out\environment-'+[guid]::NewGuid().ToString('N'))
$data="$root\Data"
[void][IO.Directory]::CreateDirectory($data)
function Check($ok,$reason){if(!$ok){throw $reason}}
function Read-Json($file){Get-Content -LiteralPath "$data\$file.json" -Raw -Encoding UTF8|ConvertFrom-Json}
. "$repo\packaging\Language.ps1"
. "$repo\packaging\CommonDiagnostics.ps1"
if(!(Test-Path "$repo\packaging\Environment.ps1")){throw "Environment configuration unavailable"}
. "$repo\packaging\Environment.ps1"
$opts=@{Player=$root;Data=$data;Studio=$true;Backend='INI'}
if($Mpv){
 $opts.Backend='mpv'
 [void][IO.Directory]::CreateDirectory("$root\portable_config")
 $config="$root\portable_config\mpv.conf"
 $enc=[Text.UTF8Encoding]::new($false)
 $base=@('no-load-scripts # old','vo=gpu # old','volume=40','[example]','vo=null','') -join [Environment]::NewLine
}else{
 [void][IO.Directory]::CreateDirectory("$root\Extension\Playback\Statistics")
 $config="$root\PotPlayerMini64.ini"
 $enc=[Text.Encoding]::Unicode
 $base=(@('[Settings]','VideoRen2=1','Volume=40','[ExtensionSection]','PlaybackStatistics=Another.as','[ExtensionInfoList]','0=Another.as','0DN=1','1=','') -join [Environment]::NewLine)
}
[IO.File]::WriteAllText($config,$base,$enc)
[IO.File]::WriteAllText("$data\settings.json",'{"Mode":0,"Enabled":false,"Theme":"Light","HotKey":72}')
[IO.File]::WriteAllText("$data\capture-policy.json",'{"Enabled":false,"RecordingPaused":true,"Revision":4}')
Invoke-SetupEnvironment @opts
$on=Read-Json capture-policy
Check ($on.Enabled -and !$on.RecordingPaused -and $on.Revision -gt 4 -and (Read-Json settings).Mode -eq 1) 'Detailed tracking missing'
$text=[IO.File]::ReadAllText($config)
if($Mpv){Check ($text.Contains('load-scripts=yes # old') -and $text.Contains('vo=gpu-next') -and $text.Contains('gpu-api=d3d11') -and $text.Contains('vo=null')) 'mpv global section'}
else{Check ($text.Contains('VideoRen2=15') -and $text.Contains('PlaybackStatistics=PlaybackStatistics - PotTrace.as') -and $text.Contains('1DN=1')) 'Missing PotPlayer selection'}
[IO.File]::WriteAllText($config,$text.Replace('40','45'),$enc)
$pref=Read-Json settings
$pref.HotKey=80
[IO.File]::WriteAllText("$data\settings.json",($pref|ConvertTo-Json))
Invoke-SetupEnvironment @opts
Invoke-SetupEnvironment @opts -Restore
Check ([IO.File]::ReadAllText($config) -ceq $base.Replace('40','45')) 'Restore overwrote unrelated changes or lost profile'
$off=Read-Json capture-policy
$p=Read-Json settings
Check (!$off.Enabled -and $off.RecordingPaused -and $off.Revision -gt $on.Revision -and $p.Mode -eq 0 -and $p.HotKey -eq 80 -and $p.Theme -eq 'Light') 'Lost preferences or tracking state'
[IO.File]::Delete("$data\settings.json")
[IO.File]::Delete("$data\capture-policy.json")
Invoke-SetupEnvironment @opts
Invoke-SetupEnvironment @opts -Restore
Check (!(Test-Path "$data\settings.json") -and !(Test-Path "$data\capture-policy.json")) 'Missing preferences not restored'
if($Mpv){
 [IO.File]::Delete($config)
 Invoke-SetupEnvironment @opts
 Invoke-SetupEnvironment @opts -Restore
 Check (!(Test-Path $config)) 'Originally missing profile should remain missing'
 [IO.File]::WriteAllText($config,'volume=84',$enc)
 Invoke-SetupEnvironment @opts
 Invoke-SetupEnvironment @opts -Restore
 Check ([IO.File]::ReadAllText($config) -ceq 'volume=84') 'Changed original line ending'
}else{
 Invoke-SetupEnvironment @opts -Legacy $true
 Check (![IO.File]::ReadAllText($config).Contains('VideoRen2=')) 'Unexpected EVR override'
 Invoke-SetupEnvironment -Player $root -Data $data -Backend INI -Restore
 Check ([IO.File]::ReadAllText($config) -ceq $base.Replace('40','45')) 'Restore must remember the EVR target'
}
# Fail after the renderer edit, before the policy commit. All original
# bytes (including the disabled preference) must survive the transaction.
$initial=[IO.File]::ReadAllText($config)
[IO.File]::WriteAllText("$data\settings.json",'{"Enabled":false}')
$locked=[IO.File]::Open("$data\settings.json",'Open','Read','Read')
$failed=$false
try{Invoke-SetupEnvironment @opts}catch{$failed=$true}finally{$locked.Dispose()}
Check ($failed -and [IO.File]::ReadAllText($config) -ceq $initial -and !(Read-Json settings).Enabled) 'Partial setup survived write failure'
Check (!(Test-Path "$data\pottrace-environment.json") -and !(Test-Path "$data\capture-policy.json")) 'Failed setup left state behind'
Invoke-SetupEnvironment @opts
$active=[IO.File]::ReadAllText($config)
$locked=[IO.File]::Open("$data\pottrace-environment.json",'Open','Read','Read')
$failed=$false
try{Invoke-SetupEnvironment @opts -Restore}catch{$failed=$true}finally{$locked.Dispose()}
Check ($failed -and [IO.File]::ReadAllText($config) -ceq $active -and (Read-Json settings).Enabled -and (Read-Json capture-policy).Enabled) 'Partial restore survived locked backup'
Invoke-SetupEnvironment @opts -Restore
Check ([IO.File]::ReadAllText($config) -ceq $initial -and !(Read-Json settings).Enabled) 'Recovery after failed restore'
"PASS $($opts.Backend) setup, repeat, restore and preservation"
