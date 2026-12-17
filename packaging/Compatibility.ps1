# Shared read-only checks. Never include exception text, paths or raw profiles in a check.
$playerExeHash='6F0F63BEE95D6715E0656F8B0BCBCCE0CC3B27F03F012C8B8C4C34557A2E1CB7'
$playerBuilds=@{
 '1.7.23172.0'='B72FDFE269DF2062502897E752A0E83A5DB938975A62D8F31D441F7D3E83461E'
 '1.7.22859.0'='A8DB6C0503449A5E83C3F053AA1E1671A23C06C33A1F36A5EC4E92CDE6D23D12'
}
$profileKey='Software\DAUM\PotPlayerMini64'
function Get-SetupToken([string]$Text){
 $sha=[Security.Cryptography.SHA256]::Create()
 try{[BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::Unicode.GetBytes($Text))).Replace('-','')}finally{$sha.Dispose()}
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
function Get-InstallVersionPlan([string]$PackageVersion,$State){
 if(!('PotTrace.Versioning.ReleaseVersion' -as [type])){Add-Type -Path "$PSScriptRoot\ReleaseVersion.cs"}
 $installed=$null
 if($State -and [PotTrace.Versioning.ReleaseVersion]::IsValid([string]$State.Version)){
  $installed=[string]$State.Version
 }
 $status='Pass'
 $advice=''
 if(![PotTrace.Versioning.ReleaseVersion]::IsValid($PackageVersion)){
  $action='Invalid'
  $status='Fail'
  $message=(Get-SetupText 'PotTrace 安装包版本无效。')
  $advice=(Get-SetupText '请重新解压完整安装包。')
 }elseif(!$State){
  $action='Install'
  $message=(Get-SetupText '首次安装 PotTrace v{0}' $PackageVersion)
 }elseif(!$installed){
  $action='Unknown'
  $status='Warn'
  $message=(Get-SetupText '已安装版本无法识别，安装包为 v{0}。' $PackageVersion)
  $advice=(Get-SetupText '请核对原安装登记并备份统计数据。')
 }else{
  $order=[PotTrace.Versioning.ReleaseVersion]::Compare($PackageVersion,$installed)
  if($order -gt 0){
   $action='Upgrade'
   $message=(Get-SetupText '升级 PotTrace　v{0} → v{1}' $installed $PackageVersion)
  }elseif($order -lt 0){
   $action='Downgrade'
   $status='Warn'
   $message=(Get-SetupText '降级 PotTrace　v{0} → v{1}' $installed $PackageVersion)
   $advice=(Get-SetupText '旧版本可能无法读取新版数据，请先备份。')
  }else{
   $action='Same'
   $message=(Get-SetupText '同版本 v{0}，可修复或调整组件。' $installed)
  }
 }
 [pscustomobject]@{Action=$action;InstalledVersion=$installed;Message=$message;Status=$status;Advice=$advice}
}
function Get-PlayerCompatibility([string]$Player,$Manifest,[switch]$ProfileOnly){
 $ErrorActionPreference='Stop'
 $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
 $checks=[Collections.Generic.List[object]]::new()
 function Add-Check($Id,$Scope,$Status,$Message,$Advice=''){
  $checks.Add([pscustomobject]@{Id=$Id;Scope=$Scope;Status=$Status;Message=$Message;Advice=$Advice})
 }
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
 $backend='unknown'
 $token=$null
 $canFix=$false
 $canUndo=$false
 $osBuild=[Environment]::OSVersion.Version.Build
 if(!$ProfileOnly){
  if(![Environment]::Is64BitProcess -or ![Environment]::Is64BitOperatingSystem){
   Add-Check System Core Fail (Get-SetupText '需要 64 位 Windows 和 64 位 PowerShell。') (Get-SetupText '用系统的 64 位 Windows PowerShell 运行安装包。')
  }elseif($osBuild -lt 22000){
   Add-Check System Core Warn (Get-SetupText 'Windows Build {0}，未完成此系统验收。' $osBuild) (Get-SetupText '当前验证范围为 Windows 11 x64。')
  }else{Add-Check System Core Pass (Get-SetupText 'Windows Build {0} · 64 位宿主' $osBuild)}
 }
 $safe=$true
 try{foreach($path in $Player,$exe,$dll,$ini,$plugin,"$plugin\pottrace-install.json"){Assert-NoRedirect $path}}
 catch{$safe=$false;Add-Check Path Core Fail (Get-SetupText '目录不可访问或包含链接。') (Get-SetupText '选择实际播放器目录，检查权限和重定向。')}
 if($safe){
  if(![IO.File]::Exists($exe) -or ![IO.File]::Exists($dll)){
   Add-Check Files Core Fail (Get-SetupText '缺少 PotPlayerMini64.exe 或 PotPlayer64.dll。') (Get-SetupText '请选择完整的 x64 播放器目录。')
  }else{
   try{
    $raw=(Get-Item -LiteralPath $dll).VersionInfo.FileVersion
    if($raw -match '^\d{1,5}(,\s*\d{1,5}){3}$'){$version=$raw -replace ',\s*','.'}
    $exeHash=(Get-FileHash -LiteralPath $exe).Hash
    $dllHash=(Get-FileHash -LiteralPath $dll).Hash
    $exeId=$exeHash.Substring(0,12)
    $dllId=$dllHash.Substring(0,12)
    if(!$playerBuilds.ContainsKey($version)){
     Add-Check Version Core Fail (Get-SetupText '核心版本 {0} 未适配（SHA-256 前缀 {1}）。' $version $dllId) (Get-SetupText '支持 1.7.23172.0 和 1.7.22859.0 x64。')
    }else{
     Add-Check Version Core Pass "PotPlayer $version"
     $scope=if($version -eq '1.7.23172.0'){'Core'}else{'Studio'}
     if($exeHash -ne $playerExeHash){
      Add-Check Launcher $scope Fail (Get-SetupText 'PotPlayerMini64.exe SHA-256 前缀 {0}，构建不匹配。' $exeId) (Get-SetupText '检查是否混用启动器或重新打包。请使用已验证原版。')
     }else{Add-Check Launcher $scope Pass (Get-SetupText 'x64 启动器校验通过 · SHA-256 前缀 {0}' $exeId)}
     if($dllHash -ne $playerBuilds[$version]){
      Add-Check Library $scope Fail (Get-SetupText 'PotPlayer64.dll SHA-256 前缀 {0}，构建不匹配。' $dllId) (Get-SetupText '同版本号可能有不同构建，请核对原版安装包。')
     }else{Add-Check Library $scope Pass (Get-SetupText '核心 DLL 校验通过 · SHA-256 前缀 {0}' $dllId)}
    }
   }catch{Add-Check Files Core Fail (Get-SetupText '播放器文件无法读取或校验。') (Get-SetupText '请核对文件占用和读取权限。')}
  }
  $modern=$version -eq '1.7.23172.0'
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
  if($backend -ne 'unknown' -and $playerBuilds.ContainsKey($version)){
   $target=if($modern){(Get-SetupText '内置 D3D11（VideoRen2=15）')}else{(Get-SetupText '默认 EVR（无 VideoRen2 覆盖）')}
   try{
    $config=Read-RendererProfile $Player $backend
    $actual=if($null -eq $config.Value){(Get-SetupText '未显式设置')}else{"VideoRen2=$($config.Value)"}
    $matched=if($modern){$config.Value -eq 15}else{$null -eq $config.Value}
    if($matched){Add-Check Renderer Studio Pass (Get-SetupText '配置为{0}。' $target)}
    else{Add-Check Renderer Studio Fail (Get-SetupText '当前{0}，需要{1}。' $actual $target) (Get-SetupText '可在播放器中调整，或退出后选择修复渲染器。')}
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
   Add-Check PotTraceVersion Core $plan.Status $plan.Message $plan.Advice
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
   try{
    if($backend -eq 'Registry'){
     $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($profileKey)
     if(!$key){throw 'profile'}
     if($state.Collector){Assert-RegistryCollectorList $key $ax}
     elseif($key.GetSubKeyNames() -contains 'Override'){throw 'existing'}
    }elseif($backend -eq 'INI' -and $iniText){
     if($state.Collector){$null=Remove-CollectorOverride $iniText $ax ([bool]$state.HadTerminator)}
     else{$null=Add-CollectorOverride $iniText $ax}
    }else{throw 'unknown'}
    Add-Check Filters Core Pass (Get-SetupText '采集滤镜列表检查通过。')
   }catch{Add-Check Filters Core Fail (Get-SetupText '无法安全登记采集滤镜。') (Get-SetupText '检查已有 Override 外部滤镜、序号及 PotTrace 登记。不自动删除或改排。')}
   finally{if($key){$key.Dispose()}}
   try{
    Assert-StudioOwnership $Player $state $true
    $null=Get-StudioLog $Player
    Add-Check Graphics Studio Pass (Get-SetupText '未发现图形代理或插件冲突。')
   }catch{
    $file=if($_.Exception.Message -match '(?i)\b(dxgi\.dll|d3d9\.dll|ReShade(?:Preset)?\.ini|ReShade\.log|ReShade64\.dll|PotTraceFace\.addon64|PotTrace\.StudioStart\.dll)\b'){$Matches[1]}else{(Get-SetupText '图形插件或目录')}
    Add-Check Graphics Studio Fail (Get-SetupText '{0} 冲突、未登记或已修改。' $file) (Get-SetupText '请核对文件所属组件，先用原管理器处理。保留第三方文件。')
   }
   if($playerBuilds.ContainsKey($version)){
    $gpu=(Get-SetupText '未能调用图形 API')
    try{
     if(!('PotTrace.Compatibility.GraphicsProbe' -as [type])){Add-Type -Path "$PSScriptRoot\GraphicsProbe.cs"}
     $gpu=[PotTrace.Compatibility.GraphicsProbe]::Check($modern)
    }catch{}
    if($gpu -like 'D3D*'){Add-Check GPU Studio Pass (Get-SetupText '系统图形测试通过 · {0}' $gpu)}
    else{Add-Check GPU Studio Warn (Get-SetupText '图形能力未确认 · {0}' $gpu) (Get-SetupText '请在本地图形会话复测并检查显卡驱动。')}
    $api=0
    try{
     $players=@(Get-Process -Name PotPlayerMini64 -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq $exe})
     if($players.Count -eq 1){$api=[PotTrace.Compatibility.GraphicsProbe]::Observe($players[0].Id,$players[0].StartTime.ToFileTimeUtc())}
    }catch{}
    if($api -in 9,11){
     if(($api -eq 11) -eq $modern){Add-Check Live Studio Pass (Get-SetupText '视频窗口已观测到 D3D{0} 新帧。' $api)}
     else{Add-Check Live Studio Warn (Get-SetupText '视频窗口实测 D3D{0}，与预期不同。' $api) (Get-SetupText '检查当前预设或渲染器回退。')}
    }else{Add-Check Live Studio Info (Get-SetupText '实播未确认。') (Get-SetupText '安装新版 Studio 后，打开美颜并播放本地 SDR 视频，再点重新检测。')}
   }
  }
 }
 if(!$ProfileOnly){
  if($Manifest.Product -ne 'Studio'){Add-Check Package Studio Fail (Get-SetupText '此包仅包含播放统计。') (Get-SetupText '需要图像功能请使用 Studio 包。')}
  if($Manifest.Edition -eq 'Lite'){
   $runtime=if($env:DOTNET_ROOT_X64){$env:DOTNET_ROOT_X64}else{"$env:ProgramFiles\dotnet"}
   if(!(Get-ChildItem -LiteralPath "$runtime\shared\Microsoft.WindowsDesktop.App" -Directory -Filter '10.*' -ErrorAction SilentlyContinue)){
    Add-Check Runtime Core Warn (Get-SetupText '未在常用位置检测到 .NET 10 桌面运行时。') (Get-SetupText '安装时将实际启动探测。可修复 x64 Desktop Runtime 或改用 Full。')
   }else{Add-Check Runtime Core Pass (Get-SetupText '已找到 .NET 10 Desktop 安装目录。')}
  }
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
     $canFix=!$matched -and $gpu -like 'D3D*'
    }
   }catch{Add-Check Backup Studio Warn (Get-SetupText '无法安全读取修复备份。') (Get-SetupText '检查当前账户 PotTrace 的 RendererBackup 目录。')}
  }
 }
 $blocked=@($checks | Where-Object {$_.Status -eq 'Fail'})
 if(@($blocked | Where-Object {$_.Id -ne 'Renderer'}).Count){$canFix=$false}
 if(@($blocked | Where-Object {$_.Id -in 'System','Path','Files','Profile','ReadOnly','Record','Closed','Launcher','Library','Version'}).Count){$canUndo=$false}
 $pkg=if($Manifest.Product -in 'Studio','Standard' -and $Manifest.Edition -in 'Full','Lite' -and $Manifest.Version -match '^\d+\.\d+\.\d+[-a-z0-9.]*$'){"$($Manifest.Product) $($Manifest.Edition) $($Manifest.Version)"}else{'unknown'}
 [pscustomobject]@{
  InstalledVersion=$plan.InstalledVersion;VersionAction=$plan.Action
  Package=$pkg;Version=$version;Backend=$backend;Checks=$checks.ToArray()
  CoreReady=(@($blocked | Where-Object {$_.Scope -eq 'Core'}).Count -eq 0)
  StudioReady=($blocked.Count -eq 0);CanFix=$canFix;CanUndo=$canUndo
  Token=(Get-SetupToken "$Player|$version|$backend|$token")
 }
}
function Assert-StudioPlayer([string]$Player){
 $result=Get-PlayerCompatibility $Player $null -ProfileOnly
 foreach($check in $result.Checks){
  if($check.Status -eq 'Fail'){throw "[$($check.Id)] $($check.Message) $($check.Advice)"}
 }
}
function Export-CompatibilityReport($Result,[string]$Path){
 $path=[IO.Path]::GetFullPath($Path)
 if([IO.Path]::GetExtension($path) -ne '.json' -or $path.Substring(2).Contains(':')){throw (Get-SetupText '请另存为新的 JSON 文件。')}
 Assert-NoRedirect $path
 $safe=$Result | Select-Object Package,InstalledVersion,VersionAction,Version,Backend,CoreReady,StudioReady,CanFix,CanUndo,Checks
 $json=ConvertTo-Json -InputObject $safe -Depth 5
 $stream=[IO.File]::Open($path,'CreateNew','Write','None')
 try{
  $bytes=[Text.Encoding]::UTF8.GetBytes($json)
  $stream.Write($bytes,0,$bytes.Length)
 }finally{$stream.Dispose()}
}

# Only stable categories go into shared reports. Keep native exception details local.
function Get-SetupFailure([string]$Action,[Exception]$Exception){
 $operation=@{Install=(Get-SetupText '安装或更新');Rollback=(Get-SetupText '回退');Uninstall=(Get-SetupText '卸载')}[$Action]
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
