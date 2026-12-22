[CmdletBinding()]
param(
    [ValidateSet('RestoreEnvironment','Manage','Diagnose','Repair','Undo','Apply','Reconnect','Uninstall','Shortcut','RemoveShortcut','Updates','QuickRemove')][string]$Action='Manage',
    [switch]$Preview,[switch]$ConfigureEnvironment,[string[]]$Components,[switch]$DownloadModels,[switch]$AcceptMetrics,[switch]$DeleteData,
    [string]$MpvDirectory,[string]$ReportPath,[string]$AssetDirectory,[hashtable]$ResumeSelection,
    [ValidateSet('auto','en-US','zh-CN')][string]$Language='auto'
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\MpvDiagnostics.ps1"
. "$PSScriptRoot\SetupUI.ps1"
Set-SetupLanguage $Language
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
if($Action -notin 'Manage','Diagnose'){Assert-SetupIdle $player mpv}
if($DeleteData -and $Action -notin 'Uninstall','QuickRemove' -and !($Preview -and $Action -eq 'Reconnect')){
    throw '[Data] Uninstall required for cleanup'
}
function Show-MpvUpdates([string]$Root){
    $pkg=Read-MpvBundle
    $info=if(Test-Path -LiteralPath "$Root\app\mpv.id"){Read-MpvState $Root}else{$pkg.Manifest}
    Show-SetupUpdates $pkg.Files['app/PotTrace.exe'] $info
}
function Request-MpvRemoval([string]$Root){
    $owner=Get-MpvOwner $Root -RequireClosed
    $cleanupOwner=Get-MpvCleanupOwner $Root $owner
    if($DeleteData){Assert-SetupCleanup "$Root\Data" $cleanupOwner}
    $answer=Show-SetupReview -Parent $window -Player $Root -State $owner.State -Title (Get-SetupCaption '卸载 PotTrace' 'Uninstall PotTrace') -Data "$Root\Data" -Owner $cleanupOwner -Registration $owner.Record -Uninstall
    if(!$answer){return $false}
    Invoke-SetupWork $window (Get-SetupCaption '正在卸载并还原配置…' 'Uninstalling and restoring settings…') {
        param($Base,$Work,$Locale)
        . "$Base\MpvDiagnostics.ps1"
        Set-SetupLanguage $Locale
        Invoke-MpvMaintenance -Player $Work.Player -Action Uninstall -DeleteData:([bool]$Work.Cleanup) -CleanupApproval $Work.Cleanup
    } @{Player=$Root;Cleanup=$answer.Cleanup} |Out-Null
    return $true
}
function Restore-MpvEnvironment([string]$Root){
    $null=Get-MpvOwner $Root -RequireClosed
    Invoke-SetupEnvironment -Player $Root -Data "$Root\Data" -Backend mpv -Restore
}
if($Preview){
    $owner=if($Action -eq 'Reconnect'){Get-RetainedMpv $player}
           elseif([IO.File]::Exists("$player\app\mpv-managed.json")){Get-MpvOwner $player}
    $state=$owner.State
    if($Action -in 'Uninstall','QuickRemove'){
        if(!$owner){throw '[Record] Missing installation'}
        $plan=Get-SetupCleanupPreview -Data "$player\Data" -Owner (Get-MpvCleanupOwner $player $owner) -Requested:$DeleteData
        return [pscustomobject]@{Action=$Action;Version=$state.Version;Components=$state.Components
            KeepData=$plan.KeepData;Allowed=$plan.Allowed;CanDelete=$plan.CanDelete}
    }
    if(!$owner -and $Action -in 'Apply','Repair','Undo'){throw '[Record] Missing installation'}
    $b=Read-MpvBundle
    $repair=$Action -in 'Repair','Undo'
    $items=@(Get-MpvMaintenanceSelection $b $state $Components -Repair:$repair)
    if($owner){Assert-HistoryCompatibility "$player\Data" "$PSScriptRoot\payload\app"}
    $report=Get-MpvCompatibility $player $b $AssetDirectory
    $plan=Get-SetupPreview $report $state $items
    if($repair){$plan.Allowed=if($Action -eq 'Repair'){$report.CanFix}else{$report.CanUndo}}
    if($Action -eq 'Reconnect'){
        $plan|Add-Member NoteProperty KeepData $true
        $plan|Add-Member NoteProperty CanDelete $false
        if($DeleteData){$plan.Allowed=$false}
    }
    return $plan
}
switch($Action){
    'RestoreEnvironment'{Restore-MpvEnvironment $player; 'OK';return}
    'QuickRemove'{if(Request-MpvRemoval $player){'OK'};return}
    'Updates'{Show-MpvUpdates $player;return}
    {$_ -in 'Shortcut','RemoveShortcut'}{Set-MpvShortcut $player ($Action -eq 'Shortcut');return}
    {$_ -in 'Apply','Reconnect','Uninstall'}{
        Invoke-MpvMaintenance -Player $player -Action $Action -Components $Components -AssetDirectory $AssetDirectory -DownloadModels:$DownloadModels -AcceptMetrics:$AcceptMetrics -DeleteData:$DeleteData -ConfigureEnvironment:$ConfigureEnvironment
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
foreach($name in 'Core','Beauty','Face','Body','Person','Remove','Apply','Notice','Online','MpvUpdates','MpvShortcut'){
    Set-Variable -Name "ui$name" -Value $window.FindName($name)
}
$uiMpvUpdates.Visibility=$uiMpvShortcut.Visibility='Visible'
$layout=[xml][IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml")
$uiDetails.IsExpanded=$false
$uiDetailsText.MaxHeight=260
$uiAssets.Text=$AssetDirectory
$uiLanguageChoice.SelectedIndex=if($potTraceSetupLocale.Code -eq 'en-US'){1}else{0}
$session=@{Player=$player;Result=$null;Selected='';State=$null;Shortcut=$false}
$switchButton=$window.FindName('SwitchFull')
$switchButton.Add_Click({
    $folder=Select-SetupFullPackage $window mpv
    if(!$folder){return}
    $selected=@('Core')+@('Beauty','Face','Body','Person'|Where-Object {$window.FindName($_).IsChecked})
    $session.Full=$folder
    $session.Resume=@{Components=$selected;ConfigureEnvironment=[bool]$uiConfigureEnvironment.IsChecked;Shortcut=[bool]$uiMpvShortcut.IsChecked}
    $window.Close()
})
$updateSelection={
    $errors=@($session.Result.Checks|Where-Object {
        $_.Status -eq 'Fail' -and ($_.Scope -eq 'Core' -or $uiBeauty.IsChecked) -and
        !($session.State -and $_.Id -in 'Files','Plugin','Assets') -and
        !($_.Id -eq 'Scripts' -and $uiConfigureEnvironment.IsChecked)
    })
    $uiApply.IsEnabled=$session.CanChange -and !$errors.Count -and [bool]$session.Result
    $fixed=$session.Result.VersionAction -eq 'Upgrade' -and $session.State
    $uiBeauty.IsEnabled=$session.Result.Package -like 'Studio *' -and !$fixed
    $uiFace.IsEnabled=$uiBeauty.IsChecked -and !$fixed
    if($fixed){
        foreach($item in 'Beauty','Face','Body','Person'){$window.FindName($item).IsChecked=$item -in $session.State.Components}
    }
    if(!$uiBeauty.IsChecked){$uiFace.IsChecked=$false}
    $uiBody.IsEnabled=$uiPerson.IsEnabled=$uiFace.IsChecked -and !$fixed
    if(!$uiFace.IsChecked){$uiBody.IsChecked=$uiPerson.IsChecked=$false}
    $uiNotice.Visibility=if($uiFace.IsChecked){'Visible'}else{'Collapsed'}
    $uiOnline.IsEnabled=$uiFace.IsChecked
    $uiResourcesPanel.Visibility=if($session.Result.Package -like 'Studio Lite *' -and ($uiBeauty.IsChecked -or $session.Result.CanFix)){'Visible'}else{'Collapsed'}
}
foreach($box in $uiBeauty,$uiFace,$uiConfigureEnvironment){$box.Add_Click($updateSelection)}
$refresh={
    param($sender=$null,$e=$null,[switch]$TranslateOnly)
    $uiRepair.IsEnabled=$uiRestore.IsEnabled=$uiExport.IsEnabled=$false
    $uiApply.IsEnabled=$uiRemove.IsEnabled=$false
    foreach($name in 'Core','Beauty','Face','Body','Person','Remove','Notice','Online'){
        $node=$layout.SelectSingleNode("//*[@Name='$name']")
        $key=if($name -eq 'Notice'){'Text'}else{'Content'}
        $window.FindName($name).$key=Get-SetupText ($node.GetAttribute($key))
    }
    $uiMpvUpdates.Content=Get-MpvText '检查更新' 'Check updates'
    $uiMpvShortcut.Content=Get-MpvText '开始菜单快捷方式' 'Start menu shortcut'
    $window.Title='PotTrace · mpv'
    $switchButton.Content=Get-SetupCaption '切换到 Full…' 'Switch to Full…'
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
        $r=Get-SetupCheck $window $session $session.Player $null $uiAssets.Text -Portable -TranslateOnly:$TranslateOnly
        $session.Result=$r
        $uiTitleText.Text="PotTrace · mpv   $($r.Package)"
        $uiCurrent.Text=($r.Checks|Where-Object Id -eq 'PotTraceVersion').Message
        $owner=$null
        if($r.Backend -eq 'Portable'){
            try{$owner=Get-MpvOwner $session.Player}catch{}
        }
        $uiRestoreEnvironment.IsEnabled=$owner -and [IO.File]::Exists((Get-EnvironmentBackup "$($session.Player)\Data"))
        $session.State=$owner.State
        $session.Retained=$false
        if(!$owner -and [IO.File]::Exists("$($session.Player)\Data\pottrace-owner.json")){
            try{$null=Get-RetainedMpv $session.Player;$session.Retained=$true}catch{}
        }
        if($owner){
            $uiCurrent.Text+="  ·  $($owner.State.Product) $($owner.State.Edition)    $($owner.State.Components -join ' · ')"
        }
        $switchButton.Visibility=if($r.Package -like '* Lite *'){'Visible'}else{'Collapsed'}
        $uiBeauty.IsEnabled=$r.Package -like 'Studio *'
        if($session.Selected -ne $session.Player){
            foreach($item in 'Beauty','Face','Body','Person'){
                $window.FindName($item).IsChecked=$uiBeauty.IsEnabled -and (!$owner -or $item -in $owner.State.Components)
            }
            $uiConfigureEnvironment.IsChecked=$false
            $session.Selected=$session.Player
            $session.Shortcut=$false
            $linkPath=Get-MpvLink
            if($owner -and [IO.File]::Exists($linkPath)){
                $shell=New-Object -ComObject WScript.Shell
                $session.Shortcut=Test-MpvShortcutOwner ($shell.CreateShortcut($linkPath)) $session.Player (Get-MpvOwner $session.Player)
            }
            $uiMpvShortcut.IsChecked=$session.Shortcut
            if($ResumeSelection -and !$session.Resumed -and $session.Player -eq $player){
                foreach($item in 'Beauty','Face','Body','Person'){
                    $window.FindName($item).IsChecked=$uiBeauty.IsEnabled -and ($item -in $ResumeSelection.Components)
                }
                $uiConfigureEnvironment.IsChecked=[bool]$ResumeSelection.ConfigureEnvironment
                $uiMpvShortcut.IsChecked=[bool]$ResumeSelection.Shortcut
                $session.Resumed=$true
            }
        }
        $uiApply.Content=switch($r.VersionAction){
            'Upgrade'{Get-SetupText '升级并应用'}
            'Install'{Get-MpvText '创建便携副本' 'Create portable copy'}
            default{Get-SetupText '应用更改'}
        }
        if($session.Retained){$uiApply.Content=Get-MpvText '重新接入并保留历史' 'Reconnect and keep history'}
        $uiRemove.IsEnabled=[bool]$owner -and 'Closed' -notin $r.Checks.Id
        $session.CanChange=$uiRemove.IsEnabled -or ($r.Backend -eq 'Source' -and $r.CoreReady)
        & $updateSelection
        $uiMpvUpdates.IsEnabled=$r.Package -ne 'unknown'
        $mode=if($r.Backend -eq 'Portable'){Get-MpvText '安装后自检' 'Self-test'}else{Get-MpvText '安装前检测' 'Preflight'}
        $status=if(!$r.CoreReady){Get-MpvText '统计不可用' 'Tracking unavailable'}elseif($r.StudioInstallable -and !$r.StudioReady){Get-SetupText '可安装 Studio，图像功能待配置'}elseif($r.StudioReady){Get-MpvText '统计和 Studio 检测通过' 'Tracking and Studio checks passed'}else{Get-MpvText '统计检测通过' 'Tracking checks passed'}
        if($owner -and $r.CoreReady -and ($r.VersionAction -eq 'Upgrade' -or $r.Package -notlike "$($owner.State.Product) $($owner.State.Edition) *")){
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
    }catch{
        $session.Result=$null
        $uiBlocker.Text=$_.Exception.Message
        $uiBlocker.Visibility='Visible'
    }finally{$window.Cursor=$null}
}
$uiLanguageChoice.Add_SelectionChanged({
    if($uiLanguageChoice.SelectedIndex -eq 1){Set-SetupLanguage en-US}else{Set-SetupLanguage zh-CN}
    & $refresh -TranslateOnly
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
$uiRemove.Add_Click({
    try{if(Request-MpvRemoval $session.Player){$window.Close()}}
    catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
})
$uiApply.Add_Click({
    $items=@('Core')+@('Beauty','Face','Body','Person'|Where-Object {$window.FindName($_).IsChecked})
    $prompt=$uiCurrent.Text+[Environment]::NewLine+($items -join ' · ')
    if($uiConfigureEnvironment.IsChecked){$prompt+=[Environment]::NewLine+$uiEnvironmentNote.Text}
    if($uiFace.IsChecked){$prompt+=[Environment]::NewLine+$uiNotice.Text}
    if(!(Show-SetupReview -Parent $window -Player $session.Player -Title $uiApply.Content -State $session.State -Selection $items -Note $prompt -TargetVersion $session.Result.TargetVersion)){return}
    $window.Cursor=[Windows.Input.Cursors]::Wait
    try{
        $opts=@{ConfigureEnvironment=[bool]$uiConfigureEnvironment.IsChecked;Components=$items;AssetDirectory=$uiAssets.Text;DownloadModels=($uiOnline.IsChecked -and $uiFace.IsChecked);AcceptMetrics=$uiFace.IsChecked}
        $job=@{Player=$session.Player;Installed=[bool]$session.State;Retained=$session.Retained;Options=$opts}
        $sku=if('Beauty' -in $items){'Studio'}else{'Standard'}
        $job.Destination=Join-Path $session.Player "PotTrace-mpv-$sku"
        Invoke-SetupWork $window (Get-SetupCaption '正在应用更改并复检…' 'Applying changes and checking the result…') {
            param($Base,$Work,$Locale)
            $ErrorActionPreference='Stop'
            . "$Base\MpvDiagnostics.ps1"
            Set-SetupLanguage $Locale
            $opts=$Work.Options
            if($Work.Retained){Invoke-MpvMaintenance -Player $Work.Player -Action Reconnect @opts}
            elseif($Work.Installed){Invoke-MpvMaintenance -Player $Work.Player -Action Apply @opts}
            else{& "$Base\Install.ps1" -MpvDirectory $Work.Player -Destination $Work.Destination @opts}
        } $job|Out-Null
        if(!$session.State -and !$job.Retained){$session.Player=$job.Destination}
        if($uiMpvShortcut.IsChecked -ne $session.Shortcut){
            Set-MpvShortcut $session.Player $uiMpvShortcut.IsChecked
        }
        [void][Windows.MessageBox]::Show($window,((Get-MpvText '已完成，便携副本位于' 'Done. Portable copy location')+[Environment]::NewLine+$session.Player),'PotTrace · mpv')
    }catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '操作未完成。{0}' $_.Exception.Message))}
    finally{$window.Cursor=$null;$session.Selected=''; & $refresh}
})
$window.Add_ContentRendered($refresh)
[void]$window.ShowDialog()
if($session.Full){
    Assert-SetupFullPackage $PSScriptRoot $session.Full mpv
    & "$($session.Full)\Manage.ps1" -Action Manage -MpvDirectory $session.Player -Language $potTraceSetupLocale.Code -ResumeSelection $session.Resume
}
