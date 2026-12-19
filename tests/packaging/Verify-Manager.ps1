# Exercise the packaged WPF controls without applying an installation.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$PlayerDirectory,[switch]$RendererMismatch,
      [switch]$ExpectDowngrade,[switch]$ExpectFileRepair)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName PresentationFramework
. "$Package\Components.ps1"
. "$Package\CollectorConfig.ps1"
. "$Package\Manager.ps1"
$manifest=Get-Content -LiteralPath "$Package\manifest.json" -Encoding UTF8 -Raw | ConvertFrom-Json
$state=if($ExpectFileRepair){
 Get-Content -LiteralPath "$PlayerDirectory\Extension\Playback\Statistics\pottrace-install.json" -Encoding UTF8 -Raw|ConvertFrom-Json
}
$app=New-Object Windows.Application
$app.ShutdownMode='OnExplicitShutdown'
$timer=New-Object Windows.Threading.DispatcherTimer
$timer.Interval=[TimeSpan]::FromMilliseconds(350)
$timer.Add_Tick({
 $timer.Stop()
 $dialog=$app.Windows[0]
 try{
  function Click-Button($id){
   $button=$dialog.FindName($id)
   if(!$button.IsEnabled){throw "Disabled $id"}
   if($button -is [Windows.Controls.CheckBox]){$button.IsChecked=!$button.IsChecked}
   $button.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Primitives.ButtonBase]::ClickEvent))
  }
  if($dialog.FindName('ConfigureEnvironment').IsChecked -or $dialog.FindName('RestoreEnvironment').IsEnabled){throw 'Unexpected environment selection'}
  $hotkey=$dialog.FindName('ShortcutHotkey')
  if(!$state.MenuShortcut -and $hotkey.Text -ne 'Ctrl+Alt+Shift+H'){throw 'Wrong initial Start menu hotkey'}
  $hotkey.Text='alt+ctrl+k'
  $language=$dialog.FindName('LanguageChoice')
  $language.SelectedIndex=1
  if($dialog.FindName('ShortcutLabel').Content -ne 'Start menu hotkey' -or $dialog.FindName('SaveHotkey').Content -ne 'Save hotkey only'){throw 'Missing hotkey labels'}
  if($dialog.FindName('ConfigureEnvironment').Content -ne 'Configure environment' -or $dialog.FindName('RestoreEnvironment').Content -ne 'Restore environment'){throw 'Missing environment labels'}
  if($ExpectFileRepair -and $dialog.FindName('Apply').Content -ne 'Repair files'){throw 'Missing English repair button'}
  if($dialog.Title -notmatch 'Components' -or $dialog.FindName('DetailsText').Text -match '[一-龥]' -or
     $dialog.FindName('Export').Content -ne 'Export report'){throw 'Missing English labels or diagnostics'}
  $language.SelectedIndex=0
  if($dialog.FindName('ClearHotkey').Content -ne '清空' -or $hotkey.Text -ne 'alt+ctrl+k'){throw 'Language switch reset hotkey'}
  if($dialog.FindName('Export').Content -ne '导出诊断报告'){throw 'Chinese labels not restored'}
  Click-Button Refresh
  if(!$dialog.FindName('DetailsText').Text.Contains('[Profile]') -or !$dialog.FindName('Export').IsEnabled){throw 'Missing diagnostics'}
  if($ExpectDowngrade){
   if(!$dialog.FindName('Current').Text.Contains('降级') -or !$dialog.FindName('Apply').Content.Contains('降级')){
    throw 'Missing downgrade warning'
   }
   $dialog.Close()
   return
  }
  if($RendererMismatch){
   if(!$dialog.FindName('Repair').IsEnabled -or !$dialog.FindName('Blocker').Text.Contains('D3D11') -or !$dialog.FindName('Beauty').IsEnabled -or !$dialog.FindName('Blocker').Text.Contains('F5')){throw 'Missing renderer guidance'}
   Click-Button ConfigureEnvironment
   Click-Button Apply
   return
  }
  if($dialog.FindName('Repair').IsEnabled){throw 'Offered unsolicited renderer change'}
  if($ExpectFileRepair){
   if($dialog.FindName('Apply').Content -ne '一键修复'){throw 'Missing repair button'}
   Click-Button Apply
   return
  }
  if($dialog.FindName('Body').IsEnabled){throw 'Body should start disabled'}
  if($manifest.Product -eq 'Studio'){
   Click-Button Beauty
   Click-Button Face
   Click-Button Person
   Click-Button Beauty
   if($dialog.FindName('Person').IsChecked){throw 'Child selection was not cleared'}
   Click-Button Beauty
   Click-Button Face
   Click-Button Body
   $dialog.FindName('Assets').Text=$Package
  }elseif($dialog.FindName('Beauty').IsEnabled){throw 'Unexpected Studio feature'}
  Click-Button Apply
 }catch{$script:failure=$_;$dialog.Close()}
})
$timer.Start()
try{
 $result=Show-ComponentManager $PlayerDirectory $manifest $state
 if($script:failure){throw $script:failure}
 if($ExpectDowngrade){
  if($result){throw 'Closing a downgrade warning should not apply changes'}
  'PASS downgrade warning and cancel';return
 }
 $expected=if($manifest.Product -eq 'Studio' -and !$RendererMismatch){'Core,Beauty,Face,Body'}else{'Core'}
 if($ExpectFileRepair){$expected=$state.Components -join ','}
 if([bool]$result.ConfigureEnvironment -ne [bool]$RendererMismatch){throw 'Environment opt-in not propagated'}
 if($result.ShortcutHotkey -ne 'Ctrl+Alt+K'){throw 'Edited Start menu hotkey not propagated'}
 if(!$result -or $result.Action -ne 'Install' -or ($result.Components -join ',') -ne $expected){throw 'Unexpected component plan'}
 "PASS $($manifest.Product) manager, selected $expected"
}finally{$app.Shutdown()}
