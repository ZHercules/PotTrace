. "$PSScriptRoot\Language.ps1"
# Shared by setup, maintenance and uninstall. Only fixed destinations can be activated.
$studioNames=@('PotTrace.StudioStart.dll','ReShade64.dll','PotTraceFace.addon64','ReShade.ini')
$componentOrder=@('Core','Beauty','Face','Body','Person')
$studioPayload=@('Assets.json','ReShade-LICENSE.md','ReShade.ini','PotTraceFace.addon64','PotTrace.StudioStart.dll',
 'PlaybackStatistics - PotTrace.as','PotTrace.BeautyPreview.exe','PotTrace.BeautyPreview.dll',
 'PotTrace.BeautyPreview.deps.json','PotTrace.BeautyPreview.runtimeconfig.json','PotTrace.FaceHost.exe')
. "$PSScriptRoot\PackageResources.ps1"
function Get-Selection([string]$Product,[string[]]$Requested){
 if($Product -notin 'Standard','Studio'){throw (Get-SetupText '无法识别产品类型。')}
 $items=@('Core')
 foreach($name in $Requested -split ','){
  if(!$name){continue}
  if($name -notin $componentOrder){throw (Get-SetupText '未知组件 {0}' $name)}
  if($name -in 'Body','Person','Face'){$items+='Face'}
  if($name -ne 'Core'){$items+='Beauty'}
  $items+=$name
 }
 if($items -contains 'Beauty' -and $Product -ne 'Studio'){throw (Get-SetupText '请使用 Studio 包安装美颜和美体。')}
 $componentOrder | Where-Object {$_ -in $items}
}
function Assert-Closed([string]$Player,[string]$Root){
 $running=Get-Process PotPlayerMini64,PotTrace,PotTrace.BeautyPreview,PotTrace.FaceHost -ErrorAction SilentlyContinue |
  Where-Object {
   # Process.Path can disappear between reads when a worker exits.
   $processPath=$_.Path
   $processPath -and ($processPath.StartsWith($Player+'\',[StringComparison]::OrdinalIgnoreCase) -or
                      $processPath.StartsWith($Root+'\',[StringComparison]::OrdinalIgnoreCase))
  }
 if($running){throw (Get-SetupText '请先退出此目录的 PotPlayer、PotTrace（含托盘）和美颜面板。')}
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
  if(!$installed -or !$State.StudioHashes.$name){throw (Get-SetupText '已有未登记的 {0} ，已保留原文件。' $name)}
  if($name -eq 'ReShade.ini'){
   # ReShade rewrites this file on first launch.
   if(!([IO.File]::ReadAllLines($path) -ccontains 'Owner=PotTraceStudio')){throw (Get-SetupText 'ReShade.ini 已失去所有权标记。')}
  }elseif((Get-FileHash -LiteralPath $path).Hash -ne $State.StudioHashes.$name){throw (Get-SetupText '{0} 已被外部修改，文件已保留。' $name)}
 }
 if($Enable){
  foreach($name in 'd3d9.dll','dxgi.dll','ReShadePreset.ini'){
   if(Test-Path -LiteralPath "$Player\$name"){throw (Get-SetupText '发现其他图形配置 {0} ，请先处理冲突。' $name)}
  }
  foreach($addon in Get-ChildItem -LiteralPath $Player -File -Force -Filter '*.addon*'){
   if($addon.Name -ne 'PotTraceFace.addon64'){throw (Get-SetupText '发现其他 ReShade 插件 {0}' $($addon.Name))}
  }
 }
}
. "$PSScriptRoot\Compatibility.ps1"
. "$PSScriptRoot\RendererRepair.ps1"
function Restore-PlayerEnvironment([string]$Player,$State){
 if(!$State.Collector -or $State.Player -ne $Player -or !$State.DataRoot){throw 'Invalid PotTrace installation'}
 Assert-Closed $Player $State.InstallRoot
 Assert-OwnedApps $State $State.InstallRoot
 $backend=if($State.RegistryBackend){'Registry'}else{'INI'}
 Invoke-SetupEnvironment -Player $Player -Data $State.DataRoot -Backend $backend -Restore
}
function Get-PotCleanupOwner([string]$Player,$State){
 if(!$State.DataRoot -or !$State.InstallRoot -or $State.Player -ne $Player){return}
 $data=[IO.Path]::GetFullPath($State.DataRoot).TrimEnd('\')
 $root=[IO.Path]::GetFullPath($State.InstallRoot).TrimEnd('\')
 if($data -eq [IO.Path]::GetPathRoot($data).TrimEnd('\') -or $data -eq $Player -or $data -eq $root){return}
 $owner=Get-SetupToken ("PotTrace|"+$Player.ToUpperInvariant()+'|'+$root.ToUpperInvariant()+'|'+$data.ToUpperInvariant())
 if($owner -ceq $State.DataOwner){return $owner}
}

function Assert-PotUpdate($Manifest,$State,[string[]]$Selection){
 $plan=Get-InstallVersionPlan $Manifest.Version $State
 if($plan.Status -eq 'Fail'){throw "[PotTraceVersion] $($plan.Message) $($plan.Advice)"}
 if(!$State.Collector){return}
 $product=if($State.PackageProduct){$State.PackageProduct}else{$State.Product}
 $changed=$Manifest.Product -cne $product -or $Manifest.Edition -cne $State.Edition -or
          ($Selection -join ',') -cne ($State.Components -join ',')
 $variant=$State.Variant
 $channel=$State.Channel
 if($State.Version -ceq '0.3.3' -and !$variant -and !$channel){
  # v0.3.3 shipped only on dev. Derive the variant from the registered
  # application, never from the incoming package or the host OS.
  $app=[string]$State.ActiveDirectory
  if(!$State.InstallRoot -or [IO.Path]::GetDirectoryName($app) -ne "$($State.InstallRoot)\versions" -or
     "$app\PotTrace.exe" -notin $State.AppFiles){throw '[Record] Unverified PotPlayer installation'}
  $variant=Get-LegacyAppVariant $app
  $channel='dev'
 }
 if($Manifest.CaptureBackend -cne 'DirectShow' -or $Manifest.Variant -cne $variant -or
    $Manifest.Channel -cne $channel -or ($plan.Action -eq 'Upgrade' -and $changed)){
  throw (Get-SetupText '请使用与原安装匹配的安装包并保留原组件，更新后再调整。')
 }
}
function Get-PotMenuPath {
 Join-Path ([Environment]::GetFolderPath('Programs')) 'PotTrace 播放统计.lnk'
}
function Get-PotMenuShortcut($State){
 $path=Get-PotMenuPath
 Assert-NoRedirect $path
 if([IO.Directory]::Exists($path)){throw (Get-SetupText '开始菜单已有同名快捷方式，请先检查：{0}' $path)}
 if([IO.File]::Exists($path)){
  $link=(New-Object -ComObject WScript.Shell).CreateShortcut($path)
  if($State.MenuShortcut -ne $path -or $State.AppFiles -notcontains $link.TargetPath){
   throw (Get-SetupText '开始菜单已有同名快捷方式，请先检查：{0}' $path)
  }
  return $link
 }
}
function Get-ActivationPaths([string]$Player,[string]$Root,[bool]$WithStudio,[bool]$WithMenu){
 $plugin="$Player\Extension\Playback\Statistics"
 $map=@{'app.lnk'="$Root\播放统计.lnk"}
 foreach($file in 'PotTrace.Bridge.dll','PlaybackStatistics - PotTrace.as','PotTrace.Collector.ax','pottrace-collector.ini','pottrace-bridge.ini','pottrace-install.json'){
  $map[$file]="$plugin\$file"
 }
 if($WithMenu){$map['menu.lnk']=Get-PotMenuPath}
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
  if(!$path.StartsWith("$Root\versions\",[StringComparison]::OrdinalIgnoreCase) -or $path -ne $file -or $path.Substring($Root.Length).Contains(':')){throw (Get-SetupText '程序路径超出安装目录。')}
 }
 foreach($dir in @($State.AppFiles | ForEach-Object {[IO.Path]::GetDirectoryName($_)} | Sort-Object -Unique)){Assert-NoRedirect $dir}
}
function Get-StudioLog([string]$Player){
 $path="$Player\ReShade.log"
 if(Test-Path -LiteralPath $path -PathType Leaf){
  Assert-NoRedirect $path
  $first=Get-Content -LiteralPath $path -TotalCount 1 -Encoding UTF8
  if(!$first -or !$first.Contains('Initializing crosire') -or !$first.Contains("$Player\Extension\Playback\Statistics\ReShade64.dll")){throw (Get-SetupText '发现其他 ReShade.log，已保留文件。')}
  $path
 }
}

# Only retire a complete, verified program generation. Never delete a version directory recursively.
function Get-SupersededFiles($Previous){
 $files=@{}
 if(!$Previous.AppDigest -or [IO.Path]::GetDirectoryName($Previous.ActiveDirectory) -ne "$($Previous.InstallRoot)\versions" -or
    (Get-SetupAppDigest $Previous $files) -cne $Previous.AppDigest){throw '[Record] Unverified previous program'}
 # The old activation may also own a v0.3.4 recovery point. Its chain is independently verified.
 if($Previous.Rollback){
  try{$files+=Get-LegacySnapshotFiles $Previous}
  catch{Write-Warning '[Record] Unverified legacy files preserved.'}
 }
 $files
}
function Get-LegacySnapshotFiles($Previous){
 $digests=@{}
 if(!$Previous.Rollback -or !$Previous.PreviousAppDigest){return $digests}
 $folder="$($Previous.ActiveDirectory)\rollback"
 $record="$folder\pottrace-install.json"
 $root=$Previous.InstallRoot
 if([IO.Path]::GetDirectoryName($Previous.ActiveDirectory) -ne "$root\versions"){throw '[Rollback] Invalid active directory'}
 $owned=@{}
 foreach($path in $Previous.AppFiles){$owned[$path]=$true}
 foreach($key in $Previous.Rollback.PSObject.Properties.Name){
  if($key -ne [IO.Path]::GetFileName($key) -or $key.Contains(':')){throw '[Rollback] Unsafe snapshot'}
  $path=Join-Path $folder $key
  if(!$owned[$path]){throw '[Rollback] Unregistered snapshot'}
  Assert-NoRedirect $path
  Assert-Digest $path $Previous.Rollback.$key
  $digests.Add($path,$Previous.Rollback.$key)
 }
 if(!$digests[$record]){throw '[Rollback] Missing snapshot'}
 $older=[IO.File]::ReadAllText($record)|ConvertFrom-Json
 if($older.InstallRoot -ne $root -or $older.DataRoot -ne $Previous.DataRoot -or
    ($older.Player -and $older.Player -ne $Previous.Player) -or
    $older.ActiveDirectory -eq $Previous.ActiveDirectory -or
    [IO.Path]::GetDirectoryName($older.ActiveDirectory) -ne "$root\versions"){throw '[Rollback] Previous directory mismatch'}
 Assert-OwnedApps $older $root
 if((Get-SetupAppDigest $older $digests) -cne $Previous.PreviousAppDigest){throw '[Rollback] Previous files changed'}
 foreach($path in $digests.Keys){
  if(!$owned[$path]){throw '[Rollback] Unexpected program file'}
 }
 $digests
}
function Remove-SupersededFiles([hashtable]$Digests){
 foreach($path in $Digests.Keys){
  try{
   Assert-NoRedirect $path
   Assert-Digest $path $Digests[$path]
   [IO.File]::Delete($path)
  }catch{Write-Warning (Get-SetupText '请检查停用的文件 {0}' $path)}
 }
}
