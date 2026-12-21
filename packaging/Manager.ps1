. "$PSScriptRoot\SetupUI.ps1"
function Show-ComponentManager([string]$Player,$Manifest,$State,$LastFailure=$null,$Pending=$null){
 Add-Type -AssemblyName PresentationFramework
 Add-Type -AssemblyName System.Windows.Forms
 $layout=[xml][IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml")
 $window=[Windows.Markup.XamlReader]::Parse($layout.OuterXml)
 # Capture only static captions, before paths or diagnostics are assigned.
 $labels=foreach($node in $layout.SelectNodes('//*[@Name] | /*')){
  foreach($property in 'Title','Header','Text','Content'){
   $key=$node.GetAttribute($property)
   if(!$key){continue}
   $control=if($node -eq $layout.DocumentElement){$window}else{$window.FindName($node.GetAttribute('Name'))}
   @{Control=$control;Property=$property;Key=$key}
  }
 }
 $choice=$window.FindName('LanguageChoice')
 $choice.SelectedIndex=if($potTraceSetupLocale.Code -eq 'en-US'){1}else{0}
 $window.MaxHeight=[Math]::Max(320,[Windows.SystemParameters]::WorkArea.Height-32)
 foreach($id in 'ConfigureEnvironment','RestoreEnvironment','Reselect','Summary','Blocker','Details','DetailsText','Refresh','Export','Repair','Restore','TitleText','Target','Current','Hint','Beauty','Face','Body','Person','ResourcesPanel','Assets','Online','Browse','Notice','Apply','Undo','Remove'){
  Set-Variable -Name "ui$id" -Value $window.FindName($id)
 }
 $uiTitleText.Text="PotTrace   $($Manifest.Product)  /  $($Manifest.Edition)   v$($Manifest.Version)"
 if($Manifest.Variant -eq 'win10'){$uiTitleText.Text+='  ·  Win10'}
 $uiTarget.Text=$Player
 $updateButton=$window.FindName('MpvUpdates')
 $updateButton.Visibility='Visible'
 $updateButton.Add_Click({
  try{
   $info=if($State){$State}else{$Manifest}
   foreach($file in $Manifest.Files|Where-Object Path -like 'app/*'){
    $path=Join-Path $PSScriptRoot $file.Path
    Assert-NoRedirect $path
    Assert-Digest $path $file.Sha256
   }
   Show-SetupUpdates "$PSScriptRoot\app\PotTrace.exe" $info
  }catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
 })
 $uiRemove.IsEnabled=[bool]$State
 $uiUndo.IsEnabled=[bool]$State.Rollback
 $lite=$Manifest.Edition -eq 'Lite'
 $studio=$Manifest.Product -eq 'Studio'
 $fullButton=$window.FindName('SwitchFull')
 if($lite){$fullButton.Visibility='Visible'}
 $fullButton.Add_Click({
  $folder=Select-SetupFullPackage $window potplayer
  if($folder){$session.Package=$folder;$window.Tag='SwitchFull';$window.DialogResult=$true}
 })
 $session=@{Result=$null;Failure=$LastFailure}
 $translate={
  $fullButton.Content=Get-SetupCaption '切换到 Full…' 'Switch to Full…'
  $updateButton.Content=Get-SetupCaption '检查更新' 'Check updates'
  foreach($caption in $labels){
   $caption.Control.($caption.Property)=Get-SetupText $caption.Key
  }
  $uiHint.Text=if(!$studio){(Get-SetupText '本包提供 Standard 播放统计。美颜与美体请使用 Studio 包。')}
 elseif($lite){(Get-SetupText '基础美颜需要 ReShade_Setup_6.9.0_Addon.exe 所在目录。模型可放在同一目录，也可勾选在线下载。')}
 else{(Get-SetupText '本地完整包已包含图形库与 AI 资源，无需联网安装。')}
 }
 & $translate
 $update={
  if($session.Result.VersionAction -eq 'Same'){
   $selection=@('Core')
   foreach($name in 'Beauty','Face','Body','Person'){if($window.FindName($name).IsChecked){$selection+=$name}}
   $uiApply.Content=if($session.Result.CanRepairFiles -and ($selection -join ',') -eq ($State.Components -join ',')){
    Get-SetupText '一键修复'
   }else{Get-SetupText '应用更改'}
  }
  $uiApply.IsEnabled=[bool]$session.Result.CoreReady -and (!$uiBeauty.IsChecked -or $session.Result.StudioInstallable)
  $uiFace.IsEnabled=$uiBeauty.IsChecked
  if(!$uiFace.IsEnabled){$uiFace.IsChecked=$false}
  $uiBody.IsEnabled=$uiPerson.IsEnabled=$uiFace.IsChecked
  if(!$uiFace.IsChecked){$uiBody.IsChecked=$uiPerson.IsChecked=$false}
  $uiResourcesPanel.Visibility=if($lite -and $uiBeauty.IsChecked){'Visible'}else{'Collapsed'}
  $uiOnline.IsEnabled=$uiFace.IsChecked
  $uiNotice.Visibility=if($uiFace.IsChecked){'Visible'}else{'Collapsed'}
 }
 $refresh={
  param([bool]$translateOnly=$false)
  $uiApply.IsEnabled=$uiRepair.IsEnabled=$uiRestore.IsEnabled=$uiExport.IsEnabled=$false
  $first=!$session.Result
  try{
   $result=Get-SetupCheck $window $session $Player $Manifest -TranslateOnly:$translateOnly
   $session.Result=$result
   $versionCheck=$result.Checks | Where-Object Id -eq 'PotTraceVersion'
   $uiCurrent.Text=$versionCheck.Message
   if($State){$uiCurrent.Text+=[Environment]::NewLine+(Get-SetupText '当前组件　{0}  {1}   {2}' $($State.Product) $($State.Edition) $($State.Components -join ' · '))}
   $uiApply.Content=switch($result.VersionAction){
    'Upgrade' {(Get-SetupText '升级并应用')}
    'Downgrade' {(Get-SetupText '降级并应用…')}
    default {(Get-SetupText '应用更改')}
   }
   if($session.Failure){$result.Checks=@($session.Failure)+$result.Checks}
   $label=if(!$result.CoreReady){(Get-SetupText '暂不能安装')}elseif($result.StudioInstallable -and !$result.StudioReady){(Get-SetupText '可安装 Studio，图像功能待配置')}elseif($result.StudioReady){(Get-SetupText '统计及 Studio 可选')}else{(Get-SetupText '可安装统计')}
   $uiSummary.Text="$label   ·   PotPlayer $($result.Version)   ·   $($result.Backend)"
   $bad=@($result.Checks | Where-Object {($_.Scope -ne 'Studio' -or $studio) -and $_.Status -in 'Fail','Warn'} | Sort-Object {if($_.Status -eq 'Fail'){0}elseif($_.Id -eq 'Renderer'){1}else{2}})
   $uiBlocker.Text=if($bad){"[$($bad[0].Id)] $($bad[0].Message) $($bad[0].Advice)"}else{''}
   $uiBlocker.Visibility=if($bad){'Visible'}else{'Collapsed'}
   $names=@{Fail=(Get-SetupText '异常');Pass=(Get-SetupText '通过');Info=(Get-SetupText '提示');Warn=(Get-SetupText '注意')}
   $uiDetailsText.Text=($result.Checks | ForEach-Object {
    $scope=if($_.Scope -eq 'Studio'){'Studio'}else{(Get-SetupText '通用')}
    "$($names[$_.Status]) · $scope [$($_.Id)] $($_.Message) $($_.Advice)".Trim()
   }) -join [Environment]::NewLine
   if($first -and $bad){$uiDetails.IsExpanded=$true}
   $uiRepair.IsEnabled=$result.CanRepairRenderer
   $uiRestore.IsEnabled=$result.CanUndo
   $uiExport.IsEnabled=$true
   $updateButton.IsEnabled=!($result.Checks |Where-Object {$_.Status -eq 'Fail' -and $_.Id -in 'Runtime','Bundle'})
   $uiApply.IsEnabled=$result.CoreReady
   $uiRestoreEnvironment.IsEnabled=$State -and $State.DataRoot -and [IO.File]::Exists((Get-EnvironmentBackup $State.DataRoot))
   if($first){
    $wanted=if($Pending){$Pending.Components}else{$State.Components}
    foreach($id in 'Beauty','Face','Body','Person'){
     $window.FindName($id).IsChecked=$studio -and ($wanted -contains $id)
    }
    if($Pending){
     $uiAssets.Text=$Pending.AssetDirectory
     $uiOnline.IsChecked=[bool]$Pending.DownloadModels
     $uiConfigureEnvironment.IsChecked=[bool]$Pending.ConfigureEnvironment
    }
   }
   $uiBeauty.IsEnabled=$studio -and ($result.StudioInstallable -or $uiBeauty.IsChecked)
   & $update
  }catch{
   $session.Result=$null
   $uiBlocker.Text=if($_.Exception -is [OperationCanceledException]){$_.Exception.Message}else{Get-SetupText '检测失败，请核对包与目录。{0}' $($_.Exception.Message)}
   $uiBlocker.Visibility='Visible'
  }
 }
 $choice.Add_SelectionChanged({
  if($choice.SelectedIndex -eq 1){Set-SetupLanguage 'en-US'}else{Set-SetupLanguage 'zh-CN'}
  & $translate
  & $refresh $true
 })
 $uiRefresh.Add_Click({$session.Failure=$null;& $refresh})
 $uiExport.Add_Click({
  $save=New-Object Microsoft.Win32.SaveFileDialog
  $save.FileName='PotTrace-check-'+(Get-Date -Format 'yyyyMMdd-HHmmss')+'.json'
  $save.Filter=(Get-SetupText '脱敏诊断报告（仅新文件）|*.json')
  $save.Title=(Get-SetupText '导出当前检测结果，不含路径、影片和配置原文')
  $save.OverwritePrompt=$false
  if($save.ShowDialog($window)){
   try{
    Export-CompatibilityReport $session.Result $save.FileName
    [void][Windows.MessageBox]::Show($window,(Get-SetupText '已保存本地诊断报告，未上传。'))
   }catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '无法导出。请另选可写目录和未使用的 .json 文件名。'))}
  }
 })
 $change={
  param($undoChange)
  $r=$session.Result
  $target=if($undoChange){(Get-SetupText '恢复备份中的原渲染器设置，可能导致 Studio 无法启动')}elseif($r.Version -eq '1.7.23172.0'){(Get-SetupText '将 VideoRen2 设为 15，切换为内置 D3D11')}else{(Get-SetupText '移除 VideoRen2 覆盖，恢复默认 EVR')}
  $source=if($r.Backend -eq 'INI'){(Get-SetupText '目标播放器的 INI')}else{(Get-SetupText '当前用户注册表，使用此配置的其他播放器也会受影响')}
  $note=if($undoChange){(Get-SetupText '撤销后将移除本次备份。')}else{(Get-SetupText '先在本机备份原值，可单独撤销。安装和卸载不会自动撤销此修改。')}
  $prompt="$Player"+[Environment]::NewLine+(Get-SetupText '{0}。{1}。{2} 确认继续？' $source $target $note)
  if([Windows.MessageBox]::Show($window,$prompt,(Get-SetupText '确认修改播放器设置'),'YesNo','Warning','No') -ne 'Yes'){return}
  try{
   Invoke-RendererChange $Player $Manifest $r -Undo:$undoChange
   $session.Failure=$null
   [void][Windows.MessageBox]::Show($window,(Get-SetupText '设置已更改并复核。组件选择需另行应用。'))
  }catch{[void][Windows.MessageBox]::Show($window,(Get-SetupText '操作未完成。{0}' $($_.Exception.Message)))}
  & $refresh
 }
 $uiRestoreEnvironment.Add_Click({
  try{
   Restore-PlayerEnvironment $Player $State
   $uiConfigureEnvironment.IsChecked=$false
   [void][Windows.MessageBox]::Show($window,(Get-SetupText '已还原配置。播放统计和图像功能将按还原后的设置运行。'))
  }catch{[void][Windows.MessageBox]::Show($window,$_.Exception.Message)}
  & $refresh
 })
 $uiRepair.Add_Click({& $change $false})
 $uiRestore.Add_Click({& $change $true})
 $uiBeauty.Add_Click($update)
 $uiFace.Add_Click($update)
 & $refresh
 $uiBrowse.Add_Click({
  $picker=New-Object Windows.Forms.FolderBrowserDialog
  try{if($picker.ShowDialog() -eq 'OK'){$uiAssets.Text=$picker.SelectedPath}}finally{$picker.Dispose()}
 })
 $uiApply.Add_Click({
  if($lite -and $uiBeauty.IsChecked -and ![IO.Directory]::Exists($uiAssets.Text)){
   [void][Windows.MessageBox]::Show($window,(Get-SetupText '请先选择本地资源目录。'));return
  }
  if($session.Result.VersionAction -eq 'Downgrade'){
   $changeVersion=$session.Result.Checks | Where-Object Id -eq 'PotTraceVersion'
   $prompt="$($changeVersion.Message)"+[Environment]::NewLine+(Get-SetupText '{0} 确认降级并应用所选组件？' $($changeVersion.Advice))
   if([Windows.MessageBox]::Show($window,$prompt,(Get-SetupText '确认降级'),'YesNo','Warning','No') -ne 'Yes'){return}
  }
  if($State.Components -contains 'Beauty' -and !$uiBeauty.IsChecked -and
     [Windows.MessageBox]::Show($window,(Get-SetupText '将停用 Studio 图像组件并保留播放统计，继续吗？'),'PotTrace','YesNo','Warning','No') -ne 'Yes'){return}
  $window.Tag='Install'
  $window.DialogResult=$true
 })
 $uiReselect.Add_Click({$window.Tag='Reselect';$window.DialogResult=$true})
 $uiRemove.Add_Click({
  $window.Tag='Uninstall';$window.DialogResult=$true
 })
 $uiUndo.Add_Click({$window.Tag='Rollback';$window.DialogResult=$true})
 if($window.ShowDialog()){
  $components=@('Core')
  foreach($id in 'Beauty','Face','Body','Person'){if($window.FindName($id).IsChecked){$components+=$id}}
  if($window.Tag -eq 'SwitchFull'){return @{Action='SwitchFull';Folder=$session.Package;Components=$components;ConfigureEnvironment=[bool]$uiConfigureEnvironment.IsChecked}}
  return @{Action=$window.Tag;ConfigureEnvironment=[bool]$uiConfigureEnvironment.IsChecked;Components=$components;AssetDirectory=$uiAssets.Text;DownloadModels=($uiOnline.IsChecked -and $uiFace.IsChecked)}
 }
}
