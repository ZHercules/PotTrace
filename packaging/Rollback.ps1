param([Parameter(Mandatory)][string]$PotPlayerPath)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Components.ps1"
. "$PSScriptRoot\CollectorConfig.ps1"
$player=[IO.Path]::GetFullPath($PotPlayerPath).TrimEnd('\')
$plugin="$player\Extension\Playback\Statistics"
$state=Get-Content -LiteralPath "$plugin\pottrace-install.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$root=[IO.Path]::GetFullPath($state.InstallRoot).TrimEnd('\')
if(!$state.Rollback -or !$state.Collector -or $state.Player -ne $player -or [IO.Path]::GetDirectoryName($state.ActiveDirectory) -ne "$root\versions"){throw (Get-SetupText '没有可用于此播放器的上一版安装。')}
Assert-Closed $player $root
Assert-SetupIdle $player potplayer
Assert-OwnedApps $state $root
$folder="$($state.ActiveDirectory)\rollback"
Assert-NoRedirect $folder
$hashes=$state.Rollback
Assert-Digest "$folder\pottrace-install.json" $hashes.'pottrace-install.json'
$prior=Get-Content -LiteralPath "$folder\pottrace-install.json" -Raw -Encoding UTF8 | ConvertFrom-Json
if(!$prior.Collector -or $prior.InstallRoot -ne $root -or $prior.DataRoot -ne $state.DataRoot -or
   [bool]$prior.RegistryBackend -ne [bool]$state.RegistryBackend -or ($prior.Player -and $prior.Player -ne $player)){throw (Get-SetupText '历史版本配置不匹配。')}
Assert-OwnedApps $prior $root
Assert-HistoryCompatibility $state.DataRoot $prior.ActiveDirectory
$owned=@{}
foreach($file in $state.AppFiles){$owned[$file]=$true}
foreach($file in $prior.AppFiles){
 if(!$owned[$file] -or ![IO.File]::Exists($file)){throw (Get-SetupText '上一版程序文件不完整，无法回退。')}
}
if([IO.Path]::GetDirectoryName($prior.ActiveDirectory) -ne "$root\versions" -or
   $prior.ActiveDirectory -eq $state.ActiveDirectory -or "$($prior.ActiveDirectory)\PotTrace.exe" -notin $prior.AppFiles){throw '[Rollback] Invalid previous host'}
if($state.PreviousAppDigest -and (Get-SetupAppDigest $prior) -cne $state.PreviousAppDigest){throw '[Rollback] Previous host changed'}
if($prior.HistoryProbe){
 if(!$state.PreviousAppDigest){throw '[Rollback] Missing previous host digest'}
 Assert-SetupHistory $prior.ActiveDirectory $state.DataRoot
}
$ax="$plugin\PotTrace.Collector.ax"
if($state.RegistryBackend){
 $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayerMini64')
 try{Assert-RegistryCollectorList $key $ax}finally{if($key){$key.Dispose()}}
}else{
 $profileText=Read-PlayerIni "$player\PotPlayerMini64.ini"
 $null=Remove-CollectorOverride $profileText $ax ([bool]$state.HadTerminator)
}
$beauty=$prior.Components -contains 'Beauty'
$currentBeauty=$state.Components -contains 'Beauty'
if($beauty){Assert-StudioPlayer $player}
Assert-StudioOwnership $player $state $beauty
$paths=Get-ActivationPaths $player $root ($beauty -or $currentBeauty) ([bool]$state.MenuShortcut)
if($currentBeauty -and (Get-StudioLog $player)){$paths['ReShade.log']="$player\ReShade.log"}
if($state.MenuShortcut -and (Test-Path -LiteralPath $paths['menu.lnk'])){
 $target=(New-Object -ComObject WScript.Shell).CreateShortcut($paths['menu.lnk']).TargetPath
 if(!$owned[$target]){throw (Get-SetupText '开始菜单快捷方式已更改。')}
}
$now=Read-Activation $paths
$next=@{}
foreach($name in $paths.Keys){
 if($hashes.$name){
  Assert-Digest "$folder\$name" $hashes.$name
  $next[$name]=[IO.File]::ReadAllBytes("$folder\$name")
 }elseif($name -notin $studioNames -and $name -notin 'menu.lnk','ReShade.log'){throw (Get-SetupText '缺少回退文件 {0}' $name)}
}
if($beauty){
 foreach($name in $studioNames){if(!$next[$name]){throw (Get-SetupText '缺少组件备份 {0}' $name)}}
}
$setupChange=Start-SetupChange $player potplayer Rollback $state.ActiveDirectory.Substring($state.ActiveDirectory.Length-32)
try{
 Set-SetupStep $setupChange Switch
 Restore-Activation $paths $next
 if($next['menu.lnk']){
  $link=Get-PotMenuShortcut $prior
  if($link.Hotkey){Save-SetupShortcut $link}
 }
}
catch{
 $reason=$_
 Restore-Activation $paths $now
 Complete-SetupChange $setupChange
 throw $reason
}
Set-SetupStep $setupChange Commit
foreach($file in $state.AppFiles){
 if($file.StartsWith($state.ActiveDirectory+'\',[StringComparison]::OrdinalIgnoreCase)){
  try{[IO.File]::Delete($file)}catch{Write-Warning (Get-SetupText '请检查停用的文件 {0}' $file)}
 }
}
Complete-SetupChange $setupChange
Write-Output (Get-SetupText '已恢复 PotTrace {0} {1} {2}，当前统计数据和设置保持不变。' $($prior.Version) $($prior.Product) $($prior.Edition))
