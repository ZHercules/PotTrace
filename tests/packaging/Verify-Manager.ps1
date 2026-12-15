# Exercise the packaged WPF controls without applying an installation.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$PlayerDirectory)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName PresentationFramework
. "$Package\Components.ps1"
. "$Package\CollectorConfig.ps1"
. "$Package\Manager.ps1"
$manifest=Get-Content -LiteralPath "$Package\manifest.json" -Encoding UTF8 -Raw | ConvertFrom-Json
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
 $result=Show-ComponentManager $PlayerDirectory $manifest $null
 if($script:failure){throw $script:failure}
 $expected=if($manifest.Product -eq 'Studio'){'Core,Beauty,Face,Body'}else{'Core'}
 if(!$result -or $result.Action -ne 'Install' -or ($result.Components -join ',') -ne $expected){throw 'Unexpected component plan'}
 "PASS $($manifest.Product) manager, selected $expected"
}finally{$app.Shutdown()}
