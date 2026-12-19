[CmdletBinding()]
param(
    [ValidateSet('RestoreEnvironment','Manage','Diagnose','Repair','Undo','Apply','Rollback','Uninstall','Shortcut','RemoveShortcut','Updates','QuickRemove')][string]$Action='Manage',
    [switch]$ConfigureEnvironment,[string[]]$Components,[switch]$AllowDowngrade,[switch]$DownloadModels,[switch]$AcceptMetrics,[switch]$DeleteData,
    [string]$MpvDirectory,[string]$ReportPath,[string]$AssetDirectory,
    [ValidateSet('auto','en-US','zh-CN')][string]$Language='auto',
    [string]$ShortcutHotkey
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\MpvDiagnostics.ps1"
Set-SetupLanguage $Language
$shortcutOptions=@{}
if($PSBoundParameters.ContainsKey('ShortcutHotkey')){
    $shortcutOptions.ShortcutHotkey=ConvertTo-ShortcutHotkey $ShortcutHotkey -Mpv
}
function Select-MpvPlayer {
    Add-Type -AssemblyName PresentationFramework
    $picker=New-Object Microsoft.Win32.OpenFileDialog
    $picker.Title=Get-MpvText '选择原版或便携副本的 mpv.exe' 'Choose the original or portable mpv.exe'
    $picker.Filter='mpv|mpv.exe'
    if($picker.ShowDialog()){[IO.Path]::GetDirectoryName($picker.FileName)}
}
function Resolve-MpvPlayer([string]$Path){
    $item=Get-Item -LiteralPath $Path.Trim().Trim('"')
    if($item.PSIsContainer){return $item.FullName}
    if($item.Name -ne 'mpv.exe'){throw 'Expected mpv.exe'}
    $item.DirectoryName
}
function Get-CurrentCheck($Player,$Assets){
    try{$bundle=Read-MpvBundle}catch{$bundle=$null}
    Get-MpvCompatibility $Player $bundle $Assets
}
if(!$MpvDirectory){$MpvDirectory=Select-MpvPlayer;if(!$MpvDirectory){return}}
$player=Resolve-MpvPlayer $MpvDirectory
function Show-MpvUpdates([string]$Root){
    $pkg=Read-MpvBundle
    $info=if(Test-Path -LiteralPath "$Root\app\mpv.id"){Read-MpvState $Root}else{$pkg.Manifest}
    Start-Process -FilePath $pkg.Files['app/PotTrace.exe'] -ArgumentList @('--mpv-updates',$info.Version,$info.Product,$info.Edition,$potTraceSetupLocale.Code)
}
function Request-MpvRemoval([string]$Root){
    Add-Type -AssemblyName PresentationFramework
    $null=Get-MpvOwner $Root -RequireClosed
    $ask=Get-MpvText '卸载此副本的 PotTrace 组件和回退文件？选择“是”保留 Data，“否”继续确认删除数据。' 'Remove PotTrace and rollback files from this copy? Yes keeps Data. No asks about deleting data.'
    $choice=[Windows.MessageBox]::Show("$Root$([Environment]::NewLine)$ask",'PotTrace · mpv','YesNoCancel','Warning','Cancel')
    if($choice -eq 'Cancel'){return $false}
    if($choice -eq 'No'){
        $ask=Get-MpvText '同时永久删除此副本 Data 中的全部观看历史和设置？' 'Also permanently delete all history and settings in Data?'
        if([Windows.MessageBox]::Show("$Root\Data$([Environment]::NewLine)$ask",'PotTrace · mpv','YesNo','Warning','No') -ne 'Yes'){return $false}
    }
    Invoke-MpvMaintenance -Player $Root -Action Uninstall -DeleteData:($choice -eq 'No')|Out-Null
    return $true
}
function Restore-MpvEnvironment([string]$Root){
    $null=Get-MpvOwner $Root -RequireClosed
    Invoke-SetupEnvironment -Player $Root -Data "$Root\Data" -Backend mpv -Restore
}
switch($Action){
    'RestoreEnvironment'{Restore-MpvEnvironment $player; 'OK';return}
    'QuickRemove'{if(Request-MpvRemoval $player){'OK'};return}
    'Updates'{Show-MpvUpdates $player;return}
    {$_ -in 'Shortcut','RemoveShortcut'}{Set-MpvShortcut $player ($Action -eq 'Shortcut') @shortcutOptions;return}
    {$_ -in 'Apply','Rollback','Uninstall'}{
        Invoke-MpvMaintenance -Player $player -Action $Action -Components $Components -AssetDirectory $AssetDirectory -DownloadModels:$DownloadModels -AcceptMetrics:$AcceptMetrics -AllowDowngrade:$AllowDowngrade -DeleteData:$DeleteData -ConfigureEnvironment:$ConfigureEnvironment
        if($Action -eq 'Apply' -and $shortcutOptions.Count){Set-MpvShortcut $player $true @shortcutOptions}
        return
    }
}
if($Action -ne 'Manage'){
    $result=Get-CurrentCheck $player $AssetDirectory
    if($Action -in 'Repair','Undo'){
        Invoke-MpvRepair $player $result $AssetDirectory -Undo:($Action -eq 'Undo')
        $result=Get-CurrentCheck $player $AssetDirectory
    }
    if($ReportPath){Export-CompatibilityReport $result $ReportPath}
    $result.Checks|ForEach-Object {"[$($_.Scope)/$($_.Status)/$($_.Id)] $($_.Message) $($_.Advice)"}
    return
}

Add-Type -AssemblyName PresentationFramework,System.Windows.Forms
$window=[Windows.Markup.XamlReader]::Parse([IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml"))
foreach($name in 'ConfigureEnvironment','RestoreEnvironment','EnvironmentNote','LanguageChoice','Reselect','Summary','Blocker','Details','DetailsText','Refresh','Export','Repair','Restore','TitleText','Target','Current','Hint','ResourcesPanel','Assets','Browse','ApplyNote','Cancel'){
    Set-Variable -Name "ui$name" -Value $window.FindName($name)
}
$window.MaxHeight=[Math]::Max(320,[Windows.SystemParameters]::WorkArea.Height-32)
foreach($name in 'Core','Beauty','Face','Body','Person','Remove','Apply','Undo','Notice','Online','MpvUpdates','MpvShortcut','ShortcutHotkey','ShortcutEditor','SaveHotkey'){
    Set-Variable -Name "ui$name" -Value $window.FindName($name)
}
$uiMpvUpdates.Visibility=$uiMpvShortcut.Visibility='Visible'
Initialize-ShortcutEditor $window -Mpv
$uiMpvShortcut.Add_Click({$uiShortcutEditor.IsEnabled=$uiMpvShortcut.IsChecked})
$layout=[xml][IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml")
$uiDetails.IsExpanded=$false
$uiDetailsText.MaxHeight=260
$uiAssets.Text=$AssetDirectory
$uiLanguageChoice.SelectedIndex=if($potTraceSetupLocale.Code -eq 'en-US'){1}else{0}
$session=@{Player=$player;Result=$null;Selected='';State=$null;Shortcut=$false}
$updateSelection={
    $uiFace.IsEnabled=$uiBeauty.IsChecked
    if(!$uiFace.IsEnabled){$uiFace.IsChecked=$false}
    $uiBody.IsEnabled=$uiPerson.IsEnabled=$uiFace.IsChecked
    if(!$uiFace.IsChecked){$uiBody.IsChecked=$uiPerson.IsChecked=$false}
    $uiNotice.Visibility=if($uiFace.IsChecked){'Visible'}else{'Collapsed'}
    $uiOnline.IsEnabled=$uiFace.IsChecked
    $uiResourcesPanel.Visibility=if($session.Result.Package -like 'Studio Lite *' -and ($uiBeauty.IsChecked -or $session.Result.CanFix)){'Visible'}else{'Collapsed'}
}
foreach($box in $uiBeauty,$uiFace){$box.Add_Click($updateSelection)}
$refresh={
    $uiRepair.IsEnabled=$uiRestore.IsEnabled=$uiExport.IsEnabled=$false
    $uiApply.IsEnabled=$uiRemove.IsEnabled=$uiUndo.IsEnabled=$false
    foreach($name in 'Core','Beauty','Face','Body','Person','Remove','Undo','Notice','Online','MpvShortcut','ShortcutLabel','ResetHotkey','ClearHotkey','SaveHotkey','ShortcutHint'){
        $node=$layout.SelectSingleNode("//*[@Name='$name']")
        $key=if($name -in 'Notice','ShortcutHint'){'Text'}else{'Content'}
        $window.FindName($name).$key=Get-SetupText ($node.GetAttribute($key))
    }
    $uiMpvUpdates.Content=Get-MpvText '检查更新' 'Check updates'
    $window.Title='PotTrace · mpv'
    $uiTarget.Text=$session.Player
    $uiReselect.Content=Get-SetupText '重选播放器'
    $uiRefresh.Content=Get-SetupText '重新检测'
    $uiDetails.Header=Get-SetupText '兼容性检测明细'
    $uiExport.Content=Get-SetupText '导出诊断报告'
    $uiConfigureEnvironment.Content=Get-SetupText '一键环境配置'
    $uiRestoreEnvironment.Content=Get-SetupText '一键还原配置'
    $uiEnvironmentNote.Text=Get-SetupText '启用详细播放统计。选装美颜时同时配置渲染器。还原或卸载时恢复原设置。'
    $uiRepair.Content=Get-MpvText '一键修复…' 'Repair…'
    $uiRestore.Content=Get-SetupText '撤销修复…'
    $uiBrowse.Content=Get-SetupText '选择资源目录'
    $uiCancel.Content=Get-MpvText '关闭' 'Close'
    $uiHint.Text=Get-MpvText '选择原版 mpv 做安装前检测，选择便携副本做自检。修复前请退出播放器、托盘和面板。' 'Select original mpv for preflight or the portable copy for self-test. Exit the player, tray and panel before repairs.'
    $uiApplyNote.Text=Get-MpvText '应用将按勾选结果安装或移除组件，保留 Data 和原版 mpv。更新前请备份历史。' 'Apply installs or removes selected components. Data and the original player are preserved. Back up history before upgrading.'
    $window.Cursor=[Windows.Input.Cursors]::Wait
    try{
        $r=Get-CurrentCheck $session.Player $uiAssets.Text
        $session.Result=$r
        $uiTitleText.Text="PotTrace · mpv   $($r.Package)"
        $uiCurrent.Text=($r.Checks|Where-Object Id -eq 'PotTraceVersion').Message
        $owner=$null
        if($r.Backend -eq 'Portable'){
            try{$owner=Get-MpvOwner $session.Player}catch{}
        }
        $uiRestoreEnvironment.IsEnabled=$owner -and [IO.File]::Exists((Get-EnvironmentBackup "$($session.Player)\Data"))
        $session.State=$owner.State
        $uiSaveHotkey.Visibility=if($owner){'Visible'}else{'Collapsed'}
        if($owner){
            $uiCurrent.Text+="  ·  $($owner.State.Product) $($owner.State.Edition)    $($owner.State.Components -join ' · ')"
        }
        $uiBeauty.IsEnabled=$r.Package -like 'Studio *'
        if($session.Selected -ne $session.Player){
            foreach($item in 'Beauty','Face','Body','Person'){
                $window.FindName($item).IsChecked=$uiBeauty.IsEnabled -and (!$owner -or $item -in $owner.State.Components)
            }
            $uiConfigureEnvironment.IsChecked=$false
            $session.Selected=$session.Player
            $session.Shortcut=$false
            $session.Hotkey=ConvertTo-ShortcutHotkey Default -Mpv
            if($owner){
                $linkPath=Get-MpvLink
                if([IO.File]::Exists($linkPath)){
                    $link=(New-Object -ComObject WScript.Shell).CreateShortcut($linkPath)
                    $session.Shortcut=Test-MpvShortcutOwner $link $session.Player $owner
                    if($session.Shortcut){$session.Hotkey=Get-ShortcutHotkey $link}
                }
            }
            $uiMpvShortcut.IsChecked=$session.Shortcut -or $shortcutOptions.Count
            $uiShortcutEditor.IsEnabled=$uiMpvShortcut.IsChecked
            $uiShortcutHotkey.Text=if($shortcutOptions.Count){$shortcutOptions.ShortcutHotkey}else{$session.Hotkey}
            $shortcutOptions.Clear()
        }
        & $updateSelection
        $uiApply.Content=switch($r.VersionAction){
            'Upgrade'{Get-SetupText '升级并应用'}
            'Downgrade'{Get-SetupText '降级并应用…'}
            'Install'{Get-MpvText '创建便携副本' 'Create portable copy'}
            default{Get-SetupText '应用更改'}
        }
        $uiRemove.IsEnabled=[bool]$owner -and 'Closed' -notin $r.Checks.Id
        $uiUndo.IsEnabled=$uiRemove.IsEnabled -and [IO.File]::Exists("$($session.Player)\.pottrace-previous\snapshot.json")
        $uiApply.IsEnabled=$uiRemove.IsEnabled -or ($r.Backend -eq 'Source' -and $r.CoreReady)
        $uiMpvUpdates.IsEnabled=$r.Package -ne 'unknown'
        $mode=if($r.Backend -eq 'Portable'){Get-MpvText '安装后自检' 'Self-test'}else{Get-MpvText '安装前检测' 'Preflight'}
        $status=if(!$r.CoreReady){Get-MpvText '统计不可用' 'Tracking unavailable'}elseif($r.StudioInstallable -and !$r.StudioReady){Get-SetupText '可安装 Studio，图像功能待配置'}elseif($r.StudioReady){Get-MpvText '统计和 Studio 检测通过' 'Tracking and Studio checks passed'}else{Get-MpvText '统计检测通过' 'Tracking checks passed'}
        if($owner -and ($r.VersionAction -in 'Upgrade','Downgrade' -or $r.Package -notlike "$($owner.State.Product) $($owner.State.Edition) *")){
            $status=Get-MpvText '安装包与当前版本或规格不同，可应用更改' 'Change the installed version or edition with Apply'
        }
        $uiSummary.Text="$mode   ·   $status"
        $bad=$r.Checks|Where-Object Status -in 'Fail','Warn'|Sort-Object {if($_.Status -eq 'Fail'){0}elseif($_.Id -in 'Renderer','Output'){1}else{2}}|Select-Object -First 1
        $uiBlocker.Visibility=if($bad){'Visible'}else{'Collapsed'}
        $uiBlocker.Text="[$($bad.Id)] $($bad.Message) $($bad.Advice)"
        $names=@{Fail=(Get-SetupText '异常');Pass=(Get-SetupText '通过');Info=(Get-SetupText '提示');Warn=(Get-SetupText '注意')}
        $uiDetailsText.Text=($r.Checks|ForEach-Object {"$($names[$_.Status]) · $($_.Scope) [$($_.Id)] $($_.Message) $($_.Advice)".Trim()}) -join [Environment]::NewLine
        $uiRepair.IsEnabled=$r.CanFix
        $uiRestore.IsEnabled=$r.CanUndo
        $uiExport.IsEnabled=$true
    }finally{$window.Cursor=$null}
}
$uiLanguageChoice.Add_SelectionChanged({
    if($uiLanguageChoice.SelectedIndex -eq 1){Set-SetupLanguage en-US}else{Set-SetupLanguage zh-CN}
    & $refresh
})
$uiRefresh.Add_Click($refresh)
$uiReselect.Add_Click({$selected=Select-MpvPlayer;if($selected){$session.Player=$selected;& $refresh}})
$uiBrowse.Add_Click({
    $dialog=New-Object Windows.Forms.FolderBrowserDialog
    try{if($dialog.ShowDialog() -eq 'OK'){$uiAssets.Text=$dialog.SelectedPath;& $refresh}}finally{$dialog.Dispose()}
})
$uiExport.Add_Click({
    $save=New-Object Microsoft.Win32.SaveFileDialog
    $save.FileName='PotTrace-mpv-'+(Get-Date -Format yyyyMMdd-HHmmss)+'.json'
    $save.Filter=Get-SetupText '脱敏诊断报告（仅新文件）|*.json'
    if($save.ShowDialog($window)){
        try{Export-CompatibilityReport $session.Result $save.FileName}
        catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '无法导出。请另选可写目录和未使用的 .json 文件名。'))}
    }
})
$change={
    param($undo)
    $r=$session.Result
    $ask=if($undo){Get-MpvText '恢复修复前状态？原故障可能再次出现。' 'Restore the previous state? Original issues may return.'}
         else{Get-MpvText '备份并修复以下文件？' 'Back up and repair the following files?'}
    $list=if($undo){$r.Backup.Items.Key}else{$r.Fixes.Keys}
    $prompt=$session.Player+[Environment]::NewLine+$ask+[Environment]::NewLine+($list -join ', ')
    if([Windows.MessageBox]::Show($window,$prompt,'PotTrace · mpv','YesNo','Warning','No') -ne 'Yes'){return}
    try{Invoke-MpvRepair $session.Player $r $uiAssets.Text -Undo:$undo}
    catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '操作未完成。{0}' $_.Exception.Message))}
    & $refresh
}
$uiRestoreEnvironment.Add_Click({
    try{
        Restore-MpvEnvironment $session.Player
        $uiConfigureEnvironment.IsChecked=$false
        [void][Windows.MessageBox]::Show($window,(Get-SetupText '已还原配置。播放统计和图像功能将按还原后的设置运行。'))
    }catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
    & $refresh
})
$uiRepair.Add_Click({& $change $false})
$uiRestore.Add_Click({& $change $true})
$uiMpvUpdates.Add_Click({
    try{Show-MpvUpdates $session.Player}
    catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
})
$uiSaveHotkey.Add_Click({
    try{
        $hotkey=ConvertTo-ShortcutHotkey $uiShortcutHotkey.Text -Mpv
        Set-MpvShortcut $session.Player $true -ShortcutHotkey $hotkey
        $session.Shortcut=$true
        $session.Hotkey=$uiShortcutHotkey.Text=$hotkey
        [void][Windows.MessageBox]::Show($window,(Get-SetupText '已保存启动热键，其他设置未变。'))
    }catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
})
$uiRemove.Add_Click({
    try{if(Request-MpvRemoval $session.Player){$window.Close()}}
    catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
})
$applyChanges={
    param([bool]$rollback)
    $changeShortcut=$uiMpvShortcut.IsChecked -ne $session.Shortcut -or
        ($uiMpvShortcut.IsChecked -and $uiShortcutHotkey.Text -cne $session.Hotkey)
    if(!$rollback -and $changeShortcut -and $uiMpvShortcut.IsChecked){
        try{$newHotkey=ConvertTo-ShortcutHotkey $uiShortcutHotkey.Text -Mpv}
        catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message);[void]$uiShortcutHotkey.Focus();return}
    }
    $items=@('Core')+@('Beauty','Face','Body','Person'|Where-Object {$window.FindName($_).IsChecked})
    $caption=if($rollback){$uiUndo.Content}else{$uiApply.Content}
    $prompt=$session.Player+[Environment]::NewLine+$uiCurrent.Text+[Environment]::NewLine+$caption+'?'
    if(!$rollback){
        $prompt+=[Environment]::NewLine+($items -join ' · ')
        if($uiConfigureEnvironment.IsChecked){$prompt+=[Environment]::NewLine+$uiEnvironmentNote.Text}
        if($uiFace.IsChecked){$prompt+=[Environment]::NewLine+$uiNotice.Text}
        if($session.Result.VersionAction -eq 'Downgrade'){$prompt+=[Environment]::NewLine+(Get-SetupText '旧版本可能无法读取新版数据，请先备份。')}
    }
    if([Windows.MessageBox]::Show($window,$prompt,'PotTrace · mpv','YesNo','Warning','No') -ne 'Yes'){return}
    $window.Cursor=[Windows.Input.Cursors]::Wait
    try{
        $opts=@{ConfigureEnvironment=[bool]$uiConfigureEnvironment.IsChecked;Components=$items;AssetDirectory=$uiAssets.Text;DownloadModels=($uiOnline.IsChecked -and $uiFace.IsChecked);AcceptMetrics=$uiFace.IsChecked}
        if($rollback){
            Invoke-MpvMaintenance -Player $session.Player -Action Rollback | Out-Null
        }elseif($session.State){
            Invoke-MpvMaintenance -Player $session.Player -Action Apply @opts -AllowDowngrade:($session.Result.VersionAction -eq 'Downgrade') | Out-Null
        }else{
            $sku=if('Beauty' -in $items){'Studio'}else{'Standard'}
            $dest=Join-Path $session.Player "PotTrace-mpv-$sku"
            & "$PSScriptRoot\Install.ps1" -MpvDirectory $session.Player -Destination $dest @opts|Out-Null
            $session.Player=$dest
        }
        if(!$rollback -and $changeShortcut){
            Set-MpvShortcut $session.Player $uiMpvShortcut.IsChecked -ShortcutHotkey $newHotkey
        }
        [void][Windows.MessageBox]::Show($window,((Get-MpvText '已完成，便携副本位于' 'Done. Portable copy location')+[Environment]::NewLine+$session.Player),'PotTrace · mpv')
    }catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '操作未完成。{0}' $_.Exception.Message))}
    finally{$window.Cursor=$null;$session.Selected=''; & $refresh}
}
$uiApply.Add_Click({& $applyChanges $false})
$uiUndo.Add_Click({& $applyChanges $true})
$window.Add_ContentRendered($refresh)
[void]$window.ShowDialog()
