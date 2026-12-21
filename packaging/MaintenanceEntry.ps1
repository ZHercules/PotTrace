# Extract a verified Update or Upgrade to its own directory. CLI defaults to preview.
[CmdletBinding()]
param([string]$PlayerDirectory,[string[]]$Components,[string]$AssetDirectory,
      [switch]$Interactive,[switch]$Rollback,[switch]$Uninstall,[switch]$Preview,[switch]$Apply,[switch]$Download,[switch]$AcceptMetrics,
      [ValidateSet('auto','en-US','zh-CN')][string]$Language='auto')
$ErrorActionPreference='Stop'
if(($Preview -and $Apply) -or ($Rollback -and $Uninstall) -or (($Rollback -or $Uninstall) -and ($Download -or $Components))){throw 'Choose one operation'}
$previewOnly=$Preview -or (!$Interactive -and !$Apply)
. "$PSScriptRoot\Language.ps1"
. "$PSScriptRoot\SetupUI.ps1"
Set-SetupLanguage $Language
$index=[IO.File]::ReadAllText("$PSScriptRoot\maintenance.json")|ConvertFrom-Json
$portable=Test-Path -LiteralPath "$PSScriptRoot\MpvDiagnostics.ps1"
if($portable){. "$PSScriptRoot\MpvDiagnostics.ps1";$backend='mpv';$exe='mpv.exe'}
else{. "$PSScriptRoot\Components.ps1";$backend='potplayer';$exe='PotPlayerMini64.exe'}
if(!$PlayerDirectory -and $Interactive){
 Add-Type -AssemblyName PresentationFramework
 $picker=New-Object Microsoft.Win32.OpenFileDialog
 $picker.Filter="$exe|$exe"
 if(!$picker.ShowDialog()){return}
 $PlayerDirectory=[IO.Path]::GetDirectoryName($picker.FileName)
}
if(!$PlayerDirectory){throw '[Player] Choose an installed player using -PlayerDirectory'}
$player=[IO.Path]::GetFullPath($PlayerDirectory).TrimEnd('\')
if($player -notmatch '^[A-Z]:\\[^:]+' -or $player.Substring(2).Contains(':')){throw '[Player] Local directories only'}
Assert-NoRedirect "$player\$exe"
Assert-SetupIdle $player $backend
if(![IO.File]::Exists("$player\$exe")){throw '[Player] Missing executable'}
if($portable){
 $owner=Get-MpvOwner $player -RequireClosed:(!$previewOnly)
 $state=$owner.State
 $app="$player\app"
 $data="$player\Data"
 $record="$app\installation.json"
}else{
 $plugin="$player\Extension\Playback\Statistics"
 $record="$plugin\pottrace-install.json"
 Assert-NoRedirect $record
 $state=[IO.File]::ReadAllText($record)|ConvertFrom-Json
 $app=$state.ActiveDirectory
 $data=$state.DataRoot
 if(!$state.Collector -or $state.Player -ne $player -or [IO.Path]::GetDirectoryName($app) -ne "$($state.InstallRoot)\versions" -or
    "$app\PotTrace.exe" -notin $state.AppFiles){throw '[Record] Unverified PotPlayer installation'}
 Assert-OwnedApps $state $state.InstallRoot
 if(!$previewOnly){Assert-Closed $player $state.InstallRoot}
}
Assert-NoRedirect "$app\PotTrace.exe"
$before=(Get-FileHash -LiteralPath $record).Hash
if($Rollback -or $Uninstall){
 $action=if($Rollback){'Rollback'}else{'Uninstall'}
 $request=@{Player=$player;State=$state;Data=$data}
 if($Rollback){
  if($portable){
   $null=Assert-MpvSnapshot "$player\.pottrace-previous" $owner.Id
   $prior=Read-MpvState "$player\.pottrace-previous"
  }else{
   $saved="$app\rollback\pottrace-install.json"
   Assert-NoRedirect $saved
   if(!$state.Rollback.'pottrace-install.json'){throw '[Rollback] No prior installation'}
   Assert-Digest $saved $state.Rollback.'pottrace-install.json'
   $prior=[IO.File]::ReadAllText($saved)|ConvertFrom-Json
  }
  $request.Title=Get-SetupCaption '回退上一版' 'Restore previous installation'
  $request.Rollback=$true
  $request.Note="→ v$($prior.Version)   $($prior.Product) $($prior.Edition)   $($prior.Components -join ' · ')"
 }else{
  $request.Title=Get-SetupCaption '卸载 PotTrace' 'Uninstall PotTrace'
  $request.Uninstall=$true
  $request.Owner=if($portable){$owner.Id}else{$state.DataOwner}
 }
 if($previewOnly){
  return [pscustomobject]@{Player=$backend;Action=$action;Version=$state.Version;Components=$state.Components
   ToVersion=$prior.Version;ToProduct=$prior.Product;KeepData=$true}
 }
 $clear=$false
 if($Interactive){
  $answer=Show-SetupReview @request
  if(!$answer){return}
  $clear=[bool]$answer.DeleteData
 }
 if((Get-FileHash -LiteralPath $record).Hash -ne $before){throw '[Record] Installation changed. Preview again.'}
 if($portable){Invoke-MpvMaintenance -Player $player -Action $action -DeleteData:$clear}
 elseif($Rollback){& "$PSScriptRoot\Rollback.ps1" -PotPlayerPath $player}
 else{& "$PSScriptRoot\Uninstall.ps1" -PotPlayerPath $player -RemoveHistory:$clear}
 return
}
if(!$state.Variant){
 # Legacy releases have no Variant field. Identify the actual apphost, not the running OS.
 $hostDigest=(Get-FileHash -LiteralPath "$app\PotTrace.exe").Hash
 $variant=switch($hostDigest){
  '26D2A26B6796FA274708E851E621B555E7FE0109BDD98BB4668B6AA34664C356' {'win11'}
  'C5EAAA735989E10DA30A0719144F8F8B2F877E3F369BBA235F46B2384B1F4964' {'win11'}
  'F23C1573886E96AC7662E0ADA349D6645BD6DD3772EF25AA2664F21F2050F2E6' {'win10'}
  '8D90D20EC317BB4401C3330F6CE9649FD1CA36F5382641A442BE067C303B3A24' {'win11'}
  default {throw '[Build] Unknown legacy apphost. Use a verified complete package.'}
 }
 $state|Add-Member NoteProperty Variant $variant -Force
}
if($Interactive -and $index.PackageKind -eq 'Upgrade'){
 $Components=Show-UpgradeSelection
 if(!$Components){return}
 $AcceptMetrics='Face' -in $Components
}
$target=Get-MaintenanceTarget $index $state $backend -Components $Components
$selection=$target.Components
if($Apply -and $index.PackageKind -eq 'Upgrade' -and 'Face' -in $selection -and !$AcceptMetrics){
 throw '[Metrics] Confirm MediaPipe usage and performance metrics using -AcceptMetrics.'
}
$cache=if($AssetDirectory){[IO.Path]::GetFullPath($AssetDirectory)}else{[IO.Path]::GetDirectoryName($PSScriptRoot)}
Assert-NoRedirect $cache
$groups=@{}
$items=New-Object 'Collections.Generic.List[object]'
$seen=@{}
$reused=0L
$required=0L
function Test-Member([string]$Path,$Item){
 Assert-NoRedirect $Path
 [IO.File]::Exists($Path) -and [IO.FileInfo]::new($Path).Length -eq $Item.Size -and (Get-FileHash -LiteralPath $Path).Hash -eq $Item.Sha256
}
function Add-MemberPlan($Item,[bool]$External){
 $key=[string]$Item.Path
 $group=[string]$Item.Group
 if($key -cnotmatch '^[\w ./-]+\z' -or $key -match '(^|/)([ .]|/)|[. ](/|$)|\.\.' -or $key.EndsWith('/') -or
    $Item.Sha256 -cnotmatch '^[a-f0-9]{64}\z' -or $Item.Size -lt 0 -or $Item.Size -gt 268435456 -or
    $group -cnotin 'beauty','body','person','face','sqlite','runtime','program','existing'){
  throw '[Manifest] Invalid file'
 }
 if($External -and $key.Contains('/')){throw '[Manifest] Invalid external resource'}
 $seen.Add("$External/$key",$true)
 $source=$null
 if($group -in 'beauty','body','person','face'){
  if($group -notin $selection){return}
  $name=[IO.Path]::GetFileName($key)
  if((Get-ResourceComponent $name) -ne $group){throw '[Manifest] Resource type mismatch'}
  $source=if($name -eq 'ReShade64.dll'){"$app\$name"}else{"$app\models\$name"}
  if(!(Test-Member $source $Item) -and (Test-Member "$cache\$name" $Item)){$source="$cache\$name"}
 }elseif($group -eq 'program'){
  $source="$PSScriptRoot\files\$($Item.Sha256)"
 }elseif($key.StartsWith('app/')){$source=Join-Path $app $key.Substring(4)}
 elseif($portable -and $key -eq 'portable_config/scripts/PotTrace.dll'){$source=Join-Path $player $key}
 elseif(!$portable -and $key.StartsWith('plugin/')){$source=Join-Path $plugin $key.Substring(7)}
 else{throw '[Manifest] Invalid reuse path'}
 $script:required+=$Item.Size
 if(Test-Member $source $Item){
  if($group -ne 'program'){$script:reused+=$Item.Size}
 }elseif($group -in 'program','existing'){
  throw "[Digest] Missing or changed $key. Repair from a matching installer."
 }else{
  $source=$null
  $asset=$index.Assets.$group
  if($asset.Name -cnotmatch "^pottrace-$group-[0-9a-f]{24}\.zip\z" -or $asset.Sha256 -cnotmatch '^[0-9a-f]{64}\z' -or
     $asset.Size -le 0 -or $asset.Size -gt 536870912){throw '[Manifest] Invalid dependency'}
  $groups[$group]=$asset
 }
 $items.Add([pscustomobject]@{File=$Item;Source=$source;External=$External})
}
foreach($file in $target.Target.Files){Add-MemberPlan $file $false}
foreach($file in $target.Target.External){Add-MemberPlan $file $true}
if($target.Product -eq 'Studio' -and $target.Edition -eq 'Lite' -and 'Beauty' -in $selection -and !$target.Target.External){
 throw '[Resources] This release has no offline dependencies. Use the Studio installer with its resource directory.'
}
$missing=@($groups.Values|Where-Object {!(Test-Member "$cache\$($_.Name)" $_)})
$bytes=0L
foreach($asset in $missing){$bytes+=$asset.Size}
$plan=[pscustomobject]@{Player=$backend;PackageKind=$target.PackageKind;From=$target.From;Version=$target.Version
 Product=$target.Product;Edition=$target.Edition;Components=$selection;ReusedBytes=$reused;StageBytes=$required
 DownloadBytes=$bytes;Missing=@($missing|ForEach-Object {$_.Name})}
if($previewOnly){return $plan}
if($Interactive){
 $summary="v$($target.From) → v$($target.Version)    $($target.Product) $($target.Edition)"
 $size=Get-SetupCaption '补充下载' 'Additional download'
 $note="$size   $([math]::Round($bytes/1MB,2)) MiB`n"+($plan.Missing -join "`n")
 if(!(Show-SetupReview -Player $player -State $state -Selection $selection -Title $summary -Note $note)){return}
 $Download=$true
}
if($missing -and !$Download){throw ('[Offline] '+($plan.Missing -join ', '))}
foreach($asset in $missing){
 $file="$cache\$($asset.Name)"
 if([IO.File]::Exists($file)){throw "[Digest] Corrupt file. Move it out of the cache before retrying: $file"}
 Receive-SetupResource $index.Version $asset $file
}
if($Interactive -and $missing -and !(Show-SetupReview -Player $player -State $state -Selection $selection -Title $summary -Note (Get-SetupCaption '资源已校验。确认切换程序？' 'Resources verified. Activate the changes?'))){return}
$workRoot=Join-Path $env:LOCALAPPDATA 'PotTrace\Maintenance'
Assert-NoRedirect $workRoot
$stage=Join-Path $workRoot ([Guid]::NewGuid().ToString('N'))
$payload=if($portable){"$stage\payload"}else{$stage}
$assets="$stage\resources"
if([IO.DriveInfo]::new([IO.Path]::GetPathRoot($stage)).AvailableFreeSpace -lt (2*$required+16MB)){throw '[Space] Insufficient staging space'}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archives=@{}
try{
 [void][IO.Directory]::CreateDirectory($stage)
 foreach($name in $groups.Keys){
  $asset=$groups[$name]
  $path=Join-Path $cache $asset.Name
  if(!(Test-Member $path $asset)){throw '[Digest] Invalid resource archive'}
  $archives[$name]=[IO.Compression.ZipFile]::OpenRead($path)
 }
 $files=foreach($entry in $items){
  $file=$entry.File
  $base=if($entry.External){$assets}else{$payload}
  $dest=[IO.Path]::GetFullPath((Join-Path $base $file.Path))
  if(!$dest.StartsWith($base+'\',[StringComparison]::OrdinalIgnoreCase)){throw '[Path] Invalid target'}
  [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
  if($entry.Source){[IO.File]::Copy($entry.Source,$dest)}
  else{
   # Extract only an explicitly indexed digest, never an archive path.
   $member=$archives[$file.Group].GetEntry($file.Sha256)
   if(!$member -or $member.Length -ne $file.Size){throw '[Digest] Invalid dependency size'}
   [IO.Compression.ZipFileExtensions]::ExtractToFile($member,$dest,$false)
  }
  if(!(Test-Member $dest $file)){throw "[Digest] $($file.Path)"}
  if(!$entry.External){@{Path=$file.Path;Sha256=$file.Sha256}}
 }
 $manifest=@{Version=$index.Version;Product=$target.Product;Edition=$target.Edition;Channel=$index.Channel;Variant=$index.Variant
   Components=$selection;Maintenance=$true;HistoryProbe=$target.Target.HistoryProbe;Files=@($files)}
 if($portable){$manifest.Player='mpv'}else{$manifest.CaptureBackend='DirectShow'}
 [IO.File]::WriteAllText("$stage\manifest.json",($manifest|ConvertTo-Json -Depth 6))
 if((Get-FileHash -LiteralPath $record).Hash -ne $before){throw '[Record] Selection changed. Preview again.'}
 if($portable){
  if((Get-MpvOwner $player -RequireClosed).Id -cne $owner.Id){throw '[Record] Player identity changed'}
  foreach($file in Get-ChildItem -LiteralPath $PSScriptRoot -File){
   if($file.Extension -in '.ps1','.cs','.xaml' -or $file.Name -eq 'Setup.en-US.json'){
    [IO.File]::Copy($file.FullName,"$stage\$($file.Name)")
   }
  }
  & "$stage\Manage.ps1" -Action Apply -MpvDirectory $player -Components $selection -AssetDirectory $assets -AcceptMetrics -Language $Language
 }else{
  & "$PSScriptRoot\Install.ps1" -PotPlayerPath $player -PackagePath $stage -InstallRoot $state.InstallRoot -DataRoot $data -Components $selection -AssetDirectory $assets
 }
}finally{
 foreach($archive in $archives.Values){$archive.Dispose()}
 if([IO.Directory]::Exists($stage)){
  Assert-NoRedirect $stage
  $folder=Get-Item -LiteralPath $stage -Force
  if($folder.Parent.FullName -eq $workRoot -and $folder.Name -match '^[0-9a-f]{32}$'){
   Remove-Item -LiteralPath $folder.FullName -Recurse -Force
  }
 }
}
