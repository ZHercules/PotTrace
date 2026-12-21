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
# Only numeric probe data, known reason codes and authored text can reach diagnostics.
# Never include exception messages, process output or a local path in a report.
function Get-DesktopRuntimeAdvice($Probe,[string]$Edition){
 if($Probe.Stage -eq 'Timeout'){
  return (Get-SetupText '请在本地磁盘重试，检查安全软件扫描记录及系统负载。')
 }
 if($Probe.CodeKind -eq 'Win32'){
  if($Probe.Code -in 2,3){return (Get-SetupText '未找到检测程序或目录。请检查解压目录和安全软件隔离记录。')}
  if($Probe.Code -in 5,225,226,577,740,1260){return (Get-SetupText '请核对执行权限、应用控制策略及安全软件拦截记录。')}
  if($Probe.Code -in 193,216){return (Get-SetupText '无法加载此程序。请核对 x64 架构和安装包完整性。')}
  if($Probe.Code -eq 206){return (Get-SetupText '请将安装包解压到较短的本地路径再试。')}
 }
 if($Probe.CodeKind -eq 'ExitCode'){
  if($Probe.Cause -eq 'WindowsCET'){
   return (Get-SetupText 'Windows 对 CET 硬件堆栈保护的支持不完整。请安装 Windows 更新，重启后重新检测。')
  }
  if($Probe.HexCode -in '0x80008082','0x80008083','0x80008084','0x80008096'){
   if($Edition -eq 'Lite'){return (Get-SetupText '请修复 .NET 10 Desktop Runtime x64 或改用 Full。')}
   return (Get-SetupText 'Full 已自带 .NET。请检查运行时组件加载错误及安全软件隔离记录。')
  }
  if($Probe.HexCode -in '0xC0000135','0xC0000139','0xC000007B'){
   return (Get-SetupText '可能缺少 DLL 或版本不兼容。请在事件查看器的 Windows 日志 → 应用程序中核对故障模块。')
  }
 }
 return (Get-SetupText '请在事件查看器的 Windows 日志 → 应用程序中查找本次检测时的 PotTrace.exe 错误。')
}
function Get-DesktopRuntimeCheck([string]$AppDirectory,[string]$Edition,[ValidateRange(1,60000)][int]$TimeoutMs=15000){
 # Check the exact apphost shipped with this package. PATH may select a different SDK.
 $ErrorActionPreference='Stop'
 $info=[pscustomobject]@{Stage='Start';CodeKind=$null;Code=$null;HexCode=$null;Cause=$null;ElapsedMs=0;TimeoutMs=$TimeoutMs}
 $probe=New-Object System.Diagnostics.Process
 $watch=[Diagnostics.Stopwatch]::StartNew()
 try{
  $probe.StartInfo.FileName=Join-Path $AppDirectory 'PotTrace.exe'
  $probe.StartInfo.WorkingDirectory=$AppDirectory
  $probe.StartInfo.Arguments='--check-runtime'
  $probe.StartInfo.UseShellExecute=$false
  $probe.StartInfo.CreateNoWindow=$true
  $probe.StartInfo.RedirectStandardError=$true
  $probe.StartInfo.EnvironmentVariables['DOTNET_DISABLE_GUI_ERRORS']='1'
  if($probe.Start()){
   $info.Stage='Wait'
   # Drain the pipe before waiting. A long CLR failure trace could otherwise block exit.
   $diagnostic=$probe.StandardError.ReadToEndAsync()
   if($probe.WaitForExit($TimeoutMs)){
    $info.Code=$probe.ExitCode
    $info.CodeKind='ExitCode'
    $info.Stage='Exit'
    # COR_E_EXECUTIONENGINE has other causes. Keep the exit code even if the pipe fails.
    if($info.Code -eq -2146233082){
     try{
      if($diagnostic.Wait(500) -and $diagnostic.Result.Contains("Your Windows doesn't fully support CET.")){
       $info.Cause='WindowsCET'
      }
     }catch{}
    }
   }else{
    $info.Stage='Timeout'
    # A racing exit must not turn a timeout into an unrelated start failure.
    try{if(!$probe.HasExited){$probe.Kill();[void]$probe.WaitForExit(1000)}}catch{}
   }
  }
 }catch{
  $reason=$_.Exception.GetBaseException()
  if($reason -is [ComponentModel.Win32Exception]){
   $info.CodeKind='Win32'
   $info.Code=$reason.NativeErrorCode
  }else{
   $info.CodeKind='HRESULT'
   $info.Code=$reason.HResult
  }
 }finally{
  $watch.Stop()
  $info.ElapsedMs=$watch.ElapsedMilliseconds
  $probe.Dispose()
 }
 $detail=Get-SetupText '无错误码'
 if($null -ne $info.Code){
  $info.HexCode='0x{0:X8}' -f [int]$info.Code
  $detail=switch($info.CodeKind){
   'Win32' {"Win32 $($info.Code)"}
   'HRESULT' {"HRESULT $($info.HexCode)"}
   'ExitCode' {"$($info.HexCode) ($($info.Code))"}
  }
 }
 $status='Fail'
 $advice=''
 $variant=if($Edition -eq 'Lite'){'Lite'}else{'Full'}
 $message=switch($info.Stage){
  'Start' {Get-SetupText 'PotTrace {0} 检测程序无法启动（{1}，{2} 毫秒）。' $variant $detail $info.ElapsedMs}
  'Wait' {Get-SetupText '等待 PotTrace {0} 检测结果失败（{1}，{2} 毫秒）。' $variant $detail $info.ElapsedMs}
  'Timeout' {Get-SetupText 'PotTrace {0} 运行时检测超时（上限 {1} 毫秒，耗时 {2} 毫秒）。' $variant $TimeoutMs $info.ElapsedMs}
  'Exit' {
   if($info.Code -eq 0){
    $status='Pass'
    Get-SetupText '桌面运行时启动成功。'
   }else{
    Get-SetupText 'PotTrace {0} 检测程序异常退出（退出码 {1}，{2} 毫秒）。' $variant $detail $info.ElapsedMs
   }
  }
 }
 if($status -eq 'Fail'){$advice=Get-DesktopRuntimeAdvice $info $variant}
 [pscustomobject]@{Id='Runtime';Scope='Core';Status=$status;Message=$message;Advice=$advice;Probe=$info}
}
function Assert-DesktopRuntime([string]$AppDirectory,[string]$Edition){
 $check=Get-DesktopRuntimeCheck $AppDirectory $Edition
 if($check.Status -ne 'Pass'){
  $failure=[InvalidOperationException]::new("$($check.Message) $($check.Advice)")
  $failure.Data['PotTrace.RuntimeCheck']=$check
  throw $failure
 }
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
