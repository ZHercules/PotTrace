# Shared by setup, maintenance and uninstall. Only fixed destinations can be activated.
$studioNames=@('PotTrace.StudioStart.dll','ReShade64.dll','PotTraceFace.addon64','ReShade.ini')
$componentOrder=@('Core','Beauty','Face','Body','Person')
$studioPayload=@('Assets.json','ReShade-LICENSE.md','ReShade.ini','PotTraceFace.addon64','PotTrace.StudioStart.dll',
 'PlaybackStatistics - PotTrace.as','PotTrace.BeautyPreview.exe','PotTrace.BeautyPreview.dll',
 'PotTrace.BeautyPreview.deps.json','PotTrace.BeautyPreview.runtimeconfig.json','PotTrace.FaceHost.exe')
$modelFiles=@('libmediapipe.dll','dxcompiler.dll','LICENSE','NOTICE','face_landmarker.task','pose_landmarker_lite.task',
 'face_recognition_sface_2021dec.onnx','SFace-LICENSE','ORT-LICENSE')
function Get-Selection([string]$Product,[string[]]$Requested){
 if($Product -notin 'Standard','Studio'){throw '无法识别产品类型。'}
 $items=@('Core')
 foreach($name in $Requested -split ','){
  if(!$name){continue}
  if($name -notin $componentOrder){throw "未知组件 $name"}
  if($name -in 'Body','Person','Face'){$items+='Face'}
  if($name -ne 'Core'){$items+='Beauty'}
  $items+=$name
 }
 if($items -contains 'Beauty' -and $Product -ne 'Studio'){throw '请使用 Studio 包安装美颜和美体。'}
 $componentOrder | Where-Object {$_ -in $items}
}
function Assert-NoRedirect([string]$Path){
 $node=[IO.Path]::GetFullPath($Path)
 while($node){
  if((Test-Path -LiteralPath $node) -and ([IO.File]::GetAttributes($node) -band [IO.FileAttributes]::ReparsePoint)){throw "不支持重定向路径 $node"}
  $node=[IO.Path]::GetDirectoryName($node)
 }
}
function Assert-Closed([string]$Player,[string]$Root){
 $running=Get-Process PotPlayerMini64,PotTrace,PotTrace.BeautyPreview,PotTrace.FaceHost -ErrorAction SilentlyContinue |
  Where-Object {$_.Path -and ($_.Path.StartsWith($Player+'\',[StringComparison]::OrdinalIgnoreCase) -or $_.Path.StartsWith($Root+'\',[StringComparison]::OrdinalIgnoreCase))}
 if($running){throw '请先退出此目录的 PotPlayer、PotTrace（含托盘）和美颜面板。'}
}
function Get-StudioPaths([string]$Player){
 $dir=Join-Path $Player 'Extension\Playback\Statistics'
 @{'ReShade64.dll'="$dir\ReShade64.dll";'PotTrace.StudioStart.dll'="$dir\PotTrace.StudioStart.dll";
   'PotTraceFace.addon64'="$Player\PotTraceFace.addon64";'ReShade.ini'="$Player\ReShade.ini"}
}
function Assert-StudioOwnership([string]$Player,$State,[bool]$Enable){
 $installed=$State.Components -contains 'Beauty'
 if(!$installed -and !$Enable){return}
 $paths=Get-StudioPaths $Player
 foreach($name in $studioNames){
  $path=$paths[$name]
  Assert-NoRedirect $path
  if(!(Test-Path -LiteralPath $path)){continue}
  if(!$installed -or !$State.StudioHashes.$name){throw "已有未登记的 $name ，已保留原文件。"}
  if($name -eq 'ReShade.ini'){
   # ReShade rewrites this file on first launch.
   if(!([IO.File]::ReadAllLines($path) -ccontains 'Owner=PotTraceStudio')){throw 'ReShade.ini 已失去所有权标记。'}
  }elseif((Get-FileHash -LiteralPath $path).Hash -ne $State.StudioHashes.$name){throw "$name 已被外部修改，文件已保留。"}
 }
 if($Enable){
  foreach($name in 'd3d9.dll','dxgi.dll','ReShadePreset.ini'){
   if(Test-Path -LiteralPath "$Player\$name"){throw "发现其他图形配置 $name ，请先处理冲突。"}
  }
  foreach($addon in Get-ChildItem -LiteralPath $Player -File -Force -Filter '*.addon*'){
   if($addon.Name -ne 'PotTraceFace.addon64'){throw "发现其他 ReShade 插件 $($addon.Name)"}
  }
 }
}
function Assert-StudioPlayer([string]$Player){
 $ini=Join-Path $Player 'PotPlayerMini64.ini'
 $exe=Join-Path $Player 'PotPlayerMini64.exe'
 $core=(Get-FileHash -LiteralPath "$Player\PotPlayer64.dll").Hash
 if((Get-FileHash -LiteralPath $exe).Hash -ne '6F0F63BEE95D6715E0656F8B0BCBCCE0CC3B27F03F012C8B8C4C34557A2E1CB7'){
  throw '播放器启动程序未通过 Studio 版本检查。'
 }
 if($core -eq 'B72FDFE269DF2062502897E752A0E83A5DB938975A62D8F31D441F7D3E83461E' -and ![IO.File]::Exists($ini)){
  $user=[Microsoft.Win32.Registry]::CurrentUser
  $meta=$user.OpenSubKey('Software\DAUM\PotPlayer64')
  $settings=$user.OpenSubKey('Software\DAUM\PotPlayerMini64\Settings')
  try{
   if(!$meta -or $meta.GetValue('ProgramPath') -ne $exe -or !$settings -or
      $settings.GetValue('VideoRen2') -ne 15 -or $settings.GetValueKind('VideoRen2') -ne [Microsoft.Win32.RegistryValueKind]::DWord){
    throw 'Studio 需要当前用户登记的 1.7.23172.0 和内置 D3D11 渲染器。'
   }
   return
  }finally{
   if($settings){$settings.Dispose()}
   if($meta){$meta.Dispose()}
  }
 }
 if($core -ne 'A8DB6C0503449A5E83C3F053AA1E1671A23C06C33A1F36A5EC4E92CDE6D23D12' -or ![IO.File]::Exists($ini)){
  throw 'Studio 仅支持 1.7.22859.0 默认 EVR（INI）或 1.7.23172.0 内置 D3D11（注册表）。'
 }
 $profileText=Read-PlayerIni $ini
 if(!$profileText -or $profileText -match '(?im)^\s*VideoRen2\s*='){
  throw 'Studio 在 1.7.22859.0 上需要默认 EVR 配置。'
 }
}
function Assert-Digest([string]$Path,[string]$Hash){
 if($Hash -notmatch '^[a-f0-9]{64}$' -or !(Test-Path -LiteralPath $Path -PathType Leaf) -or (Get-FileHash -LiteralPath $Path).Hash -ne $Hash){
  throw "文件校验失败 $([IO.Path]::GetFileName($Path))"
 }
}
function Copy-ZipMember($Archive,[string]$Member,[string]$Target){
 $entry=$Archive.GetEntry($Member)
 if(!$entry -or $entry.Length -gt 80000000){throw "压缩包内容异常 $Member"}
 $inputStream=$entry.Open()
 try{
  $output=[IO.File]::Open($Target,'CreateNew','Write')
  try{$inputStream.CopyTo($output)}finally{$output.Dispose()}
 }finally{$inputStream.Dispose()}
}
function Install-Resources([string]$Source,[string]$Cache,[string]$Destination,[string[]]$Selection,[bool]$Download,[bool]$Full){
 Add-Type -AssemblyName System.IO.Compression,System.IO.Compression.FileSystem
 $graphics="$Destination\ReShade64.dll"
 if($Full){$Cache="$Source\offline"}
 if(!$Cache){$Cache="$Source\offline"}
 if(Test-Path -LiteralPath "$Cache\ReShade64.dll"){
  [IO.File]::Copy("$Cache\ReShade64.dll",$graphics)
 }else{
  $setup="$Cache\ReShade_Setup_6.9.0_Addon.exe"
  Assert-Digest $setup '838cff900d7a3f43825ec53bdeb48cf16db0583096005b05d144f0336312bddc'
  # Skip the PE stub in the pinned self-extracting archive. Do not start setup.
  $bytes=[IO.File]::ReadAllBytes($setup)
  $stream=[IO.MemoryStream]::new($bytes,156160,$bytes.Length-156160,$false)
  try{
   $archive=[IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Read)
   try{Copy-ZipMember $archive 'ReShade64.dll' $graphics}finally{$archive.Dispose()}
  }finally{$stream.Dispose()}
 }
 Assert-Digest $graphics '3077d9683d2a567dc86c2d936d817b6e9cb7bdd31f060eb8223f6abd6addc75b'
 if($Selection -notcontains 'Face'){return}
 $entries=Get-Content -LiteralPath "$Source\Assets.json" -Encoding UTF8 -Raw | ConvertFrom-Json
 if($entries.Count -ne $modelFiles.Count -or (Compare-Object $modelFiles $entries.Name)){throw 'AI 组件清单不完整。'}
 $modelDir="$Destination\models"
 [void][IO.Directory]::CreateDirectory($modelDir)
 $wheel=$null
 $temp="$Destination\download.whl"
 $client=New-Object Net.WebClient
 try{
  foreach($item in $entries){
   $name=$item.Name
   $kind=if($name -like 'pose_*'){'Body'}elseif($name -like '*.onnx' -or $name -in 'SFace-LICENSE','ORT-LICENSE'){'Person'}else{'Face'}
   if($kind -notin $Selection){continue}
   $target="$modelDir\$name"
   if(Test-Path -LiteralPath "$Cache\$name"){[IO.File]::Copy("$Cache\$name",$target)}
   elseif(!$Full -and $Download){
    if($item.Url -cnotmatch '^https://(files\.pythonhosted\.org|storage\.googleapis\.com|media\.githubusercontent\.com|raw\.githubusercontent\.com)/'){throw '未知组件来源。'}
    if($item.Member){
     if(!$wheel){
      $client.DownloadFile($item.Url,$temp)
      Assert-Digest $temp $item.ArchiveHash
      $wheel=[IO.Compression.ZipFile]::OpenRead($temp)
     }
     Copy-ZipMember $wheel $item.Member $target
    }else{$client.DownloadFile($item.Url,$target)}
   }else{throw "缺少 $name ，请选择完整资源目录或允许下载模型。"}
   Assert-Digest $target $item.Hash
  }
 }finally{
  $client.Dispose()
  if($wheel){$wheel.Dispose()}
  [IO.File]::Delete($temp)
 }
}

function Get-ActivationPaths([string]$Player,[string]$Root,[bool]$WithStudio,[bool]$WithMenu){
 $plugin="$Player\Extension\Playback\Statistics"
 $map=@{'app.lnk'="$Root\播放统计.lnk"}
 foreach($file in 'PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as','PotTrace.Collector.ax','pottrace-collector.ini','pottrace-bridge.ini','pottrace-install.json'){
  $map[$file]="$plugin\$file"
 }
 if($WithMenu){$map['menu.lnk']=Join-Path ([Environment]::GetFolderPath('Programs')) 'PotTrace 播放统计.lnk'}
 if($WithStudio){$map+=Get-StudioPaths $Player}
 $map
}
function Read-Activation($Paths){
 $result=@{}
 foreach($key in $Paths.Keys){
  $path=$Paths[$key]
  Assert-NoRedirect $path
  $result[$key]=if([IO.File]::Exists($path)){[IO.File]::ReadAllBytes($path)}else{$null}
 }
 $result
}
function Restore-Activation($Paths,$Snapshot){
 foreach($key in @($Paths.Keys | Where-Object {$_ -ne 'pottrace-install.json'})+@('pottrace-install.json')){
  $path=$Paths[$key]
  if($null -eq $Snapshot[$key]){[IO.File]::Delete($path)}
  elseif(![IO.File]::Exists($path) -or [Convert]::ToBase64String([IO.File]::ReadAllBytes($path)) -cne [Convert]::ToBase64String($Snapshot[$key])){
   [IO.File]::WriteAllBytes($path,$Snapshot[$key])
  }
 }
}
function Save-Activation([string]$Directory,$Snapshot){
 [void][IO.Directory]::CreateDirectory($Directory)
 $hashes=@{}
 foreach($key in $Snapshot.Keys){
  if($null -ne $Snapshot[$key] -and $key -ne 'ReShade.log'){
   [IO.File]::WriteAllBytes("$Directory\$key",$Snapshot[$key])
   $hashes[$key]=(Get-FileHash -LiteralPath "$Directory\$key").Hash
  }
 }
 $hashes
}
function Assert-OwnedApps($State,[string]$Root){
 foreach($file in $State.AppFiles){
  $path=[IO.Path]::GetFullPath($file)
  if(!$path.StartsWith("$Root\versions\",[StringComparison]::OrdinalIgnoreCase) -or $path -ne $file -or $path.Substring($Root.Length).Contains(':')){throw '程序路径超出安装目录。'}
 }
 foreach($dir in @($State.AppFiles | ForEach-Object {[IO.Path]::GetDirectoryName($_)} | Sort-Object -Unique)){Assert-NoRedirect $dir}
}
function Get-StudioLog([string]$Player){
 $path="$Player\ReShade.log"
 if(Test-Path -LiteralPath $path -PathType Leaf){
  Assert-NoRedirect $path
  $first=Get-Content -LiteralPath $path -TotalCount 1 -Encoding UTF8
  if(!$first -or !$first.Contains('Initializing crosire') -or !$first.Contains("$Player\Extension\Playback\Statistics\ReShade64.dll")){throw '发现其他 ReShade.log，已保留文件。'}
  $path
 }
}
