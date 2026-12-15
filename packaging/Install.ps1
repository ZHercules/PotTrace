param(
 [Parameter(Mandatory=$true)][string]$PotPlayerPath,
 [string]$PackagePath=$PSScriptRoot,
 [string]$InstallRoot=(Join-Path $env:LOCALAPPDATA 'Programs\PotTrace'),
 [string]$DataRoot=(Join-Path $env:LOCALAPPDATA 'PotTrace'),
 [string[]]$Components,
 [string]$AssetDirectory,
 [switch]$DownloadModels,
 [switch]$QuickShortcut,
 [switch]$Validate23172
)
$ErrorActionPreference='Stop'
if(-not $PackagePath){$PackagePath=$PSScriptRoot}
$PotPlayerPath=[IO.Path]::GetFullPath($PotPlayerPath).TrimEnd('\')
$PackagePath=[IO.Path]::GetFullPath($PackagePath).TrimEnd('\')
$InstallRoot=[IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')
$DataRoot=[IO.Path]::GetFullPath($DataRoot).TrimEnd('\')
if(-not (Test-Path -LiteralPath (Join-Path $PotPlayerPath 'PotPlayerMini64.exe'))){throw '请选择包含 PotPlayerMini64.exe 的 64 位 PotPlayer 文件夹。'}
. "$PSScriptRoot\Components.ps1"
Assert-Closed $PotPlayerPath $InstallRoot
Assert-NoRedirect $InstallRoot
Assert-NoRedirect "$PotPlayerPath\Extension\Playback\Statistics"
$manifest=Get-Content -LiteralPath (Join-Path $PackagePath 'manifest.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if($manifest.Version -notmatch '^\d+\.\d+\.\d+([-a-z0-9.]*)?$'){throw '包版本无效。'}
$edition=if($null -eq $manifest.Edition){'Legacy'}else{[string]$manifest.Edition}
if($null -ne $manifest.Edition -and $edition -notin @('Lite','Full')){throw '无法识别安装包类型，请重新下载 Lite 或 Full。'}
$product=if($null -eq $manifest.Product){'Standard'}else{[string]$manifest.Product}
if(!$Components -and $product -eq 'Studio'){$Components=@('Beauty')}
$selection=@(Get-Selection $product $Components)
$beauty=$selection -contains 'Beauty'
$activeProduct=if($beauty){'Studio'}else{'Standard'}
if($AssetDirectory){$AssetDirectory=[IO.Path]::GetFullPath($AssetDirectory)}
$pluginNames=@('PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as')
$collector=$manifest.CaptureBackend -eq 'DirectShow'
if($beauty -and (!$collector -or $edition -eq 'Legacy')){throw 'Studio 需要正式采集器。'}
if($collector){
 . "$PSScriptRoot\CollectorConfig.ps1"
 $pluginNames+='PotTrace.Collector.ax'
 $playerIni=Join-Path $PotPlayerPath 'PotPlayerMini64.ini'
 $dll=Get-Item -LiteralPath (Join-Path $PotPlayerPath 'PotPlayer64.dll')
 $registryBackend=$dll.VersionInfo.FileVersion -eq '1, 7, 23172, 0' -and -not [IO.File]::Exists($playerIni)
 if($registryBackend){
  $metadata=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayer64')
  try{if(-not $metadata -or $metadata.GetValue('ProgramPath') -ne (Join-Path $PotPlayerPath 'PotPlayerMini64.exe')){throw '目标目录与当前用户注册表安装位置不符。'}}finally{if($metadata){$metadata.Dispose()}}
 }else{$iniBefore=Read-PlayerIni $playerIni}
 if($Validate23172 -or $registryBackend){
  if($dll.VersionInfo.FileVersion -ne '1, 7, 23172, 0' -or
     (Get-FileHash -LiteralPath $dll.FullName).Hash -ne 'B72FDFE269DF2062502897E752A0E83A5DB938975A62D8F31D441F7D3E83461E' -or
     (Get-FileHash -LiteralPath (Join-Path $PotPlayerPath 'PotPlayerMini64.exe')).Hash -ne '6F0F63BEE95D6715E0656F8B0BCBCCE0CC3B27F03F012C8B8C4C34557A2E1CB7'){throw '播放器文件与已验证的 1.7.23172.0 构建不一致。'}
 }else{
  if($dll.VersionInfo.FileVersion -notmatch '^1, 7, 22859, 0$'){throw '当前包已验证 PotPlayer 1.7.22859.0 / EVR，请使用匹配版本。'}
 }
}
if($beauty){Assert-StudioPlayer $PotPlayerPath $iniBefore}
$files=@($manifest.Files)
$expectedStudio=@()
if($product -eq 'Studio'){
 $expectedStudio=@($studioPayload | ForEach-Object {"studio/$_"})
 if($edition -eq 'Full'){$expectedStudio+=@(($modelFiles+@('ReShade64.dll')) | ForEach-Object {"studio/offline/$_"})}
 foreach($part in $expectedStudio){if($files.Path -cnotcontains $part){throw "缺少组件文件 $part"}}
}
$seen=@{}
if(($files.Path -contains 'plugin/PotTrace.Collector.ax') -ne $collector){throw '采集器清单与文件不匹配。'}
foreach($file in $files){
 $relative=[string]$file.Path
 if($seen[$relative] -or ($relative -cnotmatch '^(app|plugin)/[^\\:]+$' -and $relative -cnotin $expectedStudio) -or $relative.Contains('..') -or $relative -match '(^|/)\.?/|[ .](/|$)'){throw '包清单包含不允许的路径。'}
 $seen[$relative]=$true
 if($relative.StartsWith('plugin/') -and $pluginNames -notcontains $relative.Substring(7)){throw '包清单包含未知插件文件。'}
 $source=[IO.Path]::GetFullPath((Join-Path $PackagePath $relative))
 if(-not $source.StartsWith($PackagePath+'\',[StringComparison]::OrdinalIgnoreCase)){throw '包文件超出安装包目录。'}
 if((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $file.Sha256){throw "包文件校验失败：$relative"}
}
foreach($required in @('app/PotTrace.exe','plugin/PotTrace.Bridge.dll','plugin/PlaybackStatistics - PotTrace.as')){if($files.Path -notcontains $required){throw "包中缺少 $required"}}
if($edition -ne 'Legacy'){
 foreach($required in 'app/PotTrace.dll','app/PotTrace.runtimeconfig.json','app/PotTrace.deps.json'){
  if($files.Path -notcontains $required){throw "包中缺少 $required"}
 }
 foreach($runtimeFile in 'app/coreclr.dll','app/hostfxr.dll','app/PresentationFramework.dll'){
  if(($files.Path -contains $runtimeFile) -ne ($edition -eq 'Full')){throw '运行时文件与安装包类型不一致。'}
 }
}
if($edition -eq 'Lite'){
 # Use the same Windows apphost as the player. PATH may point to a different SDK or architecture.
 $probe=New-Object System.Diagnostics.Process
 try{
  $probe.StartInfo.FileName=Join-Path $PackagePath 'app\PotTrace.exe'
  $probe.StartInfo.WorkingDirectory=Join-Path $PackagePath 'app'
  $probe.StartInfo.Arguments='--check-runtime'
  $probe.StartInfo.UseShellExecute=$false
  $probe.StartInfo.CreateNoWindow=$true
  $probe.StartInfo.EnvironmentVariables['DOTNET_DISABLE_GUI_ERRORS']='1'
  if(-not $probe.Start()){throw '无法启动检测程序'}
  if(-not $probe.WaitForExit(15000)){
   $probe.Kill()
   throw '运行环境检测超时'
  }
  if($probe.ExitCode -ne 0){throw "检测退出码 $($probe.ExitCode)"}
 }catch{
  throw "PotTrace Lite 未能启动（$($_.Exception.Message)）。请安装或修复 .NET 10 Desktop Runtime x64 后重试，或直接使用自带运行时的 Full 完整版。微软下载页 https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0"
 }finally{$probe.Dispose()}
}
$pluginDir=Join-Path $PotPlayerPath 'Extension\Playback\Statistics'
$ownership=Join-Path $pluginDir 'pottrace-install.json'
$previous=if(Test-Path -LiteralPath $ownership){Get-Content -LiteralPath $ownership -Raw -Encoding UTF8 | ConvertFrom-Json}else{$null}
if($previous -and $previous.InstallRoot -ne $InstallRoot){throw '升级必须使用原程序目录；迁移前请先卸载。'}
if($previous -and $previous.DataRoot -ne $DataRoot){throw '升级必须沿用原数据目录。'}
if($previous){Assert-OwnedApps $previous $InstallRoot}
$wasBeauty=$previous.Components -contains 'Beauty'
Assert-StudioOwnership $PotPlayerPath $previous $beauty
if($beauty -and !$wasBeauty -and (Test-Path -LiteralPath "$PotPlayerPath\ReShade.log")){throw '发现已有 ReShade.log，请先检查原图形组件。'}
$managedNames=$pluginNames+@('pottrace-bridge.ini')
if($collector){
 $managedNames+='pottrace-collector.ini'
 $ax=Join-Path $pluginDir 'PotTrace.Collector.ax'
 if([bool]$previous.RegistryBackend -ne [bool]$registryBackend -and $previous.Collector){throw '播放器配置方式已改变，请先检查原有安装。'}
 if($registryBackend){
  $playerProfileKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayerMini64',$true)
  if(-not $playerProfileKey){throw '无法访问播放器当前用户配置。'}
  if($previous.Collector){Assert-RegistryCollectorList $playerProfileKey $ax}
  elseif($playerProfileKey.GetSubKeyNames() -contains 'Override'){throw '已有外部滤镜配置，无法以空列表方式安装。'}
 }elseif($previous.Collector){
  $hadTerminator=[bool]$previous.HadTerminator
  $null=Remove-CollectorOverride $iniBefore $ax $hadTerminator
  $iniAfter=$iniBefore
 }else{
  $hadTerminator=@(Get-OverrideSections $iniBefore).Count -gt 0
  $iniAfter=Add-CollectorOverride $iniBefore $ax
 }
}elseif($previous.Collector){throw '请先卸载正式采集器再切换后端。'}
foreach($name in $managedNames){
 if((Test-Path -LiteralPath (Join-Path $pluginDir $name)) -and ($previous.PluginFiles -notcontains $name)){throw "发现未登记文件：$name"}
}
$menuLink=Join-Path ([Environment]::GetFolderPath('Programs')) 'PotTrace 播放统计.lnk'
$withMenu=$QuickShortcut -or ($previous -and $previous.MenuShortcut)
if($withMenu -and (Test-Path -LiteralPath $menuLink)){
 $menuTarget=(New-Object -ComObject WScript.Shell).CreateShortcut($menuLink).TargetPath
 if(-not $previous -or $previous.MenuShortcut -ne $menuLink -or $previous.AppFiles -notcontains $menuTarget){throw "开始菜单已有同名快捷方式，请先检查：$menuLink"}
}
$versionDir=[IO.Path]::GetFullPath((Join-Path $InstallRoot ('versions\'+$manifest.Version+'-'+[Guid]::NewGuid().ToString('N'))))
if(-not $versionDir.StartsWith($InstallRoot+'\versions\',[StringComparison]::OrdinalIgnoreCase)){throw '程序目录校验失败。'}
$paths=Get-ActivationPaths $PotPlayerPath $InstallRoot ($beauty -or $wasBeauty) $withMenu
if(!$collector){$paths.Remove('PotTrace.Collector.ax');$paths.Remove('pottrace-collector.ini')}
if($wasBeauty -and (Get-StudioLog $PotPlayerPath)){$paths['ReShade.log']="$PotPlayerPath\ReShade.log"}
$before=Read-Activation $paths
$shortcutPath=$paths['app.lnk']
if(!$previous -and $before['app.lnk']){throw '已有同名统计快捷方式，已保留。'}
$changed=$false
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
 if($previous.Collector -and $collector -and $previous.Version -notmatch '^0\.[01]\.'){
  $rollback=Save-Activation "$versionDir\rollback" $before
 }
 $instance=@{Product=$activeProduct;Edition=$edition;Version=$manifest.Version;Components=$selection;Package=$PackagePath}
 [IO.File]::WriteAllText("$versionDir\installation.json",($instance | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
 $ownedApps=@(Get-ChildItem -LiteralPath $versionDir -Recurse -File | ForEach-Object {$_.FullName})
 Assert-Closed $PotPlayerPath $InstallRoot
 $current=Read-Activation $paths
 foreach($key in $paths.Keys){
  if(($null -eq $current[$key]) -ne ($null -eq $before[$key]) -or ($null -ne $before[$key] -and [Convert]::ToBase64String($current[$key]) -cne [Convert]::ToBase64String($before[$key]))){throw '安装期间文件已变化，请重新检查。'}
 }
 [void][IO.Directory]::CreateDirectory($pluginDir)
 [void][IO.Directory]::CreateDirectory($DataRoot)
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
  if($beauty){$backendLines+="Studio=1`r`n"}
  $policyPath=Join-Path $DataRoot 'capture-policy.json'
  $diagnosticLine=if($Validate23172){"Diagnostics=1`r`n"}else{''}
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
 $allApps=@($ownedApps);if($previous){$allApps+=@($previous.AppFiles)}
 $record=@{Product=$activeProduct;Components=$selection;Player=$PotPlayerPath;ActiveDirectory=$versionDir;StudioHashes=$studioHashes;Rollback=$rollback;Version=$manifest.Version;Edition=$edition;InstallRoot=$InstallRoot;DataRoot=$DataRoot;AppFiles=@($allApps|Select-Object -Unique);PluginFiles=$managedNames;Shortcut=$shortcutPath}
 if($collector){
  $record.Collector=$true
  $record.HadTerminator=$hadTerminator
  if($registryBackend){
   $record.RegistryBackend=$true
   if(-not $previous.Collector){New-RegistryCollectorList $playerProfileKey $ax;$registryChanged=$true}
  }elseif($iniBefore -cne $iniAfter){Save-PlayerIni $playerIni $iniBefore $iniAfter;$iniChanged=$true}
 }
 if($withMenu){$record.MenuShortcut=$menuLink}
 [IO.File]::WriteAllText($ownership,($record|ConvertTo-Json -Depth 5),[Text.UTF8Encoding]::new($false))
 Write-Output "已部署 PotTrace $activeProduct $($manifest.Version) $edition。首次使用请在 PotPlayer → 选项 → 扩展功能 → 播放统计中勾选 PotTrace。"
 if($collector){Write-Output '打开统计设置，勾选“启用播放统计”；选择“详细”保存播放片段。'}
 Write-Output "统计窗口入口：$shortcutPath"
 Write-Output '是否正在统计以窗口中的连接状态为准；复制成功不代表扩展已启用。'
}catch{
 $originalError=$_
 if($registryChanged){try{Remove-RegistryCollectorList $playerProfileKey $ax}catch{Write-Warning "注册表滤镜回退失败：$_"}}
 if($iniChanged){try{Save-PlayerIni $playerIni $iniAfter $iniBefore}catch{Write-Warning "滤镜配置回退失败：$_"}}
 if($changed){
  try{Restore-Activation $paths $before}catch{throw "安装失败，无法自动恢复，请保留 $versionDir 下的回退文件。$originalError / $_"}
 }
 if([IO.Directory]::Exists($versionDir)){
  foreach($file in Get-ChildItem -LiteralPath $versionDir -File -Recurse){
   if($file.FullName.StartsWith($versionDir+'\',[StringComparison]::OrdinalIgnoreCase)){[IO.File]::Delete($file.FullName)}
  }
 }
 throw $originalError
}finally{if($playerProfileKey){$playerProfileKey.Dispose()}}
