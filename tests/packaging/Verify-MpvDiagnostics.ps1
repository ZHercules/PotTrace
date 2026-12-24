# Exercise the package in a disposable directory. No media or existing profiles.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$MpvDirectory,[string]$AssetDirectory)
$ErrorActionPreference='Stop'
function Assert-Check($ok,$why){if(!$ok){throw $why}}
$repo=Split-Path (Split-Path $PSScriptRoot)
$case=Join-Path $repo ('out\mpv-check-'+[guid]::NewGuid().ToString('N'))
$dest="$case\private target"
$source="$case\private source"
[void][IO.Directory]::CreateDirectory($source)
Copy-Item -LiteralPath "$MpvDirectory\mpv.exe" -Destination $source
$original=(Get-FileHash -LiteralPath "$source\mpv.exe").Hash
$info=Get-Content -LiteralPath "$Package\manifest.json" -Encoding UTF8 -Raw|ConvertFrom-Json
$manage="$Package\Manage.ps1"
Assert-Check (Test-Path -LiteralPath $manage) 'mpv requires a compatibility manager'
function Inspect([string]$path){
 $report="$case\$([guid]::NewGuid().ToString('N')).json"
 & $manage -Action Diagnose -MpvDirectory $path -AssetDirectory $AssetDirectory -ReportPath $report -Language en-US|Out-Null
 $raw=Get-Content -LiteralPath $report -Raw -Encoding UTF8
 Assert-Check ($raw -notmatch '(?i)private target|private source|secret|[a-z]:\\|Token|mpv\.id|/users/') 'report leak'
 $raw|ConvertFrom-Json
}
function Repair([string]$action='Repair'){
 & $manage -Action $action -MpvDirectory $dest -AssetDirectory $AssetDirectory|Out-Null
}
function Rejected([scriptblock]$command){
 $failed=$false
 try{& $command|Out-Null}catch{$failed=$true}
 Assert-Check $failed 'unsafe modification allowed'
}
$bad=Inspect $case
Assert-Check (!$bad.CoreReady -and !$bad.CanFix) 'missing executable'
$pre=Inspect $source
Assert-Check ($pre.CoreReady -and $pre.VersionAction -eq 'Install' -and !$pre.CanFix) 'preflight'
Assert-Check ($pre.Checks.Id -contains 'System' -and $pre.Checks.Id -contains 'Runtime' -and $pre.Checks.Id -contains 'Connection') 'missing core checks'
Assert-Check (@(Get-ChildItem -LiteralPath $source -Force).Count -eq 1) 'preflight wrote files'
Rejected {& $manage -Action Repair -MpvDirectory $source}
& "$Package\Install.ps1" -MpvDirectory $source -Destination $dest -AssetDirectory $AssetDirectory -AcceptMetrics|Out-Null
Assert-Check (((Get-ChildItem -LiteralPath "$dest\Data" -Force).Name | Sort-Object) -join ',' -eq 'capture-policy.json,pottrace-owner.json') 'diagnostic wrote history'
$id=[IO.File]::ReadAllText("$dest\app\mpv.id")
Rejected {& "$Package\Install.ps1" -MpvDirectory $source -Destination $dest -AssetDirectory $AssetDirectory -AcceptMetrics}
Assert-Check ([IO.File]::ReadAllText("$dest\app\mpv.id") -eq $id) 'setup replaced an existing destination'
$history="$dest\Data\pottrace.db"
[IO.File]::WriteAllText($history,'secret fixture')
$ok=Inspect $dest
Assert-Check ($ok.CoreReady -and $ok.VersionAction -eq 'Same' -and !$ok.CanFix -and !$ok.CanUndo) 'postflight'
if($info.Product -eq 'Studio'){
 $scriptFile="$dest\app\prerender\StudioFrames.py"
 $originalScript=(Get-FileHash -LiteralPath $scriptFile).Hash
 [IO.File]::Delete($scriptFile)
 $missingScript=Inspect $dest
 Assert-Check ($missingScript.CoreReady -and !$missingScript.StudioReady -and $missingScript.CanFix) 'private runtime damage not isolated'
 & $manage -Action Repair -MpvDirectory $dest | Out-Null
 Assert-Check ((Get-FileHash -LiteralPath $scriptFile).Hash -eq $originalScript) 'private runtime did not repair from package'
 Repair Undo
 Assert-Check (!(Test-Path -LiteralPath $scriptFile)) 'private runtime undo did not restore missing state'
 [IO.File]::Copy("$Package\payload\app\prerender\StudioFrames.py",$scriptFile)
}
$plugin="$dest\portable_config\scripts\PotTrace.dll"
$config="$dest\portable_config\mpv.conf"
$other="$dest\portable_config\input.conf"
[IO.File]::WriteAllText($other,'secret')
$bytes=[IO.File]::ReadAllBytes($plugin)
[IO.File]::Delete($plugin)
$profile="`r`n[quiet]`r`nvolume=10`r`n"
[IO.File]::WriteAllText($config,"# secret comment`r`nvolume=35`r`nno-load-scripts # no-load-scripts`r`nvo=gpu`r`n"+$profile)
$before=(Get-FileHash -LiteralPath $config).Hash
$broken=Inspect $dest
Assert-Check (!$broken.CoreReady -and $broken.CanFix -and $broken.Checks.Id -contains 'Plugin') 'did not detect missing plugin'
if($info.Product -eq 'Studio'){
 Assert-Check (!$broken.StudioReady -and $broken.Checks.Id -contains 'Renderer' -and $broken.Checks.Id -contains 'GPU') 'missing studio checks'
}
# The plugin should be rolled back if the later configuration replacement fails.
$lock=[IO.File]::Open($config,'Open','Read','Read')
try{Rejected {Repair}}finally{$lock.Dispose()}
Assert-Check (!(Test-Path -LiteralPath $plugin) -and (Get-FileHash -LiteralPath $config).Hash -eq $before -and
 !(Test-Path -LiteralPath "$dest\app\mpv-repair.json")) 'partial repair committed'
Repair
$fixed=Inspect $dest
Assert-Check ($fixed.CoreReady -and !$fixed.CanFix -and $fixed.CanUndo) 'not repaired'
$text=[IO.File]::ReadAllText($config)
Assert-Check ($text.Contains('volume=35') -and $text.Contains('# secret comment') -and $text -notmatch 'load-scripts=no') 'configuration not preserved'
Assert-Check ($text.Contains('load-scripts=yes # no-load-scripts') -and $text.EndsWith($profile)) 'comments or profile changed'
# A second repair must work without having to undo the first repair.
$asset=if($info.Product -eq 'Studio'){"$dest\app\models\libmediapipe.dll"}else{"$dest\app\PotTrace.dll"}
$digest=(Get-FileHash -LiteralPath $asset).Hash
[IO.File]::WriteAllText($asset,'bad asset')
$second=Inspect $dest
Assert-Check ($second.CanFix -and $second.CanUndo) 'unrelated damage blocked by an old repair'
if($info.Product -eq 'Studio'){Assert-Check (!$second.StudioReady -and $second.CoreReady) 'isolated studio damage'}
Repair
Assert-Check ((Get-FileHash -LiteralPath $asset).Hash -eq $digest) 'damaged component not restored'
Repair Undo
Assert-Check ([IO.File]::ReadAllText($asset) -eq 'bad asset' -and (Test-Path -LiteralPath $plugin)) 'undo did not restore only last repair'
[IO.File]::AppendAllText($config,"# changed`n")
Rejected {Repair Undo}
[IO.File]::WriteAllText($config,$text)
Repair Undo
Assert-Check (!(Test-Path -LiteralPath $plugin) -and (Get-FileHash -LiteralPath $config).Hash -eq $before) 'undo incomplete'
[IO.File]::WriteAllBytes($plugin,$bytes)
[IO.File]::WriteAllText($config,"include=secret.conf`nload-scripts=no")
Assert-Check ((Inspect $dest).Checks.Id -contains 'Overrides') 'missing include warning'
[IO.File]::WriteAllText($config,"load-scripts=no`nload-scripts=yes")
Rejected {Repair}
[IO.File]::WriteAllText("$dest\app\mpv.id",'invalid')
$unsafe=Inspect $dest
Assert-Check (!$unsafe.CanFix -and !$unsafe.CoreReady) 'invalid identity accepted'
Rejected {Repair}
Assert-Check ((Get-Content -LiteralPath $history -Raw) -eq 'secret fixture' -and [IO.File]::ReadAllText($other) -eq 'secret') 'private data changed'
Assert-Check ((Get-FileHash -LiteralPath "$source\mpv.exe").Hash -eq $original -and @(Get-ChildItem -LiteralPath $source -Force).Count -eq 1) 'original changed'
"PASS $($info.Product) $($info.Edition) checks, handshake, privacy, repair, undo and ownership"
