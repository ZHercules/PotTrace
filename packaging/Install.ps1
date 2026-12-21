param(
 [Parameter(Mandatory=$true)][string]$PotPlayerPath,
 [string]$PackagePath=$PSScriptRoot,
 [string]$InstallRoot=(Join-Path $env:LOCALAPPDATA 'Programs\PotTrace'),
 [string]$DataRoot=(Join-Path $env:LOCALAPPDATA 'PotTrace'),
 [string[]]$Components,
 [string]$AssetDirectory,
 [switch]$DownloadModels,
 [switch]$QuickShortcut,
 [switch]$ConfigureEnvironment,
 [switch]$Validate23172
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Language.ps1"
if(-not $PackagePath){$PackagePath=$PSScriptRoot}
$PotPlayerPath=[IO.Path]::GetFullPath($PotPlayerPath).TrimEnd('\')
$PackagePath=[IO.Path]::GetFullPath($PackagePath).TrimEnd('\')
$InstallRoot=[IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')
$DataRoot=[IO.Path]::GetFullPath($DataRoot).TrimEnd('\')
if(-not (Test-Path -LiteralPath (Join-Path $PotPlayerPath 'PotPlayerMini64.exe'))){throw (Get-SetupText '请选择包含 PotPlayerMini64.exe 的 64 位 PotPlayer 文件夹。')}
. "$PSScriptRoot\Components.ps1"
Assert-Closed $PotPlayerPath $InstallRoot
Assert-NoRedirect $InstallRoot
Assert-SetupIdle $PotPlayerPath potplayer
Assert-NoRedirect "$PotPlayerPath\Extension\Playback\Statistics"
$manifest=Get-Content -LiteralPath (Join-Path $PackagePath 'manifest.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if($manifest.Variant -eq 'win10'){Write-Warning (Get-SetupText 'Windows 10 兼容版。统计窗口和美颜面板未启用 CET 硬件堆栈保护。')}
if((Get-InstallVersionPlan $manifest.Version $null).Action -eq 'Invalid'){throw (Get-SetupText '[PotTraceVersion] 包版本无效。')}
$edition=if($null -eq $manifest.Edition){'Legacy'}else{[string]$manifest.Edition}
if($null -ne $manifest.Edition -and $edition -notin @('Lite','Full')){throw (Get-SetupText '无法识别安装包类型，请重新下载 Lite 或 Full。')}
$product=if($null -eq $manifest.Product){'Standard'}else{[string]$manifest.Product}
if(!$Components -and $product -eq 'Studio'){$Components=@('Beauty')}
$selection=@(Get-Selection $product $Components)
$beauty=$selection -contains 'Beauty'
$activeProduct=if($beauty){'Studio'}else{'Standard'}
if($AssetDirectory){$AssetDirectory=[IO.Path]::GetFullPath($AssetDirectory)}
$pluginNames=@('PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as')
$collector=$manifest.CaptureBackend -eq 'DirectShow'
if($beauty -and (!$collector -or $edition -eq 'Legacy')){throw (Get-SetupText 'Studio 需要正式采集器。')}
if($collector){
 . "$PSScriptRoot\CollectorConfig.ps1"
 $pluginNames+='PotTrace.Collector.ax'
 $playerIni=Join-Path $PotPlayerPath 'PotPlayerMini64.ini'
 $build=Get-PlayerBuild $PotPlayerPath
 $modern=$build.Modern
 $registryBackend=$modern -and -not [IO.File]::Exists($playerIni)
 if(!$build.Exact){Write-Warning (Get-SetupText '此构建未完成实播验收。安装后请验证本地影片统计和画面。')}
 if($Validate23172 -and (!$build.Exact -or $build.Version -ne '1.7.23172.0')){throw '[Version] 1.7.23172.0'}
 Assert-NoRedirect "$PotPlayerPath\PotPlayerMini64.exe"
 Assert-NoRedirect "$PotPlayerPath\PotPlayer64.dll"
 Assert-NoRedirect $playerIni
 if(Test-Path -LiteralPath $playerIni -PathType Container){throw (Get-SetupText '[Profile] PotPlayerMini64.ini 是目录，已停止安装。')}
 if($registryBackend){
  if(!(Test-RegisteredPlayer "$PotPlayerPath\PotPlayerMini64.exe")){throw (Get-SetupText '[Profile] 当前用户的 ProgramPath 与所选播放器不符。请选择已登记的安装目录。')}
 }else{
  $iniBefore=Read-PlayerIni $playerIni
  if([string]::IsNullOrWhiteSpace($iniBefore) -or $iniBefore.Contains([char]0)){throw (Get-SetupText '[Profile] 播放器 INI 为空或格式异常。')}
 }
}
if($beauty){Assert-StudioPlayer $PotPlayerPath}
$files=@($manifest.Files)
$expectedStudio=@()
if($product -eq 'Studio'){
 $expectedStudio=@($studioPayload | ForEach-Object {"studio/$_"})
 if($edition -eq 'Full'){
  $expectedStudio+=@(($modelFiles+@('ReShade64.dll')) | Where-Object {
   !$manifest.Maintenance -or (Get-ResourceComponent $_) -in $selection
  } | ForEach-Object {"studio/offline/$_"})
 }
 foreach($part in $expectedStudio){if($files.Path -cnotcontains $part){throw (Get-SetupText '缺少组件文件 {0}' $part)}}
}
$seen=@{}
if(($files.Path -contains 'plugin/PotTrace.Collector.ax') -ne $collector){throw (Get-SetupText '采集器清单与文件不匹配。')}
foreach($file in $files){
 $relative=[string]$file.Path
 if($seen[$relative] -or ($relative -cnotmatch '^(app|plugin)/[^\\:]+$' -and $relative -cnotin $expectedStudio) -or $relative.Contains('..') -or $relative -match '(^|/)\.?/|[ .](/|$)'){throw (Get-SetupText '包清单包含不允许的路径。')}
 $seen[$relative]=$true
 if($relative.StartsWith('plugin/') -and $pluginNames -notcontains $relative.Substring(7)){throw (Get-SetupText '包清单包含未知插件文件。')}
 $source=[IO.Path]::GetFullPath((Join-Path $PackagePath $relative))
 if(-not $source.StartsWith($PackagePath+'\',[StringComparison]::OrdinalIgnoreCase)){throw (Get-SetupText '包文件超出安装包目录。')}
 if((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $file.Sha256){throw (Get-SetupText '包文件校验失败：{0}' $relative)}
}
foreach($required in @('app/PotTrace.exe','plugin/PotTrace.Bridge.dll','plugin/PlaybackStatistics - PotTrace.as')){if($files.Path -notcontains $required){throw (Get-SetupText '包中缺少 {0}' $required)}}
if($edition -ne 'Legacy'){
 foreach($required in 'app/PotTrace.dll','app/PotTrace.runtimeconfig.json','app/PotTrace.deps.json'){
  if($files.Path -notcontains $required){throw (Get-SetupText '包中缺少 {0}' $required)}
 }
 foreach($runtimeFile in 'app/coreclr.dll','app/hostfxr.dll','app/PresentationFramework.dll'){
  if(($files.Path -contains $runtimeFile) -ne ($edition -eq 'Full')){throw (Get-SetupText '运行时文件与安装包类型不一致。')}
 }
 Assert-DesktopRuntime "$PackagePath\app" $edition
}
$pluginDir=Join-Path $PotPlayerPath 'Extension\Playback\Statistics'
$ownership=Join-Path $pluginDir 'pottrace-install.json'
Assert-NoRedirect $ownership
$previous=if(Test-Path -LiteralPath $ownership){Get-Content -LiteralPath $ownership -Raw -Encoding UTF8 | ConvertFrom-Json}else{$null}
$plan=Get-InstallVersionPlan $manifest.Version $previous
if($plan.Status -eq 'Warn'){Write-Warning "$($plan.Message) $($plan.Advice)"}else{Write-Output $plan.Message}
if($previous -and $previous.InstallRoot -ne $InstallRoot){throw (Get-SetupText '升级必须使用原程序目录；迁移前请先卸载。')}
if($previous -and $previous.DataRoot -ne $DataRoot){throw (Get-SetupText '升级必须沿用原数据目录。')}
if($previous -and $previous.Player -and $previous.Player -ne $PotPlayerPath){throw '[Record] Player mismatch'}
if($previous){Assert-OwnedApps $previous $InstallRoot}
$wasBeauty=$previous.Components -contains 'Beauty'
Assert-StudioOwnership $PotPlayerPath $previous $beauty
if($beauty){$null=Get-StudioLog $PotPlayerPath}
if($beauty -and !$wasBeauty -and (Test-Path -LiteralPath "$PotPlayerPath\ReShade.log")){throw (Get-SetupText '发现已有 ReShade.log，请先检查原图形组件。')}
$managedNames=$pluginNames+@('pottrace-bridge.ini')
if($collector){
 $managedNames+='pottrace-collector.ini'
 $ax=Join-Path $pluginDir 'PotTrace.Collector.ax'
 if([bool]$previous.RegistryBackend -ne [bool]$registryBackend -and $previous.Collector){throw (Get-SetupText '播放器配置方式已改变，请先检查原有安装。')}
 if($registryBackend){
  $playerProfileKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayerMini64',$true)
  if(-not $playerProfileKey){throw (Get-SetupText '无法访问播放器当前用户配置。')}
  if($previous.Collector){Assert-RegistryCollectorList $playerProfileKey $ax}
  elseif($playerProfileKey.GetSubKeyNames() -contains 'Override'){throw (Get-SetupText '已有外部滤镜配置，无法以空列表方式安装。')}
 }elseif($previous.Collector){
  $hadTerminator=[bool]$previous.HadTerminator
  $null=Remove-CollectorOverride $iniBefore $ax $hadTerminator
  $iniAfter=$iniBefore
 }else{
  $hadTerminator=@(Get-OverrideSections $iniBefore).Count -gt 0
  $iniAfter=Add-CollectorOverride $iniBefore $ax
 }
}elseif($previous.Collector){throw (Get-SetupText '请先卸载正式采集器再切换后端。')}
foreach($name in $managedNames){
 if((Test-Path -LiteralPath (Join-Path $pluginDir $name)) -and ($previous.PluginFiles -notcontains $name)){throw (Get-SetupText '发现未登记文件：{0}' $name)}
}
$menuLink=Join-Path ([Environment]::GetFolderPath('Programs')) 'PotTrace 播放统计.lnk'
$withMenu=$QuickShortcut -or ($previous -and $previous.MenuShortcut)
if($withMenu -and (Test-Path -LiteralPath $menuLink)){
 $menuTarget=(New-Object -ComObject WScript.Shell).CreateShortcut($menuLink).TargetPath
 if(-not $previous -or $previous.MenuShortcut -ne $menuLink -or $previous.AppFiles -notcontains $menuTarget){throw (Get-SetupText '开始菜单已有同名快捷方式，请先检查：{0}' $menuLink)}
}
$versionDir=[IO.Path]::GetFullPath((Join-Path $InstallRoot ('versions\'+$manifest.Version+'-'+[Guid]::NewGuid().ToString('N'))))
if(-not $versionDir.StartsWith($InstallRoot+'\versions\',[StringComparison]::OrdinalIgnoreCase)){throw (Get-SetupText '程序目录校验失败。')}
$paths=Get-ActivationPaths $PotPlayerPath $InstallRoot ($beauty -or $wasBeauty) $withMenu
if(!$collector){$paths.Remove('PotTrace.Collector.ax');$paths.Remove('pottrace-collector.ini')}
if($wasBeauty -and (Get-StudioLog $PotPlayerPath)){$paths['ReShade.log']="$PotPlayerPath\ReShade.log"}
$before=Read-Activation $paths
$shortcutPath=$paths['app.lnk']
if(!$previous -and $before['app.lnk']){throw (Get-SetupText '已有同名统计快捷方式，已保留。')}
$receiptPath=Join-Path $DataRoot 'pottrace-owner.json'
Assert-NoRedirect $receiptPath
$dataOwner=Get-SetupToken ("PotTrace|"+$PotPlayerPath.ToUpperInvariant()+'|'+$InstallRoot.ToUpperInvariant()+'|'+$DataRoot.ToUpperInvariant())
$createReceipt=![IO.File]::Exists($receiptPath) -and !@(Get-SetupDataFiles $DataRoot).Count
$receiptCreated=$false
$changed=$false
$setupChange=$null
$rollbackOK=$true
$iniChanged=$false
$registryChanged=$false
try{
 [void][IO.Directory]::CreateDirectory($versionDir)
 $studio="$PackagePath\studio"
 if($beauty){
  Install-Resources $studio $AssetDirectory $versionDir $selection $DownloadModels.IsPresent ($edition -eq 'Full')
  foreach($name in $studioPayload){
   if($name -like 'PotTrace.BeautyPreview.*' -or $name -eq 'ReShade-LICENSE.md' -or ($name -eq 'PotTrace.FaceHost.exe' -and $selection -contains 'Face')){
    [IO.File]::Copy("$studio\$name","$versionDir\$name")
   }
  }
 }
 foreach($file in $files | Where-Object { $_.Path.StartsWith('app/') }){
  $target=Join-Path $versionDir $file.Path.Substring(4)
  New-Item -ItemType Directory -Path (Split-Path $target -Parent) -Force | Out-Null
  Copy-Item -LiteralPath (Join-Path $PackagePath $file.Path) -Destination $target
  Assert-Digest $target $file.Sha256
 }
 $rollback=$null
 $previousDigest=$null
 $retired=@{}
 $priorFiles=@($previous.AppFiles)
 if($previous.Collector -and $collector -and $previous.Version -notmatch '^0\.[01]\.'){
  try{$previousDigest=Get-SetupAppDigest $previous}catch{Write-Warning '[Rollback] Cannot verify the previous host. No rollback point will be offered.'}
  if($previousDigest -and (!$previous.AppDigest -or $previousDigest -ceq $previous.AppDigest)){
   $snapshot=$before.Clone()
   try{$retired=Get-SupersededFiles $previous}catch{Write-Warning '[Rollback] Older files left in place because their origin or contents changed.'}
   if($retired.Count){
    $priorFiles=@($previous.AppFiles|Where-Object {!$retired.ContainsKey($_)})
    $prior=[Text.Encoding]::UTF8.GetString($before['pottrace-install.json']).TrimStart([char]0xfeff)|ConvertFrom-Json
    $prior.AppFiles=$priorFiles
    $prior.Rollback=$null
    $prior.PreviousAppDigest=$null
    $snapshot['pottrace-install.json']=[Text.Encoding]::UTF8.GetBytes(($prior|ConvertTo-Json -Depth 6))
   }
   $rollback=Save-Activation "$versionDir\rollback" $snapshot
  }elseif($previousDigest){Write-Warning '[Rollback] The previous installation changed. No rollback point will be offered.'}
 }
 $variant=if($manifest.Variant){$manifest.Variant}else{'win11'}
 $channel=if($manifest.Channel){$manifest.Channel}else{'dev'}
 $instance=@{Product=$activeProduct;PackageProduct=$product;Variant=$variant;Channel=$channel;Edition=$edition;Version=$manifest.Version;Components=$selection;Package=$PackagePath}
 if($beauty){$instance.StudioRenderer=if($modern){'D3D11'}else{'EVR'}}
 [IO.File]::WriteAllText("$versionDir\installation.json",($instance | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
 if($manifest.HistoryProbe -and $previous){Assert-SetupHistory $versionDir $DataRoot}
 $ownedApps=@(Get-ChildItem -LiteralPath $versionDir -Recurse -File | ForEach-Object {$_.FullName})
 Assert-Closed $PotPlayerPath $InstallRoot
 if($collector -and $registryBackend -and ([IO.File]::Exists($playerIni) -or !(Test-RegisteredPlayer "$PotPlayerPath\PotPlayerMini64.exe"))){throw (Get-SetupText '[Profile] 安装期间配置来源已改变。')}
 if($collector){
  $rechecked=Get-PlayerBuild $PotPlayerPath
  if($rechecked.Exe -ne $build.Exe -or $rechecked.Dll -ne $build.Dll){throw '[Version] Player changed during installation'}
 }
 if($beauty){Assert-StudioPlayer $PotPlayerPath}
 $current=Read-Activation $paths
 foreach($key in $paths.Keys){
  if(($null -eq $current[$key]) -ne ($null -eq $before[$key]) -or ($null -ne $before[$key] -and [Convert]::ToBase64String($current[$key]) -cne [Convert]::ToBase64String($before[$key]))){throw (Get-SetupText '安装期间文件已变化，请重新检查。')}
 }
 [void][IO.Directory]::CreateDirectory($pluginDir)
 [void][IO.Directory]::CreateDirectory($DataRoot)
 $setupChange=Start-SetupChange $PotPlayerPath potplayer Apply $versionDir.Substring($versionDir.Length-32)
 Set-SetupStep $setupChange Switch
 $changed=$true
 $studioHashes=@{}
 if($beauty){
  foreach($name in $studioNames){
   if($wasBeauty -and $name -eq 'ReShade.ini' -and $before[$name]){$studioHashes[$name]=$previous.StudioHashes.$name;continue}
   $from=if($name -eq 'ReShade64.dll'){"$versionDir\$name"}else{"$studio\$name"}
   [IO.File]::Copy($from,$paths[$name],$true)
   $studioHashes[$name]=(Get-FileHash -LiteralPath $paths[$name]).Hash
  }
 }elseif($wasBeauty){
  foreach($name in $studioNames){[IO.File]::Delete($paths[$name])}
  if($paths['ReShade.log']){[IO.File]::Delete($paths['ReShade.log'])}
 }
 foreach($name in $pluginNames){Copy-Item -LiteralPath (Join-Path $PackagePath ('plugin/'+$name)) -Destination (Join-Path $pluginDir $name)}
 if($beauty){[IO.File]::Copy("$studio\PlaybackStatistics - PotTrace.as","$pluginDir\PlaybackStatistics - PotTrace.as",$true)}
 $exe=Join-Path $versionDir 'PotTrace.exe'
 $backendLines=''
 if($collector){
  $backendLines="SourceMode=DirectShow`r`nCaptureBackend=Collector`r`n"
  if($modern -and $beauty){$backendLines+="StudioRenderer=D3D11`r`n"}
  if($beauty){$backendLines+="Studio=1`r`n"}
  $policyPath=Join-Path $DataRoot 'capture-policy.json'
  $diagnosticLine=if($Validate23172){"Diagnostics=1`r`n"}else{''}
  if($modern){$diagnosticLine+="ConfirmPlaybackPath=1`r`n"}
  if($registryBackend){$diagnosticLine+="ProfileBackend=Registry`r`n"}
  [IO.File]::WriteAllText((Join-Path $pluginDir 'pottrace-collector.ini'),"[PotTrace]`r`n${diagnosticLine}BridgePath=$pluginDir\PotTrace.Bridge.dll`r`nPolicyPath=$policyPath`r`nPlayerIni=$playerIni`r`n",[Text.Encoding]::Unicode)
 }
 [IO.File]::WriteAllText((Join-Path $pluginDir 'pottrace-bridge.ini'),"[PotTrace]`r`n${backendLines}HostPath=$exe`r`nDataDirectory=$DataRoot`r`nChannel=main`r`n",[Text.Encoding]::Unicode)
 $shell=New-Object -ComObject WScript.Shell;$link=$shell.CreateShortcut($shortcutPath);$link.TargetPath=$exe;$link.Arguments='--show --data-dir "'+$DataRoot+'"';if($collector){$link.Arguments+=' --collector'};$link.WorkingDirectory=$versionDir;$link.Save()
 if($withMenu){
  $menu=$shell.CreateShortcut($menuLink)
  $menu.TargetPath=$exe
  $menu.Arguments=$link.Arguments
  $menu.WorkingDirectory=$versionDir
  $menu.Hotkey='CTRL+ALT+SHIFT+H'
  $menu.Save()
 }
 $allApps=@($ownedApps);if($previous){$allApps+=$priorFiles}
 $record=@{Product=$activeProduct;PackageProduct=$product;Variant=$variant;Channel=$channel;HistoryProbe=[bool]$manifest.HistoryProbe;Components=$selection;Player=$PotPlayerPath;ActiveDirectory=$versionDir;StudioHashes=$studioHashes;Rollback=$rollback;Version=$manifest.Version;Edition=$edition;InstallRoot=$InstallRoot;DataRoot=$DataRoot;AppFiles=@($allApps|Select-Object -Unique);PluginFiles=$managedNames;Shortcut=$shortcutPath}
 if($rollback){$record.PreviousAppDigest=$previousDigest}
 if($collector -and $edition -ne 'Legacy'){$record.AppDigest=Get-SetupAppDigest $record}
 if($createReceipt){
  $handle=[IO.File]::Open($receiptPath,'CreateNew','Write','None')
  $receiptCreated=$true
  try{$bytes=[Text.Encoding]::UTF8.GetBytes((@{Owner=$dataOwner}|ConvertTo-Json));$handle.Write($bytes,0,$bytes.Length)}finally{$handle.Dispose()}
 }
 if([IO.File]::Exists($receiptPath) -and (Read-SetupReceipt $DataRoot) -eq $dataOwner){$record.DataOwner=$dataOwner}
 Set-SetupStep $setupChange Profile
 if($collector){
  if($modern -and $beauty){$record.StudioRenderer='D3D11'}
  $record.LauncherHash=$build.Exe
  $record.LibraryHash=$build.Dll
  $record.Collector=$true
  $record.HadTerminator=$hadTerminator
  if($registryBackend){
   $record.RegistryBackend=$true
   if(-not $previous.Collector){New-RegistryCollectorList $playerProfileKey $ax;$registryChanged=$true}
  }elseif($iniBefore -cne $iniAfter){Save-PlayerIni $playerIni $iniBefore $iniAfter;$iniChanged=$true}
 }
 if($withMenu){$record.MenuShortcut=$menuLink}
 Set-SetupStep $setupChange Verify
 if($collector -and $edition -ne 'Legacy'){
  $record.ConfigHashes=@{}
  foreach($name in 'pottrace-bridge.ini','pottrace-collector.ini'){$record.ConfigHashes[$name]=(Get-FileHash -LiteralPath "$pluginDir\$name").Hash}
  Assert-PlayerPayload $record $pluginDir $manifest $PackagePath
  Assert-DesktopRuntime $versionDir $edition
  if($registryBackend){Assert-RegistryCollectorList $playerProfileKey $ax}
  else{$null=Remove-CollectorOverride (Read-PlayerIni $playerIni) $ax $hadTerminator}
 }
 [IO.File]::WriteAllText($ownership,($record|ConvertTo-Json -Depth 5),[Text.UTF8Encoding]::new($false))
 if($ConfigureEnvironment -and $collector){
  $backend=if($registryBackend){'Registry'}else{'INI'}
  Invoke-SetupEnvironment -Player $PotPlayerPath -Data $DataRoot -Backend $backend -Studio $beauty -Legacy (!$modern)
  Write-Output (Get-SetupText '已配置详细播放统计，请重启播放器。')
 }else{
 Write-Output (Get-SetupText '已部署 PotTrace {0} {1} {2}。首次使用请在 PotPlayer → 选项 → 扩展功能 → 播放统计中勾选 PotTrace。' $activeProduct $($manifest.Version) $edition)
 if($collector){Write-Output (Get-SetupText '打开统计设置，勾选“启用播放统计”；选择“详细”保存播放片段。')}
 }
 Write-Output (Get-SetupText '统计窗口入口：{0}' $shortcutPath)
 Write-Output (Get-SetupText '是否正在统计以窗口中的连接状态为准；复制成功不代表扩展已启用。')
}catch{
 $originalError=$_
 if($receiptCreated){[IO.File]::Delete($receiptPath)}
 if($registryChanged){try{Remove-RegistryCollectorList $playerProfileKey $ax}catch{$rollbackOK=$false;Write-Warning (Get-SetupText '注册表滤镜回退失败：{0}' $_)}}
 if($iniChanged){try{Save-PlayerIni $playerIni $iniAfter $iniBefore}catch{$rollbackOK=$false;Write-Warning (Get-SetupText '滤镜配置回退失败：{0}' $_)}}
 if($changed){
  try{Restore-Activation $paths $before}catch{throw (Get-SetupText '安装失败，无法自动恢复，请保留 {0} 下的回退文件。{1} / {2}' $versionDir $originalError $_)}
 }
 if(!$rollbackOK){throw $originalError}
 if([IO.Directory]::Exists($versionDir)){
  foreach($file in Get-ChildItem -LiteralPath $versionDir -File -Recurse){
   if($file.FullName.StartsWith($versionDir+'\',[StringComparison]::OrdinalIgnoreCase)){[IO.File]::Delete($file.FullName)}
  }
 }
 Complete-SetupChange $setupChange
 throw $originalError
}finally{if($playerProfileKey){$playerProfileKey.Dispose()}}
if($retired.Count){
 Set-SetupStep $setupChange Commit
 Remove-SupersededFiles $retired
}
Complete-SetupChange $setupChange
