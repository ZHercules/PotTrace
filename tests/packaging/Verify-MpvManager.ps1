# Verify both languages on an unmodified source. No changes should be available.
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$MpvDirectory)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName PresentationFramework
$app=New-Object Windows.Application
$timer=New-Object Windows.Threading.DispatcherTimer
$timer.Interval=[TimeSpan]::FromMilliseconds(600)
$progress=@{Passed=$false;Error=$null}
$deadline=[DateTime]::UtcNow.AddSeconds(60)
$timer.Add_Tick({
    $dialog=$app.Windows|Where-Object {$_.FindName('Export')}|Select-Object -First 1
    if((!$dialog -or !$dialog.FindName('Export').IsEnabled -or !$dialog.FindName('DetailsText').Text) -and [DateTime]::UtcNow -lt $deadline){return}
    $timer.Stop()
    try{
        if($dialog.FindName('ShortcutHotkey') -or $dialog.FindName('SaveHotkey')){throw 'Unexpected Windows hotkey editor'}
        if($dialog.FindName('MpvShortcut').Content -ne '开始菜单快捷方式'){throw 'Unexpected Start menu label'}
        $details=$dialog.FindName('DetailsText')
        if(!$details.Text.Contains('[Connection]') -or !$dialog.FindName('Export').IsEnabled){throw 'Missing connection check'}
        if($dialog.FindName('Undo')){throw 'Unexpected previous release action'}
        foreach($name in 'Repair','Restore','Remove'){
            if($dialog.FindName($name).IsEnabled){throw 'Unsafe action enabled for source'}
        }
        if($dialog.FindName('TitleText').Text -match 'Lite' -and !$dialog.FindName('SwitchFull').IsVisible){throw 'Missing Full package option'}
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
        $language=$dialog.FindName('LanguageChoice')
        $language.SelectedIndex=1
        if($dialog.FindName('ConfigureEnvironment').Content -ne 'Configure environment' -or $dialog.FindName('RestoreEnvironment').Content -ne 'Restore environment'){throw 'Missing environment labels'}
        if($details.Text -match '[一-龥]' -or $dialog.FindName('Export').Content -ne 'Export report' -or
           $dialog.FindName('MpvUpdates').Content -ne 'Check updates' -or $dialog.FindName('Body').Content -match '[一-龥]'){throw 'Missing English labels'}
        $language.SelectedIndex=0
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
