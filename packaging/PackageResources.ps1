$graphicsDigest='3077d9683d2a567dc86c2d936d817b6e9cb7bdd31f060eb8223f6abd6addc75b'
$graphicsSetupDigest='838cff900d7a3f43825ec53bdeb48cf16db0583096005b05d144f0336312bddc'
# Shared by PotPlayer and mpv setup. Language.ps1 supplies Get-SetupText.
function Test-ManagedHistory([string]$DataDirectory){
 # Match PrivacyVault.Exists, including a surviving machine binding when a
 # portable directory has been removed and is being recreated at the same path.
 $root=[IO.Path]::GetFullPath($DataDirectory)
 if($root.Length -gt [IO.Path]::GetPathRoot($root).Length){$root=$root.TrimEnd('\')}
 foreach($name in 'privacy.enabled','privacy.capture','vault','public'){
  if(Test-Path -LiteralPath (Join-Path $root $name) -ErrorAction Stop){return $true}
 }
 $hash=[Security.Cryptography.SHA256]::Create()
 try{$id=[BitConverter]::ToString($hash.ComputeHash([Text.Encoding]::UTF8.GetBytes($root.ToUpperInvariant()))).Replace('-','')}
 finally{$hash.Dispose()}
 $local=[Environment]::GetFolderPath('LocalApplicationData')
 if(!$local){throw (Get-SetupText '无法确认数据目录的兼容性。请保留原数据并使用兼容版本。')}
 return Test-Path -LiteralPath (Join-Path $local "PotTrace\VaultBindings\$id.binding") -ErrorAction Stop
}
function Assert-HistoryCompatibility([string]$DataDirectory,[string]$AppDirectory){
 if(!(Test-ManagedHistory $DataDirectory)){return}
 # Never launch the candidate against the data directory to discover support.
 # A version number or explicit downgrade switch cannot authorize a conversion.
 $message=Get-SetupText '无法确认数据目录的兼容性。请保留原数据并使用兼容版本。'
 if(!$AppDirectory){throw $message}
 foreach($file in 'PotTrace.runtimeconfig.json','PotTrace.Storage.dll','libsodium.dll','e_sqlcipher.dll'){
  $path=Join-Path $AppDirectory $file
  if(![IO.File]::Exists($path) -or ([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)){throw $message}
 }
 try{$config=[IO.File]::ReadAllText((Join-Path $AppDirectory 'PotTrace.runtimeconfig.json')) | ConvertFrom-Json -ErrorAction Stop}
 catch{throw $message}
 if($config.runtimeOptions.configProperties.'PotTrace.HistoryFormat' -cne 'PTC1'){throw $message}
}
$modelFiles=@('libmediapipe.dll','dxcompiler.dll','LICENSE','NOTICE','face_landmarker.task','pose_landmarker_lite.task',
 'face_recognition_sface_2021dec.onnx','SFace-LICENSE','ORT-LICENSE')
function Assert-DesktopRuntime([string]$AppDirectory,[string]$Edition){
 # Use the same Windows apphost as the player. PATH may point to a different SDK or architecture.
 $probe=New-Object System.Diagnostics.Process
 try{
  $probe.StartInfo.FileName=Join-Path $AppDirectory 'PotTrace.exe'
  $probe.StartInfo.WorkingDirectory=$AppDirectory
  $probe.StartInfo.Arguments='--check-runtime'
  $probe.StartInfo.UseShellExecute=$false
  $probe.StartInfo.CreateNoWindow=$true
  $probe.StartInfo.EnvironmentVariables['DOTNET_DISABLE_GUI_ERRORS']='1'
  if(-not $probe.Start()){throw (Get-SetupText '无法启动检测程序')}
  if(-not $probe.WaitForExit(15000)){
   $probe.Kill()
   throw (Get-SetupText '运行环境检测超时')
  }
  if($probe.ExitCode -ne 0){throw (Get-SetupText '检测退出码 {0}' $($probe.ExitCode))}
 }catch{
  if($Edition -eq 'Full'){throw (Get-SetupText '内置桌面运行时启动失败，请重新解压完整安装包。')}
  throw (Get-SetupText 'PotTrace Lite 未能启动（{0}）。请安装或修复 .NET 10 Desktop Runtime x64 后重试，或直接使用自带运行时的 Full 完整版。微软下载页 https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0' $($_.Exception.Message))
 }finally{$probe.Dispose()}
}
function Assert-Digest([string]$Path,[string]$Hash){
 if($Hash -notmatch '^[a-f0-9]{64}$' -or !(Test-Path -LiteralPath $Path -PathType Leaf) -or (Get-FileHash -LiteralPath $Path).Hash -ne $Hash){
  throw (Get-SetupText '文件校验失败 {0}' $([IO.Path]::GetFileName($Path)))
 }
}
function Copy-ZipMember($Archive,[string]$Member,[string]$Target){
 $entry=$Archive.GetEntry($Member)
 if(!$entry -or $entry.Length -gt 80000000){throw (Get-SetupText '压缩包内容异常 {0}' $Member)}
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
  Assert-Digest $setup $graphicsSetupDigest
  # Skip the PE stub in the pinned self-extracting archive. Do not start setup.
  $bytes=[IO.File]::ReadAllBytes($setup)
  $stream=[IO.MemoryStream]::new($bytes,156160,$bytes.Length-156160,$false)
  try{
   $archive=[IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Read)
   try{Copy-ZipMember $archive 'ReShade64.dll' $graphics}finally{$archive.Dispose()}
  }finally{$stream.Dispose()}
 }
 Assert-Digest $graphics $graphicsDigest
 if($Selection -notcontains 'Face'){return}
 $entries=Get-Content -LiteralPath "$Source\Assets.json" -Encoding UTF8 -Raw | ConvertFrom-Json
 if($entries.Count -ne $modelFiles.Count -or (Compare-Object $modelFiles $entries.Name)){throw (Get-SetupText 'AI 组件清单不完整。')}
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
    if($item.Url -cnotmatch '^https://(files\.pythonhosted\.org|storage\.googleapis\.com|media\.githubusercontent\.com|raw\.githubusercontent\.com)/'){throw (Get-SetupText '未知组件来源。')}
    if($item.Member){
     if(!$wheel){
      $client.DownloadFile($item.Url,$temp)
      Assert-Digest $temp $item.ArchiveHash
      $wheel=[IO.Compression.ZipFile]::OpenRead($temp)
     }
     Copy-ZipMember $wheel $item.Member $target
    }else{$client.DownloadFile($item.Url,$target)}
   }else{throw (Get-SetupText '缺少 {0} ，请选择完整资源目录或允许下载模型。' $name)}
   Assert-Digest $target $item.Hash
  }
 }finally{
  $client.Dispose()
  if($wheel){$wheel.Dispose()}
  [IO.File]::Delete($temp)
 }
}
