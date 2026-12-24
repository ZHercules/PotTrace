param([Parameter(Mandatory=$true)][string]$PotPlayerPath,[switch]$RemoveHistory,$CleanupApproval)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Language.ps1"
$PotPlayerPath=[IO.Path]::GetFullPath($PotPlayerPath).TrimEnd('\')
$pluginDir=Join-Path $PotPlayerPath 'Extension\Playback\Statistics'
$recordPath=Join-Path $pluginDir 'pottrace-install.json'
if(-not (Test-Path -LiteralPath $recordPath)){throw (Get-SetupText '此目录没有 PotTrace 安装登记；未删除任何文件。')}
if([IO.File]::GetAttributes($recordPath) -band [IO.FileAttributes]::ReparsePoint){throw '[Record] Redirected installation record'}
$record=Get-Content -LiteralPath $recordPath -Raw -Encoding UTF8 | ConvertFrom-Json
$root=[IO.Path]::GetFullPath($record.InstallRoot).TrimEnd('\')
. "$PSScriptRoot\Components.ps1"
Assert-NoRedirect $recordPath
if($record.Player -and $record.Player -ne $PotPlayerPath){throw '[Record] Player identity mismatch'}
Assert-Closed $PotPlayerPath $root
Assert-SetupIdle $PotPlayerPath potplayer
Assert-NoRedirect $pluginDir
Assert-OwnedApps $record $root
Assert-StudioOwnership $PotPlayerPath $record $false
$allowed=@('PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as','pottrace-bridge.ini')
if($record.Collector){
 . "$PSScriptRoot\CollectorConfig.ps1"
 $allowed+=@('PotTrace.Collector.ax','pottrace-collector.ini')
 $playerIni=Join-Path $PotPlayerPath 'PotPlayerMini64.ini'
 $ax=Join-Path $pluginDir 'PotTrace.Collector.ax'
 if($record.RegistryBackend){
  $playerProfileKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayerMini64',$true)
  if(-not $playerProfileKey){throw (Get-SetupText '当前用户的播放器配置不存在。')}
  Assert-RegistryCollectorList $playerProfileKey $ax ([bool]$record.StudioFeed)
 }else{
  $before=Read-PlayerIni $playerIni
  $after=Remove-CollectorOverride $before $ax ([bool]$record.HadTerminator) ([bool]$record.StudioFeed)
 }
}
$targets=@()
if($record.Components -contains 'Beauty'){
 $targets+=@((Get-StudioPaths $PotPlayerPath).Values)
 $log=Get-StudioLog $PotPlayerPath
 if($log){$targets+=$log}
}
foreach($name in $record.PluginFiles){if($allowed -notcontains $name){throw (Get-SetupText '安装登记中的插件路径不合法。')};$targets+=Join-Path $pluginDir $name}
foreach($path in $record.AppFiles){$resolved=[IO.Path]::GetFullPath($path);if(-not $resolved.StartsWith($root+'\versions\',[StringComparison]::OrdinalIgnoreCase)){throw (Get-SetupText '安装登记中的程序路径超出自有目录。')};$targets+=$resolved}
$shortcut=Join-Path $root '播放统计.lnk';if($record.Shortcut -ne $shortcut){throw (Get-SetupText '快捷方式路径校验失败。')};$targets+=$shortcut
if($record.MenuShortcut){
 $menuLink=Get-PotMenuPath
 if($record.MenuShortcut -ne $menuLink){throw (Get-SetupText '开始菜单快捷方式路径校验失败。')}
 if(Test-Path -LiteralPath $menuLink){
  $menuTarget=(New-Object -ComObject WScript.Shell).CreateShortcut($menuLink).TargetPath
  if($record.AppFiles -contains $menuTarget){$targets+=$menuLink}
 }
}
if($RemoveHistory){
 $owner=Get-PotCleanupOwner $PotPlayerPath $record
 if(!$owner){throw '[Data] Registration mismatch'}
 $data=[IO.Path]::GetFullPath($record.DataRoot).TrimEnd('\')
 $registration=(Get-FileHash -LiteralPath $recordPath).Hash
 $cleanup=Assert-SetupCleanup $data $owner -Registration $registration -Approval $CleanupApproval -PassThru
 # Environment restore uses settings and capture-policy. Stage data only after it returns.
}
# Stage using sibling names. A locked file must not leave a partial uninstall.
$suffix='.uninstall-'+[guid]::NewGuid().ToString('N')
$staged=@{}
$filterRemoved=$false
$reverted=$true
$setupChange=Start-SetupChange $PotPlayerPath potplayer Uninstall $suffix.Substring($suffix.Length-32)
try{
 Set-SetupStep $setupChange Switch
 foreach($target in @($targets)+@($recordPath)){
  if(![IO.File]::Exists($target)){continue}
  if([IO.File]::GetAttributes($target) -band [IO.FileAttributes]::ReparsePoint){throw (Get-SetupText '拒绝移除重定向文件 {0}' $target)}
  [IO.File]::Move($target,$target+$suffix)
  $staged[$target]=$target+$suffix
 }
 Set-SetupStep $setupChange Profile
 if($record.RegistryBackend){Remove-RegistryCollectorList $playerProfileKey $ax ([bool]$record.StudioFeed)}
 elseif($record.Collector){Save-PlayerIni $playerIni $before $after}
 $filterRemoved=[bool]$record.Collector
 $restored=$false
 if($record.Collector -and [IO.File]::Exists((Get-EnvironmentBackup $record.DataRoot))){
  if($record.Player -ne $PotPlayerPath){throw 'Player identity changed'}
  $backend=if($record.RegistryBackend){'Registry'}else{'INI'}
  Invoke-SetupEnvironment -Player $PotPlayerPath -Data $record.DataRoot -Backend $backend -Restore
  $restored=$true
 }
 if($RemoveHistory){
  $registration=(Get-FileHash -LiteralPath $staged[$recordPath]).Hash
  $verified=Assert-SetupCleanup $data $owner -Registration $registration -Approval $cleanup -Restored:$restored -PassThru
  foreach($target in $verified.Files+@("$data\pottrace-owner.json")){
   [IO.File]::Move($target,$target+$suffix)
   $staged[$target]=$target+$suffix
  }
 }
}catch{
 $reason=$_
 foreach($target in $staged.Keys){
  try{[IO.File]::Move($staged[$target],$target)}catch{$reverted=$false;Write-Warning (Get-SetupText '请检查残留的恢复文件 {0}' $($staged[$target]))}
 }
 if($filterRemoved){
  if($record.RegistryBackend){New-RegistryCollectorList $playerProfileKey $ax ([bool]$record.StudioFeed)}
  else{
   $current=Read-PlayerIni $playerIni
   $restore=if($current -ceq $after){$before}else{Add-CollectorOverride $current $ax ([bool]$record.StudioFeed)}
   Save-PlayerIni $playerIni $current $restore
  }
 }
 if($reverted){Complete-SetupChange $setupChange}
 throw $reason
}finally{if($playerProfileKey){$playerProfileKey.Dispose()}}
Set-SetupStep $setupChange Commit
foreach($temp in $staged.Values){
 try{Remove-Item -LiteralPath $temp -Force}catch{Write-Warning (Get-SetupText '卸载已完成，清理残留文件失败 {0}' $temp)}
}
Complete-SetupChange $setupChange
Write-Output $(if($RemoveHistory){(Get-SetupText 'PotTrace 已卸载，并移除指定数据文件。')}else{(Get-SetupText 'PotTrace 已卸载；播放历史和设置已保留。')})
