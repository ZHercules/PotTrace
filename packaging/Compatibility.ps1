. "$PSScriptRoot\CommonDiagnostics.ps1"
# Shared read-only checks. Never include exception text, paths or raw profiles in a check.
$playerExeHash='6F0F63BEE95D6715E0656F8B0BCBCCE0CC3B27F03F012C8B8C4C34557A2E1CB7'
$playerBuilds=@{
 '1.7.23172.0'='B72FDFE269DF2062502897E752A0E83A5DB938975A62D8F31D441F7D3E83461E'
 '1.7.22859.0'='A8DB6C0503449A5E83C3F053AA1E1671A23C06C33A1F36A5EC4E92CDE6D23D12'
}
$profileKey='Software\DAUM\PotPlayerMini64'
# Only the EVR fixture uses the legacy adapter. Other builds use the
# public extension, profile and DirectShow interfaces, without version offsets.
function Get-PlayerBuild([string]$Player){
 $exe="$Player\PotPlayerMini64.exe"
 $dll="$Player\PotPlayer64.dll"
 if(!(Test-X64Image $exe) -or !(Test-X64Image $dll $true)){throw '[Version] PotPlayer x64'}
 $launcher=(Get-Item -LiteralPath $exe).VersionInfo
 $core=(Get-Item -LiteralPath $dll).VersionInfo
 if($launcher.ProductName -ne 'PotPlayer' -or
    $core.ProductName -notin 'Street','PotPlayer' -or $core.OriginalFilename -notin 'PotPlayer.dll','PotPlayer64.dll'){
  throw '[Version] PotPlayer x64'
 }
 # Use the fixed PE fields across release families. Normalize the display version
 # too so a shorter label cannot move a pinned build into the untested path.
 $version=$core.FileMajorPart,$core.FileMinorPart,$core.FileBuildPart,$core.FilePrivatePart -join '.'
 $label=$core.FileVersion -replace '\s*,\s*','.'
 if($label -match '^\s*v?([0-9]{1,5})\.([0-9]{1,5})\.([0-9]{1,5})(?:\.([0-9]{1,5}))?(?:$|[-+ ])'){
  $display=([int]$Matches[1]),([int]$Matches[2]),([int]$Matches[3]),([int]$Matches[4]) -join '.'
  if($version -eq '0.0.0.0'){$version=$display}
  if($playerBuilds.ContainsKey($display) -and $display -ne $version){throw '[Version] Inconsistent PotPlayer core'}
 }
 if($version -eq '0.0.0.0'){throw '[Version] PotPlayer core version'}
 $exeHash=(Get-FileHash -LiteralPath $exe).Hash
 $dllHash=(Get-FileHash -LiteralPath $dll).Hash
 $known=$playerBuilds.ContainsKey($version)
 $exact=$known -and $exeHash -eq $playerExeHash -and $dllHash -eq $playerBuilds[$version]
 # Keep rejecting changed files of a pinned build unless the publisher signed the replacement.
 if($known -and !$exact){
  foreach($file in $exe,$dll){
   if(($file -eq $exe -and $exeHash -eq $playerExeHash) -or ($file -eq $dll -and $dllHash -eq $playerBuilds[$version])){continue}
   $sig=Get-AuthenticodeSignature -LiteralPath $file
   if($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch '(?i)\b(Kakao|Daum)\b'){
    if($file -eq $exe){throw '[Launcher] PotPlayerMini64.exe SHA-256'}
    throw '[Library] PotPlayer64.dll SHA-256'
   }
  }
 }
 [pscustomobject]@{Version=$version;Modern=($version -ne '1.7.22859.0');Exact=$exact;Exe=$exeHash;Dll=$dllHash}
}
function Test-RegisteredPlayer([string]$Exe){
 $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayer64')
 try{return ($key -and $key.GetValue('ProgramPath') -eq $Exe)}finally{if($key){$key.Dispose()}}
}
function Read-RendererProfile([string]$Player,[string]$Backend){
 if($Backend -eq 'INI'){
  $path="$Player\PotPlayerMini64.ini"
  Assert-NoRedirect $path
  $text=Read-PlayerIni $path
  if(!('PotTrace.Compatibility.StudioProfile' -as [type])){Add-Type -Path "$PSScriptRoot\StudioProfile.cs"}
  $parsed=[PotTrace.Compatibility.StudioProfile]::new($text)
  return @{Value=$parsed.Renderer;Text=$text;Parsed=$parsed;Token=(Get-SetupToken $text)}
 }
 $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("$profileKey\Settings")
 try{
  if(!$key){throw (Get-SetupText '缺少 Settings。')}
  $value=$key.GetValue('VideoRen2')
  if($key.GetValueNames() -contains 'VideoRen2' -and ($key.GetValueKind('VideoRen2') -ne 'DWord' -or $value -lt 0)){throw (Get-SetupText 'VideoRen2 类型或取值异常。')}
  return @{Value=$value;Token="DWORD-$value"}
 }finally{if($key){$key.Dispose()}}
}
function Get-RendererBackupPath([string]$Player,[string]$Version,[string]$Backend){
 $id=Get-SetupToken ($Player.ToUpperInvariant()+"|$Version|$Backend")
 Join-Path $env:LOCALAPPDATA "PotTrace\RendererBackup\$id.json"
}
function Assert-PlayerPayload($State,[string]$Plugin,$Manifest,[string]$PackagePath=$PSScriptRoot){
 $beauty=$State.Components -contains 'Beauty'
 foreach($file in $Manifest.Files){
  $key=[string]$file.Path
  if($key.Contains('..') -or $key -match '[:\\]'){throw 'Invalid manifest path'}
  if($key -match '^app/([^/]+(?:/[^/]+)*)$'){
   $target=Join-Path $State.ActiveDirectory $Matches[1]
  }elseif($key -match '^plugin/([^/]+)$'){
   if($beauty -and $key -eq 'plugin/PlaybackStatistics - PotTrace.as'){continue}
   $target=Join-Path $Plugin $Matches[1]
  }elseif($beauty -and $key -eq 'studio/PlaybackStatistics - PotTrace.as'){
   $target=Join-Path $Plugin 'PlaybackStatistics - PotTrace.as'
  }elseif($beauty -and $key -match '^studio/(PotTrace\.BeautyPreview\.[^/]+)$'){
   $target=Join-Path $State.ActiveDirectory $Matches[1]
  }elseif($State.Components -contains 'Face' -and $key -eq 'studio/PotTrace.FaceHost.exe'){
   $target=Join-Path $State.ActiveDirectory 'PotTrace.FaceHost.exe'
  }else{continue}
  Assert-NoRedirect $target
  Assert-Digest $target $file.Sha256
 }
 if($State.InstallRoot){
  foreach($name in 'pottrace-bridge.ini','pottrace-collector.ini'){
   if(!$State.ConfigHashes.$name){continue}
   Assert-NoRedirect "$Plugin\$name"
   Assert-Digest "$Plugin\$name" $State.ConfigHashes.$name
  }
  if($beauty){
   $paths=Get-StudioPaths $State.Player
   foreach($name in $studioNames){
    Assert-NoRedirect $paths[$name]
    if($name -eq 'ReShade.ini'){
     if(!([IO.File]::ReadAllLines($paths[$name]) -ccontains 'Owner=PotTraceStudio')){throw 'Unmanaged graphics settings'}
    }else{Assert-Digest $paths[$name] $State.StudioHashes.$name}
   }
   if($State.Components -contains 'Face'){
    foreach($entry in (Get-Content -LiteralPath "$PackagePath\studio\Assets.json" -Raw -Encoding UTF8|ConvertFrom-Json)){
     if($entry.Name -notin $modelFiles){throw 'Unknown model'}
     if($entry.Component -notin $State.Components){continue}
     $target=Join-Path $State.ActiveDirectory "models\$($entry.Name)"
     Assert-NoRedirect $target
     Assert-Digest $target $entry.Hash
    }
   }
  }
 }
}
function Test-PlayerBundle($Manifest){
 # Run only the verified setup host. Never execute a path taken from an installation record.
 try{
  foreach($name in 'app/PotTrace.exe','app/PotTrace.dll','app/PotTrace.deps.json','app/PotTrace.runtimeconfig.json'){
   if($Manifest.Files.Path -cnotcontains $name){throw 'Missing host file'}
  }
  foreach($file in $Manifest.Files){
   if($file.Path -notmatch '^(app|plugin|studio)/[^\\:]+$' -or $file.Path.Contains('..')){throw 'Invalid package file'}
   $source=Join-Path $PSScriptRoot $file.Path
   Assert-NoRedirect $source
   Assert-Digest $source $file.Sha256
  }
  Add-Check Bundle Core Pass (Get-SetupText '安装包文件校验通过。')
 }catch{
  Add-Check Bundle Core Fail (Get-SetupText '安装包文件校验失败。') (Get-SetupText '请重新解压完整安装包。')
  return
 }
 $checks.Add((Get-DesktopRuntimeCheck "$PSScriptRoot\app" $Manifest.Edition))
}
function Get-PlayerCompatibility([string]$Player,$Manifest,[switch]$ProfileOnly){
 $ErrorActionPreference='Stop'
 $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
 $checks=[Collections.Generic.List[object]]::new()
 $exe="$Player\PotPlayerMini64.exe"
 $dll="$Player\PotPlayer64.dll"
 $ini="$Player\PotPlayerMini64.ini"
 $plugin="$Player\Extension\Playback\Statistics"
 $state=$null
 $plan=$null
 $config=$null
 $iniText=$null
 $gpu=$null
 $version='unknown'
 $build=$null
 $matched=$false
 $backend='unknown'
 $token=$null
 $canFix=$false
 $canUndo=$false
 if(!$ProfileOnly){
  Test-SetupSystem
  if($Manifest.Variant -eq 'win10'){
   Add-Check Variant Core Warn (Get-SetupText 'Windows 10 兼容版。统计窗口和美颜面板未启用 CET 硬件堆栈保护。') (Get-SetupText '仅在常规包因系统 CET 支持不完整而无法启动时使用。')
  }
  if($Manifest.Files){Test-PlayerBundle $Manifest}
 }
 $safe=$true
 try{foreach($path in $Player,$exe,$dll,$ini,$plugin,"$plugin\pottrace-install.json"){Assert-NoRedirect $path}}
 catch{$safe=$false;Add-Check Path Core Fail (Get-SetupText '目录不可访问或包含链接。') (Get-SetupText '选择实际播放器目录，检查权限和重定向。')}
 if($safe){
  try{Assert-SetupIdle $Player potplayer}catch{
   $safe=$false
   Add-Check Recovery Core Fail (Get-SetupText '发现未完成的维护操作。请保留现场与恢复文件，核对上次操作后重试。')
  }
 }
 if($safe){
  if(![IO.File]::Exists($exe) -or ![IO.File]::Exists($dll)){
   Add-Check Files Core Fail (Get-SetupText '缺少 PotPlayerMini64.exe 或 PotPlayer64.dll。') (Get-SetupText '请选择完整的 x64 播放器目录。')
  }else{
   try{
    $build=Get-PlayerBuild $Player
    $version=$build.Version
    if($build.Exact){Add-Check Version Core Pass "PotPlayer $version"}
    else{Add-Check Version Core Warn "PotPlayer $version x64" (Get-SetupText '此构建未完成实播验收。安装后请验证本地影片统计和画面。')}
    Add-Check Launcher Core Pass "PotPlayerMini64.exe · x64 · SHA-256 $($build.Exe.Substring(0,12))"
    Add-Check Library Core Pass "PotPlayer64.dll · x64 · SHA-256 $($build.Dll.Substring(0,12))"
   }catch{
    $id=if($_.Exception.Message -match '^\[(Launcher|Library|Version)\]'){$Matches[1]}else{'Files'}
    Add-Check $id Core Fail (Get-SetupText '播放器文件或版本校验失败。') (Get-SetupText '请使用可信的 PotPlayer x64 完整安装，避免混用启动器和核心文件。')
   }
  }
  $modern=$build.Modern
  if([IO.File]::Exists($ini)){
   $backend='INI'
   try{
    $iniText=Read-PlayerIni $ini
    if([string]::IsNullOrWhiteSpace($iniText) -or $iniText.Contains([char]0)){throw 'invalid'}
    Add-Check Profile Core Pass (Get-SetupText 'INI · UTF-16LE，优先于注册表。')
    if((Get-Item -LiteralPath $ini).IsReadOnly){Add-Check ReadOnly Core Fail (Get-SetupText '播放器 INI 为只读。') (Get-SetupText '请确认备份和写入权限，保留文件。')}
   }catch{Add-Check Profile Core Fail (Get-SetupText 'INI 为空、不可读或编码不正确。') (Get-SetupText '先备份，再由播放器保存为带 BOM 的 UTF-16LE。请勿直接删除。')}
  }elseif((Test-Path -LiteralPath $ini) -or !$modern){
   Add-Check Profile Core Fail (Get-SetupText '未找到可用的 PotPlayerMini64.ini。') (Get-SetupText '1.7.22859.0 需使用播放器保存的 INI。')
  }else{
   $backend='Registry'
   try{
    if(!(Test-RegisteredPlayer $exe)){throw 'mismatch'}
    Add-Check Profile Core Pass (Get-SetupText '当前用户注册表 · ProgramPath 与目标一致。')
   }catch{Add-Check Profile Core Fail (Get-SetupText '当前用户的 ProgramPath 缺失或指向其他目录。') (Get-SetupText '请选择当前账户登记的播放器。请勿手动伪造注册表路径。')}
  }
  if($backend -ne 'unknown' -and $build){
   $target=if($modern){(Get-SetupText '内置 D3D11（VideoRen2=15）')}else{(Get-SetupText '默认 EVR（无 VideoRen2 覆盖）')}
   try{
    $config=Read-RendererProfile $Player $backend
    $actual=if($null -eq $config.Value){(Get-SetupText '未显式设置')}else{"VideoRen2=$($config.Value)"}
    $matched=if($modern){$config.Value -eq 15}else{$null -eq $config.Value}
    if($matched){Add-Check Renderer Studio Pass (Get-SetupText '配置为{0}。' $target)}
    else{Add-Check Renderer Studio Warn (Get-SetupText '当前{0}，需要{1}。' $actual $target) (Get-SetupText '可先安装。使用前打开 PotPlayer → F5 → 视频 → 视频渲染器，选择{0}并重启。' $target)}
   }catch{
    $reason=if($backend -eq 'INI'){(Get-SetupText '请核对唯一的 [Settings] 和 VideoRen2，避免重复、错节或无效数值。')}else{(Get-SetupText '请检查当前用户 Settings 和 VideoRen2 的 DWORD 类型。')}
    Add-Check Renderer Studio Fail (Get-SetupText '无法安全判定渲染器配置。') $reason
   }
  }
  if(!$ProfileOnly){
   try{
    if([IO.File]::Exists("$plugin\pottrace-install.json")){
     $state=Get-Content -LiteralPath "$plugin\pottrace-install.json" -Encoding UTF8 -Raw | ConvertFrom-Json
     if(!$state.InstallRoot -or ($state.Player -and $state.Player -ne $Player)){throw 'ownership'}
     if($state.Collector -and [bool]$state.RegistryBackend -ne ($backend -eq 'Registry')){throw 'backend'}
     Assert-OwnedApps $state $state.InstallRoot
    }
    $root=if($state){$state.InstallRoot}else{"$env:LOCALAPPDATA\Programs\PotTrace"}
    Assert-NoRedirect $root
    try{Assert-Closed $Player $root;Add-Check Closed Core Pass (Get-SetupText '播放器和相关组件已退出。')}
    catch{Add-Check Closed Core Fail (Get-SetupText '播放器或组件仍在运行。') (Get-SetupText '退出播放器、托盘和美颜面板后重新检测。实播观测期间可忽略此项。')}
   }catch{Add-Check Record Core Fail (Get-SetupText '已有安装登记异常，或配置来源已变更。') (Get-SetupText '恢复原配置来源，核对原目录和安装登记后再维护。')}
   # An unreadable registration cannot be treated as a new installation.
   $versionState=if(!$state -and [IO.File]::Exists("$plugin\pottrace-install.json")){@{Version=$null}}else{$state}
   $plan=Get-InstallVersionPlan $Manifest.Version $versionState
   if($plan.Action -in 'Upgrade','Same' -and $plan.Status -ne 'Fail'){
    try{Assert-PotUpdate $Manifest $state $state.Components}
    catch{$plan.Status='Fail';$plan.Advice=$_.Exception.Message}
   }
   Add-Check PotTraceVersion Core $plan.Status $plan.Message $plan.Advice
   if($plan.Action -eq 'Same' -and $state.ActiveDirectory -and $state.Edition -eq $Manifest.Edition -and
      $Manifest.Files -and ($state.Product -eq $Manifest.Product -or $state.Product -eq 'Standard') -and
      !($checks | Where-Object Id -eq 'Record')){
    try{
     Assert-PlayerPayload $state $plugin $Manifest
     Add-Check Installed Core Pass (Get-SetupText '统计程序和插件文件校验通过。')
    }catch{
     Add-Check Installed Core Warn (Get-SetupText '统计程序或插件校验未通过。') (Get-SetupText '请使用匹配的安装包，确认组件选择并点“应用更改”补齐。')
    }
   }
   $missing=$false
   foreach($name in 'PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as','PotTrace.Collector.ax','pottrace-bridge.ini','pottrace-collector.ini'){
    try{
     Assert-NoRedirect "$plugin\$name"
     if([IO.File]::Exists("$plugin\$name")){
      if($state.PluginFiles -notcontains $name){throw 'foreign'}
     }elseif($state.PluginFiles -contains $name){$missing=$true}
    }catch{Add-Check Ownership Core Fail (Get-SetupText '{0} 未登记或路径异常。' $name) (Get-SetupText '核对旧安装，保留未登记的文件。')}
   }
   if($state.Components -contains 'Beauty'){
    foreach($path in (Get-StudioPaths $Player).Values){if(![IO.File]::Exists($path)){$missing=$true}}
   }
   if($missing){Add-Check Missing Core Warn (Get-SetupText '部分已登记组件文件缺失。') (Get-SetupText '请使用匹配的安装包，确认组件选择并点“应用更改”补齐。')}
   $key=$null
   $ax="$plugin\PotTrace.Collector.ax"
   $reason=$null
   try{
    if($backend -eq 'Registry'){
     $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($profileKey)
     if(!$key){throw 'profile'}
     if($state.Collector){Assert-RegistryCollectorList $key $ax ([bool]$state.StudioFeed)}
     else{
      $layout=Get-RegistryFilterLayout $key $ax
      if($layout -ne 'Absent'){
       $reason=switch($layout){
        'Duplicate' {Get-SetupText '已有相同路径或 CLSID 的采集滤镜，请先核对原安装。'}
        'Invalid' {Get-SetupText '外部滤镜编号、字段类型或结束标记异常。'}
        default {Get-SetupText '已识别现有注册表滤镜列表。追加采集器尚待实播验证，原列表保持不变。'}
       }
       throw 'existing'
      }
     }
    }elseif($backend -eq 'INI' -and $iniText){
     if($state.Collector){$null=Remove-CollectorOverride $iniText $ax ([bool]$state.HadTerminator) ([bool]$state.StudioFeed)}
     else{$null=Add-CollectorOverride $iniText $ax}
    }else{throw 'unknown'}
    Add-Check Filters Core Pass (Get-SetupText '采集滤镜列表检查通过。')
   }catch{
    if(!$reason){$reason=Get-SetupText '无法安全登记采集滤镜。'}
    Add-Check Filters Core Fail $reason (Get-SetupText '检查已有 Override 外部滤镜、序号及 PotTrace 登记。不自动删除或改排。')}
   finally{if($key){$key.Dispose()}}
   try{
    Assert-StudioOwnership $Player $state $true
    $null=Get-StudioLog $Player
    Add-Check Graphics Studio Pass (Get-SetupText '未发现图形代理或插件冲突。')
   }catch{
    $file=if($_.Exception.Message -match '(?i)\b(dxgi\.dll|d3d9\.dll|ReShade(?:Preset)?\.ini|ReShade\.log|ReShade64\.dll|PotTraceFace\.addon64|PotTrace\.StudioStart\.dll)\b'){$Matches[1]}else{(Get-SetupText '图形插件或目录')}
    Add-Check Graphics Studio Fail (Get-SetupText '{0} 冲突、未登记或已修改。' $file) (Get-SetupText '请核对文件所属组件，先用原管理器处理。保留第三方文件。')
   }
   if($build){
    $gpu=Test-SetupGraphics $modern
    Test-LiveGraphics $exe $modern
   }
  }
 }
 if(!$ProfileOnly){
  if($Manifest.Product -ne 'Studio'){Add-Check Package Studio Fail (Get-SetupText '此包仅包含播放统计。') (Get-SetupText '需要图像功能请使用 Studio 包。')}
  if($config -and $Manifest.Product -eq 'Studio'){
   $backup=Get-RendererBackupPath $Player $version $backend
   try{
    Assert-NoRedirect $backup
    $pending=Test-Path -LiteralPath $backup
    if($pending){
     $saved=Read-RendererBackup $backup
     $token=Get-SetupToken ($config.Token+'|'+(Get-FileHash -LiteralPath $backup).Hash)
     if($matched -and $saved.After -eq $config.Value){
      $canUndo=$true
      Add-Check Backup Studio Info (Get-SetupText '可撤销上一次渲染器修复。')
     }else{Add-Check Backup Studio Warn (Get-SetupText '修复后渲染器已改变。') (Get-SetupText '已保留旧备份，禁止覆盖或强行撤销。')}
    }else{
     $token=$config.Token
     $canFix=$build.Exact -and !$matched -and $gpu -like 'D3D*'
    }
   }catch{Add-Check Backup Studio Warn (Get-SetupText '无法安全读取修复备份。') (Get-SetupText '检查当前账户 PotTrace 的 RendererBackup 目录。')}
  }
 }
 $blocked=@($checks | Where-Object {$_.Status -eq 'Fail'})
 $repairFiles=$plan.Action -eq 'Same' -and $state.Edition -eq $Manifest.Edition -and
   !@($blocked | Where-Object {$_.Scope -eq 'Core' -or $state.Components -contains 'Beauty'}).Count -and
   [bool]($checks | Where-Object {$_.Id -in 'Missing','Installed' -and $_.Status -eq 'Warn'})
 if(@($blocked | Where-Object {$_.Id -ne 'Renderer'}).Count){$canFix=$false}
 if(@($blocked | Where-Object {$_.Id -in 'System','Path','Files','Profile','ReadOnly','Record','Closed','Launcher','Library','Version'}).Count){$canUndo=$false}
 $pkg=if($Manifest.Product -in 'Studio','Standard' -and $Manifest.Edition -in 'Full','Lite' -and $Manifest.Version -match '^\d+\.\d+\.\d+[-a-z0-9.]*$'){"$($Manifest.Product) $($Manifest.Edition) $($Manifest.Version)"}else{'unknown'}
 [pscustomobject]@{
  InstalledVersion=$plan.InstalledVersion;VersionAction=$plan.Action
  Package=$pkg;Version=$version;Backend=$backend;Checks=$checks.ToArray()
  CoreReady=(@($blocked | Where-Object {$_.Scope -eq 'Core'}).Count -eq 0)
  StudioInstallable=($blocked.Count -eq 0);StudioReady=($blocked.Count -eq 0 -and $matched);CanFix=($canFix -or $repairFiles);CanUndo=$canUndo
  CanRepairRenderer=$canFix;CanRepairFiles=$repairFiles
  Token=(Get-SetupToken "$Player|$version|$backend|$token")
 }
}
function Assert-StudioPlayer([string]$Player){
 $result=Get-PlayerCompatibility $Player $null -ProfileOnly
 foreach($check in $result.Checks){
  if($check.Status -eq 'Fail'){throw "[$($check.Id)] $($check.Message) $($check.Advice)"}
 }
}
# Only stable categories go into shared reports. Keep native exception details local.
function Get-SetupFailure([string]$Action,[Exception]$Exception){
 $operation=@{Install=(Get-SetupText '安装或更新');Uninstall=(Get-SetupText '卸载')}[$Action]
 $runtime=$Exception.Data['PotTrace.RuntimeCheck']
 if($runtime){
  return [pscustomobject]@{Id='Setup.Runtime';Scope='Core';Status='Fail';Message=$runtime.Message;Advice=$runtime.Advice;Probe=$runtime.Probe}
 }
 $id,$advice=switch -Regex ($Exception.ToString()){
  '无法自动恢复|回退失败|could not restore automatically|rollback failed' {'Recovery',(Get-SetupText '请保留回退目录，核对登记与备份后再操作。');break}
  'Desktop Runtime' {'Runtime',(Get-SetupText '请修复 .NET 10 Desktop Runtime x64 或改用 Full。');break}
  'UnauthorizedAccess|拒绝访问|Access.*denied' {'Access',(Get-SetupText '核对目标目录写入权限、文件只读属性和安全软件拦截。');break}
  '另一个进程|another process|先退出|first exit' {'Busy',(Get-SetupText '退出播放器、托盘和面板后重试。');break}
  'ReShade|模型|下载|资源|\.task|\.onnx|mediapipe|model|download|asset' {'Assets',(Get-SetupText '检查图形冲突、资源目录及固定版本校验，或改用 Studio Full。');break}
  '快捷方式|shortcut' {'Shortcut',(Get-SetupText '核对开始菜单已有的同名快捷方式。');break}
  '滤镜|Override|filter' {'Filters',(Get-SetupText '核对外部滤镜登记和顺序，保留第三方设置。');break}
  '配置|登记|所有权|未登记|ProgramPath|INI|D3D11|EVR|registration|settings source|ownership|unregistered' {'Profile',(Get-SetupText '请重新检测当前配置来源、渲染器和安装登记。');break}
  '校验|缺少|清单|包文件|找不到|Cannot find|missing|manifest|checksum|package file' {'Package',(Get-SetupText '请核对包的 SHA-256 并重新完整解压。');break}
  default {'Other',(Get-SetupText '请查看本机错误详情并导出诊断报告。')}
 }
 [pscustomobject]@{Id="Setup.$id";Scope='Core';Status='Fail';Message=(Get-SetupText '{0}未完成。' $($operation));Advice=$advice}
}
