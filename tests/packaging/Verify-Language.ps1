# Exercise a real WPF process with a private channel and disposable history.
param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$channel='language-'+[Guid]::NewGuid().ToString('N')
$data=Join-Path ([IO.Path]::GetTempPath()) $channel
[void][IO.Directory]::CreateDirectory($data)
$settings=Join-Path $data 'settings.json'
[IO.File]::WriteAllText($settings,'{"Language":"zh-CN","RecordingPaused":true,"CompactHeat":false}')
$options='--channel '+$channel+' --collector --data-dir "'+$data+'"'
function Find-Control($owner,$property,$value){
 $filter=[Windows.Automation.PropertyCondition]::new($property,$value)
 $owner.FindFirst([Windows.Automation.TreeScope]::Descendants,$filter)
}
function Test-WindowLanguage([string]$start,[string]$item,[string]$expect,[string]$code){
 $process=Start-Process -FilePath $Executable -ArgumentList ("--show "+$options) -WindowStyle Hidden -PassThru
 try{
  $id=[Windows.Automation.AutomationElement]::AutomationIdProperty
  $name=[Windows.Automation.AutomationElement]::NameProperty
  $deadline=[DateTime]::UtcNow.AddSeconds(18)
  $menu=$null
  do{
   Start-Sleep -Milliseconds 180
   $process.Refresh()
   if($process.HasExited){throw 'Statistics process exited early'}
   if($process.MainWindowHandle -ne [IntPtr]::Zero){
    $root=[Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
    $menu=Find-Control $root $id 'LanguageMenu'
   }
  }while(!$menu -and [DateTime]::UtcNow -lt $deadline)
  if(!$menu -or (Find-Control $root $id 'CheckUpdatesMenu').Current.Name -ne $start){throw "Missing initial menu: $start"}
  # The menu is visible before the initial history query finishes and the window gains focus.
  if(!$process.WaitForInputIdle(5000)){throw 'Window did not become idle'}
  do{
   Start-Sleep -Milliseconds 100
   $page=(Find-Control $root $id 'PageText').Current.Name
  }while(!$page -and [DateTime]::UtcNow -lt $deadline)
  if(!$page){throw 'Initial history view failed to load'}
  $menu.SetFocus()
  $expand=$menu.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern)
  $expand.Expand()
  $deadline=[DateTime]::UtcNow.AddSeconds(4)
  do{
   Start-Sleep -Milliseconds 80
   $option=Find-Control $menu $name $item
  }while((!$option -or $option.Current.IsOffscreen) -and [DateTime]::UtcNow -lt $deadline)
  if(!$option -or $option.Current.IsOffscreen){throw "Missing language option: $item ($($expand.Current.ExpandCollapseState))"}
  $option.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
  $deadline=[DateTime]::UtcNow.AddSeconds(6)
  do{
   Start-Sleep -Milliseconds 180
   $label=(Find-Control $root $id 'CheckUpdatesMenu').Current.Name
  }while($label -ne $expect -and [DateTime]::UtcNow -lt $deadline)
  $saved=Get-Content -LiteralPath $settings -Raw -Encoding UTF8 | ConvertFrom-Json
  if($label -ne $expect -or $saved.Language -ne $code -or !$saved.RecordingPaused -or $saved.CompactHeat){
   throw "Switch failed: $label, $($saved.Language)"
  }
  "PASS $start -> $label, $($root.Current.Name)"
 }finally{
  if(!$process.HasExited){
   $close=Start-Process -FilePath $Executable -ArgumentList ("--exit "+$options) -WindowStyle Hidden -PassThru
   [void]$close.WaitForExit(6000)
   if(!$process.WaitForExit(9000)){throw "Temporary statistics process did not exit: $($process.Id)"}
  }
 }
}
Test-WindowLanguage '检查更新' 'English' 'Check for updates' 'en-US'
Test-WindowLanguage 'Check for updates' '简体中文' '检查更新' 'zh-CN'
# Delete only the files this test created, never a directory tree.
foreach($file in [IO.Directory]::GetFiles($data)){[IO.File]::Delete($file)}
[IO.Directory]::Delete($data)
