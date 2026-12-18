# Backup only the previous renderer value (null = missing). Never restore an entire
# profile: volume, filters, presets and history may have changed in the meantime.
function Read-RendererBackup([string]$Path){
 Assert-NoRedirect $Path
 $saved=Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
 if($saved.Schema -ne 1 -or ($saved.PSObject.Properties.Name -join ',') -cne 'Schema,Before,After'){throw (Get-SetupText '无法识别渲染器备份。')}
 foreach($v in $saved.Before,$saved.After){
  if($null -ne $v -and (($v -isnot [int] -and $v -isnot [long]) -or $v -lt 0 -or $v -gt [int]::MaxValue)){throw (Get-SetupText '备份中的渲染器值无效。')}
 }
 return $saved
}
function Write-RendererValue($Player,$Backend,$Config,$Value){
 if($Backend -eq 'INI'){
  $text=$Config.Parsed.WithRenderer($Value)
  Save-PlayerIni "$Player\PotPlayerMini64.ini" $Config.Text $text
 }else{
  if([IO.File]::Exists("$Player\PotPlayerMini64.ini") -or !(Test-RegisteredPlayer "$Player\PotPlayerMini64.exe")){throw (Get-SetupText '播放器登记或配置来源已变化。')}
  $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("$profileKey\Settings",$true)
  try{
   if(!$key -or $key.GetValue('VideoRen2') -ne $Config.Value -or
     ($null -ne $Config.Value -and $key.GetValueKind('VideoRen2') -ne 'DWord')){throw (Get-SetupText '渲染器设置已变化或无法写入。')}
   if($null -eq $Value){$key.DeleteValue('VideoRen2')}
   else{$key.SetValue('VideoRen2',[int]$Value,[Microsoft.Win32.RegistryValueKind]::DWord)}
  }finally{if($key){$key.Dispose()}}
 }
}
function Invoke-RendererChange([string]$Player,$Manifest,$Expected,[switch]$Undo){
 $ErrorActionPreference='Stop'
 $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
 $result=Get-PlayerCompatibility $Player $Manifest
 if($result.Token -cne $Expected.Token -or ($Undo -and !$result.CanUndo) -or (!$Undo -and !$result.CanRepairRenderer)){
  throw (Get-SetupText '当前条件不允许此操作，或配置在确认后改变。请重新检测。')
 }
 $backend=$result.Backend
 $backup=Get-RendererBackupPath $Player $result.Version $backend
 Assert-NoRedirect $backup
 $config=Read-RendererProfile $Player $backend
 $token=$config.Token
 if($Undo){
  $token=Get-SetupToken ($token+'|'+(Get-FileHash -LiteralPath $backup).Hash)
  $saved=Read-RendererBackup $backup
  if($saved.After -ne $config.Value){throw (Get-SetupText '当前值与修复记录不一致。')}
  $value=$saved.Before
 }else{$value=if($result.Version -eq '1.7.23172.0'){15}else{$null}}
 if((Get-SetupToken "$Player|$($result.Version)|$backend|$token") -cne $result.Token){throw (Get-SetupText '配置已改变，请重新检测。')}
 if(!$Undo){
  [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($backup))
  $json=[ordered]@{Schema=1;Before=$config.Value;After=$value} | ConvertTo-Json -Compress
  $stream=[IO.File]::Open($backup,'CreateNew','Write','None')
  try{
   $bytes=[Text.Encoding]::UTF8.GetBytes($json)
   $stream.Write($bytes,0,$bytes.Length)
   $stream.Flush($true)
  }finally{$stream.Dispose()}
 }
 try{
  Assert-Closed $Player "$env:LOCALAPPDATA\Programs\PotTrace"
  Write-RendererValue $Player $backend $config $value
  $actual=Read-RendererProfile $Player $backend
  if($actual.Value -ne $value){throw (Get-SetupText '写入后复核未通过。')}
 }catch{
  $failure=$_
  if(!$Undo){
   $now=Read-RendererProfile $Player $backend
   if($now.Token -ceq $config.Token){[IO.File]::Delete($backup)}
  }
  throw $failure
 }
 if($Undo){[IO.File]::Delete($backup)}
}
