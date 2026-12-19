# Verify both languages on an unmodified source. No changes should be available.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$MpvDirectory)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName PresentationFramework
$app=New-Object Windows.Application
$timer=New-Object Windows.Threading.DispatcherTimer
$timer.Interval=[TimeSpan]::FromMilliseconds(600)
$progress=@{Passed=$false;Error=$null}
$timer.Add_Tick({
    $timer.Stop()
    $dialog=$app.Windows[0]
    try{
        $details=$dialog.FindName('DetailsText')
        if(!$details.Text.Contains('[Connection]') -or !$dialog.FindName('Export').IsEnabled){throw 'Missing connection check'}
        foreach($name in 'Repair','Restore','Remove','Undo'){
            if($dialog.FindName($name).IsEnabled){throw 'Unsafe action enabled for source'}
        }
        if(!$dialog.FindName('MpvUpdates').IsEnabled -or !$dialog.FindName('Apply').IsEnabled){throw 'Missing maintenance controls'}
        if($dialog.FindName('Beauty').IsEnabled){
            $face=$dialog.FindName('Face')
            $face.IsChecked=$false
            $face.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
            foreach($child in 'Body','Person'){
                if($dialog.FindName($child).IsEnabled -or $dialog.FindName($child).IsChecked){throw 'Face dependency not enforced'}
            }
        }
        if($dialog.FindName('ConfigureEnvironment').IsChecked -or $dialog.FindName('RestoreEnvironment').IsEnabled){throw 'Unexpected environment selection'}
        $link=$dialog.FindName('MpvShortcut')
        $key=$dialog.FindName('ShortcutHotkey')
        if($link.IsChecked -or $key.IsEnabled -or $key.Text -ne 'Ctrl+Alt+Shift+P'){throw 'Wrong mpv shortcut defaults'}
        $link.IsChecked=$true
        $link.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
        if(!$key.IsEnabled -or $dialog.FindName('SaveHotkey').IsVisible){throw 'Wrong shortcut controls for source player'}
        $key.Text='Ctrl+Alt+K'
        $language=$dialog.FindName('LanguageChoice')
        $language.SelectedIndex=1
        if($dialog.FindName('ShortcutLabel').Content -ne 'Start menu hotkey' -or $dialog.FindName('SaveHotkey').Content -ne 'Save hotkey only'){throw 'Missing hotkey labels'}
        if($dialog.FindName('ConfigureEnvironment').Content -ne 'Configure environment' -or $dialog.FindName('RestoreEnvironment').Content -ne 'Restore environment'){throw 'Missing environment labels'}
        if($details.Text -match '[一-龥]' -or $dialog.FindName('Export').Content -ne 'Export report' -or
           $dialog.FindName('MpvUpdates').Content -ne 'Check updates' -or $dialog.FindName('Body').Content -match '[一-龥]'){throw 'Missing English labels'}
        $language.SelectedIndex=0
        if($dialog.FindName('ClearHotkey').Content -ne '清空' -or $key.Text -ne 'Ctrl+Alt+K'){throw 'Language switch reset hotkey'}
        if($dialog.FindName('Export').Content -ne '导出诊断报告'){throw 'Missing Chinese labels'}
        $progress.Passed=$true
    }catch{$progress.Error=$_.Exception.Message}finally{$dialog.Close()}
})
try{
    $timer.Start()
    & "$Package\Manage.ps1" -Action Manage -MpvDirectory $MpvDirectory -Language zh-CN
    if(!$progress.Passed){throw "Manager check failed: $($progress.Error)"}
    'PASS bilingual diagnostics and read-only source'
}finally{$timer.Stop();$app.Shutdown()}
