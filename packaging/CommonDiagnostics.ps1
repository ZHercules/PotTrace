. "$PSScriptRoot\Environment.ps1"
. "$PSScriptRoot\Maintenance.ps1"
# Shared diagnostics. Export only authored messages and validated metadata.
function Assert-NoRedirect([string]$Path){
 $node=[IO.Path]::GetFullPath($Path)
 while($node){
  if((Test-Path -LiteralPath $node) -and ([IO.File]::GetAttributes($node) -band [IO.FileAttributes]::ReparsePoint)){throw (Get-SetupText '不支持重定向路径 {0}' $node)}
  $node=[IO.Path]::GetDirectoryName($node)
 }
}
function Get-SetupToken([string]$Text){
 $sha=[Security.Cryptography.SHA256]::Create()
 try{[BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::Unicode.GetBytes($Text))).Replace('-','')}finally{$sha.Dispose()}
}
function Get-LegacyAppVariant([string]$App){
 Assert-NoRedirect "$App\PotTrace.exe"
 # Legacy releases have no Variant field. Identify the actual apphost, not the running OS.
 $hostDigest=(Get-FileHash -LiteralPath "$app\PotTrace.exe").Hash
 switch($hostDigest){
  '26D2A26B6796FA274708E851E621B555E7FE0109BDD98BB4668B6AA34664C356' {'win11'}
  'C5EAAA735989E10DA30A0719144F8F8B2F877E3F369BBA235F46B2384B1F4964' {'win11'}
  'F23C1573886E96AC7662E0ADA349D6645BD6DD3772EF25AA2664F21F2050F2E6' {'win10'}
  '8D90D20EC317BB4401C3330F6CE9649FD1CA36F5382641A442BE067C303B3A24' {'win11'}
  default {throw '[Build] Unknown legacy apphost. Use a verified complete package.'}
 }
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
  $status='Fail'
  $message=(Get-SetupText '已安装版本无法识别，安装包为 v{0}。' $PackageVersion)
  $advice=(Get-SetupText '请核对原安装登记并备份统计数据。')
 }else{
  $order=[PotTrace.Versioning.ReleaseVersion]::Compare($PackageVersion,$installed)
  if($order -gt 0){
   $action='Upgrade'
   $message=(Get-SetupText '升级 PotTrace　v{0} → v{1}' $installed $PackageVersion)
   if([PotTrace.Versioning.ReleaseVersion]::Compare($PackageVersion,'0.4.0') -ge 0 -and
      [PotTrace.Versioning.ReleaseVersion]::Compare($installed,'0.3.3') -lt 0){
    $status='Fail'
    $advice=Get-SetupText '请先升级到 v0.3.3 或 v0.3.4。'
   }
  }elseif($order -lt 0){
   $action='Downgrade'
   $status='Fail'
   $message=(Get-SetupText '降级 PotTrace　v{0} → v{1}' $installed $PackageVersion)
   $advice=(Get-SetupText '不支持降级。请使用当前版本修复或更新到更高版本。')
  }else{
   $action='Same'
   $message=(Get-SetupText '同版本 v{0}，可修复或调整组件。' $installed)
  }
 }
 [pscustomobject]@{Action=$action;InstalledVersion=$installed;Message=$message;Status=$status;Advice=$advice}
}
function Assert-ForwardVersion([string]$PackageVersion,$State){
 $plan=Get-InstallVersionPlan $PackageVersion $State
 if($plan.Status -eq 'Fail'){throw "[PotTraceVersion] $($plan.Message) $($plan.Advice)"}
}
function Export-CompatibilityReport($Result,[string]$Path){
 $path=[IO.Path]::GetFullPath($Path)
 if([IO.Path]::GetExtension($path) -ne '.json' -or $path.Substring(2).Contains(':')){throw (Get-SetupText '请另存为新的 JSON 文件。')}
 Assert-NoRedirect $path
 $safe=$Result | Select-Object Package,InstalledVersion,VersionAction,Version,Backend,CoreReady,StudioInstallable,StudioReady,CanFix,CanUndo,Checks
 $json=ConvertTo-Json -InputObject $safe -Depth 5
 $stream=[IO.File]::Open($path,'CreateNew','Write','None')
 try{
  $bytes=[Text.Encoding]::UTF8.GetBytes($json)
  $stream.Write($bytes,0,$bytes.Length)
 }finally{$stream.Dispose()}
}

function Test-X64Image([string]$Path,[bool]$Dll=$false){
 Assert-NoRedirect $Path
 $reader=[IO.BinaryReader]::new([IO.File]::OpenRead($Path))
 try{
  if($reader.ReadUInt16() -ne 0x5a4d){return $false}
  $reader.BaseStream.Position=0x3c
  $offset=$reader.ReadInt32()
  if($offset -lt 64 -or $offset -gt $reader.BaseStream.Length-26){return $false}
  $reader.BaseStream.Position=$offset
  if($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664){return $false}
  $reader.BaseStream.Position=$offset+22
  $flags=$reader.ReadUInt16()
  return ([bool]($flags -band 0x2000) -eq $Dll -and ($flags -band 2) -and $reader.ReadUInt16() -eq 0x20b)
 }finally{$reader.Dispose()}
}

function Test-SetupSystem {
 $osBuild=[Environment]::OSVersion.Version.Build

  if(![Environment]::Is64BitProcess -or ![Environment]::Is64BitOperatingSystem){
   Add-Check System Core Fail (Get-SetupText '需要 64 位 Windows 和 64 位 PowerShell。') (Get-SetupText '用系统的 64 位 Windows PowerShell 运行安装包。')
  }elseif($osBuild -lt 22000){
   Add-Check System Core Warn (Get-SetupText 'Windows Build {0}，未完成此系统验收。' $osBuild) (Get-SetupText '当前验证范围为 Windows 11 x64。')
  }else{Add-Check System Core Pass (Get-SetupText 'Windows Build {0} · 64 位宿主' $osBuild)}
 }
function Test-SetupGraphics([bool]$modern){
    $gpu=(Get-SetupText '未能调用图形 API')
    try{
     if(!('PotTrace.Compatibility.GraphicsProbe' -as [type])){Add-Type -Path "$PSScriptRoot\GraphicsProbe.cs"}
     $gpu=[PotTrace.Compatibility.GraphicsProbe]::Check($modern)
    }catch{}
    if($gpu -like 'D3D*'){Add-Check GPU Studio Pass (Get-SetupText '系统图形测试通过 · {0}' $gpu)}
    else{Add-Check GPU Studio Warn (Get-SetupText '图形能力未确认 · {0}' $gpu) (Get-SetupText '请在本地图形会话复测并检查显卡驱动。')}
    return $gpu
}
function Test-LiveGraphics([string]$exe,[bool]$modern){
    $api=0
    try{
     $players=@(Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($exe)) -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq $exe})
     if($players.Count -eq 1){$api=[PotTrace.Compatibility.GraphicsProbe]::Observe($players[0].Id,$players[0].StartTime.ToFileTimeUtc())}
    }catch{}
    if($api -in 9,11){
     if(($api -eq 11) -eq $modern){Add-Check Live Studio Pass (Get-SetupText '视频窗口已观测到 D3D{0} 新帧。' $api)}
     else{Add-Check Live Studio Warn (Get-SetupText '视频窗口实测 D3D{0}，与预期不同。' $api) (Get-SetupText '检查当前预设或渲染器回退。')}
    }else{Add-Check Live Studio Info (Get-SetupText '实播未确认。') (Get-SetupText '安装新版 Studio 后，打开美颜并播放本地 SDR 视频，再点重新检测。')}
}
function Add-Check($Id,$Scope,$Status,$Message,$Advice=''){
  $checks.Add([pscustomobject]@{Id=$Id;Scope=$Scope;Status=$Status;Message=$Message;Advice=$Advice})
 }
