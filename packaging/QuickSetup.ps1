param(
 [Parameter(Mandatory=$true)][ValidateSet('RestoreEnvironment','Install','Uninstall','Manage','Rollback','Diagnose','Shortcut')][string]$Action,
 [Parameter(Position=0)][AllowEmptyString()][string]$PotPlayerPath,
 [ValidateSet('zh-CN','en-US','auto')][string]$Language='zh-CN',
 [switch]$ConfigureEnvironment,
 [string]$ReportPath,
 [string]$ShortcutHotkey
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Language.ps1"
Set-SetupLanguage $Language
$interactive=!$PotPlayerPath
function Select-PlayerDirectory {
 Add-Type -AssemblyName System.Windows.Forms
 $picker=New-Object System.Windows.Forms.OpenFileDialog
 try{
  $picker.Title=(Get-SetupText '选择目标 PotPlayer 的 PotPlayerMini64.exe')
  $picker.Filter=(Get-SetupText '64 位 PotPlayer|PotPlayerMini64.exe')
  $registered=(Get-ItemProperty -LiteralPath 'HKCU:\Software\DAUM\PotPlayer64' -Name ProgramPath -ErrorAction SilentlyContinue).ProgramPath
  $registeredFolder=if($registered -and [IO.Path]::IsPathRooted($registered)){Split-Path -Parent $registered}
  foreach($folder in @($registeredFolder,(Join-Path $env:ProgramFiles 'DAUM\PotPlayer'),(Join-Path $env:ProgramFiles 'PotPlayer'))){
   if($folder -and (Test-Path -LiteralPath (Join-Path $folder 'PotPlayerMini64.exe'))){$picker.InitialDirectory=$folder;break}
  }
  if($picker.ShowDialog() -ne 'OK'){return}
  return (Split-Path -Parent $picker.FileName)
 }finally{$picker.Dispose()}
}
if($interactive){$PotPlayerPath=Select-PlayerDirectory;if(!$PotPlayerPath){return}}
$PotPlayerPath=[IO.Path]::GetFullPath($PotPlayerPath).TrimEnd('\')
. "$PSScriptRoot\Components.ps1"
if($Action -eq 'Shortcut'){
 if(!$PSBoundParameters.ContainsKey('ShortcutHotkey')){throw (Get-SetupText '请用 -ShortcutHotkey 指定启动热键、None 或 Default。')}
 $null=Set-PotMenuHotkey $PotPlayerPath $ShortcutHotkey
 Write-Output (Get-SetupText '已保存启动热键，其他设置未变。')
 return
}
. "$PSScriptRoot\CollectorConfig.ps1"
$manage=$Action -eq 'Manage' -or ($interactive -and $Action -eq 'Install')
if($manage -or $Action -eq 'Diagnose'){
 try{
  $manifest=Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
  if(!$manifest.Files){throw 'Invalid manifest'}
 }
 catch{throw (Get-SetupText '[Package] 无法读取 manifest.json，请重新完整解压安装包。')}
 if($Action -eq 'Diagnose'){
  $result=Get-PlayerCompatibility $PotPlayerPath $manifest
  if($ReportPath){Export-CompatibilityReport $result $ReportPath}
  $result.Checks | ForEach-Object {"[$($_.Scope)/$($_.Status)/$($_.Id)] $($_.Message) $($_.Advice)"}
  return
 }
 . "$PSScriptRoot\Manager.ps1"
}
$failure=$null
do{
 $options=@{}
 if($PSBoundParameters.ContainsKey('ShortcutHotkey')){$options.ShortcutHotkey=$ShortcutHotkey}
 if($ConfigureEnvironment -and !$manage){$options.ConfigureEnvironment=$true}
 if($Action -eq 'RestoreEnvironment'){
  $state=Get-Content -LiteralPath "$PotPlayerPath\Extension\Playback\Statistics\pottrace-install.json" -Encoding UTF8 -Raw | ConvertFrom-Json
  Restore-PlayerEnvironment $PotPlayerPath $state
  Write-Output (Get-SetupText '已还原配置。播放统计和图像功能将按还原后的设置运行。')
  return
 }
 if($manage){
  $record="$PotPlayerPath\Extension\Playback\Statistics\pottrace-install.json"
  $state=$null
  try{
   Assert-NoRedirect $record
   if(Test-Path -LiteralPath $record){$state=Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json}
  }catch{$state=$null} # Manager reports the invalid record and disables installation.
  $options=Show-ComponentManager $PotPlayerPath $manifest $state $failure @options
  if(!$options){return}
  if($options.Action -eq 'Reselect'){
   $newTarget=Select-PlayerDirectory
   if($newTarget){$PotPlayerPath=$newTarget;$failure=$null}
   continue
  }
  $Action=$options.Action
  $options.Remove('Action')
 }
 try{
  if($Action -eq 'Install'){
   & "$PSScriptRoot\Install.ps1" -PotPlayerPath $PotPlayerPath -QuickShortcut @options
  }elseif($Action -eq 'Rollback'){
   & "$PSScriptRoot\Rollback.ps1" -PotPlayerPath $PotPlayerPath
  }else{
   & "$PSScriptRoot\Uninstall.ps1" -PotPlayerPath $PotPlayerPath
  }
  return
 }catch{
  $failure=Get-SetupFailure $Action $_.Exception
  $message="[$($failure.Id)] $($failure.Message) $($failure.Advice)"+[Environment]::NewLine+$_.Exception.Message
  if(!$manage){throw $message}
  [void][Windows.MessageBox]::Show($message,(Get-SetupText 'PotTrace · 操作未完成'),'OK','Warning')
 }
}while($manage)
