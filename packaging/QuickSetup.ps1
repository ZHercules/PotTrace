param(
 [Parameter(Mandatory=$true)][ValidateSet('RestoreEnvironment','Install','Uninstall','Manage','Rollback','Diagnose')][string]$Action,
 [Parameter(Position=0)][AllowEmptyString()][string]$PotPlayerPath,
 [ValidateSet('zh-CN','en-US','auto')][string]$Language='zh-CN',
 [switch]$ConfigureEnvironment,[switch]$Preview,[switch]$ConfirmRemoval,
 [string]$ReportPath,[hashtable]$ResumeSelection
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
. "$PSScriptRoot\CollectorConfig.ps1"
. "$PSScriptRoot\SetupUI.ps1"
if($Preview){
 $record="$PotPlayerPath\Extension\Playback\Statistics\pottrace-install.json"
 Assert-NoRedirect $record
 $prior=if([IO.File]::Exists($record)){[IO.File]::ReadAllText($record)|ConvertFrom-Json}
 if($Action -in 'Uninstall','Rollback'){
  if(!$prior -or $prior.Player -ne $PotPlayerPath){throw '[Record] Missing installation'}
  return [pscustomobject]@{Action=$Action;Version=$prior.Version;Components=$prior.Components;KeepData=$true;RollbackAvailable=[bool]$prior.Rollback}
 }
 $manifest=[IO.File]::ReadAllText("$PSScriptRoot\manifest.json")|ConvertFrom-Json
 $selection=if($manifest.Product -eq 'Studio' -and $prior){$prior.Components}else{@('Core')}
 $result=Get-PlayerCompatibility $PotPlayerPath $manifest
 return Get-SetupPreview $result $prior $selection
}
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
$pendingSelection=$ResumeSelection
do{
 $options=@{}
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
  $options=Show-ComponentManager $PotPlayerPath $manifest $state $failure $pendingSelection
  if(!$options){return}
  if($options.Action -eq 'SwitchFull'){
   Assert-SetupFullPackage $PSScriptRoot $options.Folder potplayer
   & "$($options.Folder)\QuickSetup.ps1" -Action Manage -PotPlayerPath $PotPlayerPath -Language $potTraceSetupLocale.Code -ResumeSelection $options
   return
  }
  if($options.Action -eq 'Reselect'){
   $newTarget=Select-PlayerDirectory
   if($newTarget -and $PotPlayerPath -ne $newTarget){$PotPlayerPath=$newTarget;$failure=$null;$pendingSelection=$null}
   continue
  }
  $Action=$options.Action
  $options.Remove('Action')
  $pendingSelection=$options.Clone()
 }
 try{
  if($manage -or ($Action -eq 'Uninstall' -and ($interactive -or $ConfirmRemoval))){
   if(!$manage){
    $record="$PotPlayerPath\Extension\Playback\Statistics\pottrace-install.json"
    Assert-NoRedirect $record
    $state=[IO.File]::ReadAllText($record)|ConvertFrom-Json
   }
   $request=@{Player=$PotPlayerPath;State=$state;Selection=$options.Components}
   if($Action -eq 'Uninstall'){
    $request.Title=Get-SetupCaption '卸载 PotTrace' 'Uninstall PotTrace'
    $request.Uninstall=$true
    $request.Data=$state.DataRoot
    $request.Owner=$state.DataOwner
   }elseif($Action -eq 'Rollback'){
    $request.Rollback=$true
    $request.Title=Get-SetupCaption '回退上一版' 'Restore previous installation'
    $prior=Get-Content -LiteralPath "$($state.ActiveDirectory)\rollback\pottrace-install.json" -Raw -Encoding UTF8|ConvertFrom-Json
    $request.Note="→ v$($prior.Version)  $($prior.Product) $($prior.Edition)   $($prior.Components -join ' · ')"
   }else{
    $request.Title="PotTrace   →   v$($manifest.Version)   $($manifest.Product) $($manifest.Edition)"
    $request.Note=if($options.ConfigureEnvironment){Get-SetupText '启用详细播放统计。选装美颜时同时配置渲染器。还原或卸载时恢复原设置。'}
    if($options.DownloadModels){$request.Note+="`n"+(Get-SetupText '允许按需下载缺少的 AI 资源并校验 SHA-256')}
   }
   $approval=Show-SetupReview @request
   if(!$approval){if($manage){continue};return}
   $work=@{Player=$PotPlayerPath;Action=$Action;Delete=$approval.DeleteData;Options=$options;State=$state}
   $message=Get-SetupCaption '正在应用更改并复检…' 'Applying changes and checking the result…'
   Invoke-SetupWork $null $message {
    param($Base,$Work,$Locale)
    $ErrorActionPreference='Stop'
    . "$Base\Language.ps1"
    Set-SetupLanguage $Locale
    if($Work.Action -eq 'Install'){
     $opts=$Work.Options
     if($Work.State){$opts.InstallRoot=$Work.State.InstallRoot;$opts.DataRoot=$Work.State.DataRoot}
     & "$Base\Install.ps1" -PotPlayerPath $Work.Player -QuickShortcut @opts
    }elseif($Work.Action -eq 'Rollback'){
     & "$Base\Rollback.ps1" -PotPlayerPath $Work.Player
    }else{& "$Base\Uninstall.ps1" -PotPlayerPath $Work.Player -RemoveHistory:$Work.Delete}
   } $work
   return
  }
  if($Action -eq 'Install'){
   & "$PSScriptRoot\Install.ps1" -PotPlayerPath $PotPlayerPath -QuickShortcut @options
   Write-Output (Get-SetupText '按 Ctrl+Alt+Shift+H 或在开始菜单选择「PotTrace 播放统计」打开窗口。')
  }elseif($Action -eq 'Rollback'){
   & "$PSScriptRoot\Rollback.ps1" -PotPlayerPath $PotPlayerPath
  }else{
   & "$PSScriptRoot\Uninstall.ps1" -PotPlayerPath $PotPlayerPath
  }
  return
 }catch{
  $failure=Get-SetupFailure $Action $_.Exception
  $message="[$($failure.Id)] $($failure.Message) $($failure.Advice)"
  if(!$failure.Probe){$message+=[Environment]::NewLine+$_.Exception.Message}
  if(!$manage){throw $message}
  [void][Windows.MessageBox]::Show($message,(Get-SetupText 'PotTrace · 操作未完成'),'OK','Warning')
 }
}while($manage)
