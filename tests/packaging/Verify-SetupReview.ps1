# Run in a fresh Windows PowerShell STA process. Drives only its own modal windows.
$ErrorActionPreference='Stop'
$root=Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'packaging'
. "$root\Language.ps1"
. "$root\CommonDiagnostics.ps1"
. "$root\SetupUI.ps1"
Add-Type -AssemblyName PresentationFramework
$app=[Windows.Application]::new()
$app.ShutdownMode='OnExplicitShutdown'
$fixture=Join-Path $env:TEMP ('PotTraceReview-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($fixture)
[IO.File]::WriteAllText("$fixture\pottrace-owner.json",'{"Owner":"fixture"}')
[IO.File]::WriteAllText("$fixture\pottrace.db",'sample')
[IO.File]::WriteAllText("$fixture\private.txt",'keep')
$timer=New-Object Windows.Threading.DispatcherTimer
$timer.Interval=[TimeSpan]::FromMilliseconds(100)
$timer.Add_Tick({
 $dlg=$app.Windows|Where-Object IsVisible|Select-Object -Last 1
 if(!$dlg){return}
 try{
  $test.Pages++
  $confirm=$dlg.FindName('Confirm')
  if($test.Pages -eq 1){
   $box=$dlg.FindName('Clear')
   if(!$box.IsEnabled -or $box.IsChecked -or $dlg.FindName('Advanced').IsExpanded){throw 'Bad defaults'}
   if($test.Mode -ne 'keep'){
    $dlg.FindName('Advanced').IsExpanded=$true
    $box.IsChecked=$true
    $names=$dlg.FindName('Files').Text
    if(!$names.Contains('pottrace.db') -or $names.Contains('private.txt')){throw 'Unexpected cleanup list'}
   }
  }elseif($test.Pages -eq 2){
   if($confirm.Content -notmatch 'Delete permanently|永久删除' -or
      $dlg.FindName('Summary').Text -match 'Keep current history|保留现有观看记录'){throw 'Conflicting confirmation'}
   if($test.Mode -eq 'cancel'){$dlg.DialogResult=$false;return}
  }else{throw 'Unexpected confirmation'}
  $confirm.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
 }catch{$test.Failure=$_;$dlg.DialogResult=$false}
})
try{
 foreach($language in 'zh-CN','en-US'){
  Set-SetupLanguage $language
  foreach($mode in 'keep','cancel','delete'){
   $test=@{Mode=$mode;Pages=0}
   $timer.Start()
   $result=Show-SetupReview -Uninstall -Title 'Review' -Player $fixture -Data $fixture -Owner 'fixture'
   $timer.Stop()
   if($test.Failure){throw $test.Failure}
   if(($test.Pages -eq 1) -ne ($mode -eq 'keep') -or ([bool]$result -eq ($mode -eq 'cancel')) -or
     ([bool]$result.DeleteData -ne ($mode -eq 'delete'))){throw "Incorrect review result: $mode"}
  }
 }
 $cancelTimer=New-Object Windows.Threading.DispatcherTimer
 $cancelTimer.Interval=[TimeSpan]::FromMilliseconds(100)
 $cancelTimer.Add_Tick({
  $progress=$app.Windows|Where-Object {$_.FindName('CancelCheck')}|Select-Object -First 1
  if(!$progress){return}
  $cancelTimer.Stop()
  $progress.FindName('CancelCheck').RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
 })
 $cancelTimer.Start()
 $aborted=$false
 try{Invoke-SetupWork $null 'Cancel check' {Start-Sleep -Seconds 3;throw 'Check was not cancelled'} @{} -CanCancel}
 catch{if($_.Exception -isnot [OperationCanceledException]){throw};$aborted=$true}
 finally{$cancelTimer.Stop()}
 if(!$aborted){throw 'Cancelled check was accepted'}
 if((Invoke-SetupWork $null 'Retry' { 'complete' } @{}) -ne 'complete'){throw 'Retry failed'}
 'PASS bilingual keep, cancel, explicit deletion previews and cancellable diagnostic worker'
}finally{
 $timer.Stop()
 $app.Shutdown()
 foreach($name in 'pottrace-owner.json','pottrace.db','private.txt'){[IO.File]::Delete("$fixture\$name")}
 [IO.Directory]::Delete($fixture)
}
