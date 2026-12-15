param(
 [Parameter(Mandatory=$true)][ValidateSet('Install','Uninstall','Manage','Rollback')][string]$Action,
 [Parameter(Position=0)][AllowEmptyString()][string]$PotPlayerPath
)
$ErrorActionPreference='Stop'
$interactive=!$PotPlayerPath
if($interactive){
 Add-Type -AssemblyName System.Windows.Forms
 $picker=New-Object System.Windows.Forms.OpenFileDialog
 try{
  $picker.Title='选择目标 PotPlayer 的 PotPlayerMini64.exe'
  $picker.Filter='64 位 PotPlayer|PotPlayerMini64.exe'
  $registered=(Get-ItemProperty -LiteralPath 'HKCU:\Software\DAUM\PotPlayer64' -Name ProgramPath -ErrorAction SilentlyContinue).ProgramPath
  $registeredFolder=if($registered -and [IO.Path]::IsPathRooted($registered)){Split-Path -Parent $registered}
  foreach($folder in @($registeredFolder,(Join-Path $env:ProgramFiles 'DAUM\PotPlayer'),(Join-Path $env:ProgramFiles 'PotPlayer'))){
   if($folder -and (Test-Path -LiteralPath (Join-Path $folder 'PotPlayerMini64.exe'))){$picker.InitialDirectory=$folder;break}
  }
  if($picker.ShowDialog() -ne 'OK'){return}
  $PotPlayerPath=Split-Path -Parent $picker.FileName
 }finally{$picker.Dispose()}
}
$options=@{}
if($Action -eq 'Manage' -or ($interactive -and $Action -eq 'Install')){
 . "$PSScriptRoot\Components.ps1"
 . "$PSScriptRoot\CollectorConfig.ps1"
 . "$PSScriptRoot\Manager.ps1"
 $manifest=Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
 $record="$PotPlayerPath\Extension\Playback\Statistics\pottrace-install.json"
 $state=if(Test-Path -LiteralPath $record){Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json}
 $options=Show-ComponentManager $PotPlayerPath $manifest $state
 if(!$options){return}
 $Action=$options.Action
 $options.Remove('Action')
}
if($Action -eq 'Install'){
 & "$PSScriptRoot\Install.ps1" -PotPlayerPath $PotPlayerPath -QuickShortcut @options
 Write-Output '按 Ctrl+Alt+Shift+H 或在开始菜单选择「PotTrace 播放统计」打开窗口。'
}elseif($Action -eq 'Rollback'){
 & "$PSScriptRoot\Rollback.ps1" -PotPlayerPath $PotPlayerPath
}else{
 & "$PSScriptRoot\Uninstall.ps1" -PotPlayerPath $PotPlayerPath
}
