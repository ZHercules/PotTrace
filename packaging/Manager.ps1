function Show-ComponentManager([string]$Player,$Manifest,$State){
 Add-Type -AssemblyName PresentationFramework
 Add-Type -AssemblyName System.Windows.Forms
 $window=[Windows.Markup.XamlReader]::Parse([IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml"))
 foreach($id in 'TitleText','Target','Current','Hint','Beauty','Face','Body','Person','ResourcesPanel','Assets','Online','Browse','Notice','Apply','Undo','Remove'){
  Set-Variable -Name "ui$id" -Value $window.FindName($id)
 }
 $uiTitleText.Text="PotTrace   $($Manifest.Product)  /  $($Manifest.Edition)   v$($Manifest.Version)"
 $uiTarget.Text=$Player
 $uiCurrent.Text=if($State){"已安装  $($State.Product)  $($State.Edition)  v$($State.Version)   $($State.Components -join ' · ')"}else{'首次安装'}
 $uiRemove.IsEnabled=[bool]$State
 $uiUndo.IsEnabled=[bool]$State.Rollback
 $available=$Manifest.Product -eq 'Studio'
 if($available){
  try{Assert-StudioPlayer $Player (Read-PlayerIni "$Player\PotPlayerMini64.ini")}
  catch{$available=$false}
 }
 $uiBeauty.IsEnabled=$available
 $lite=$Manifest.Edition -eq 'Lite'
 $uiHint.Text=if($Manifest.Product -ne 'Studio'){'本包提供 Standard 播放统计。美颜与美体请使用 Studio 包。'}
 elseif(!$available){'当前播放器不符合 Studio 要求。仅安装统计，保留现有渲染器。'}
 elseif($lite){'基础美颜需要 ReShade_Setup_6.9.0_Addon.exe 所在目录。模型可放在同一目录，也可勾选在线下载。'}
 else{'本地完整包已包含图形库与 AI 资源，无需联网安装。'}
 foreach($id in 'Beauty','Face','Body','Person'){
  $window.FindName($id).IsChecked=$available -and ($State.Components -contains $id)
 }
 $update={
  $uiFace.IsEnabled=$uiBeauty.IsChecked
  if(!$uiFace.IsEnabled){$uiFace.IsChecked=$false}
  $uiBody.IsEnabled=$uiPerson.IsEnabled=$uiFace.IsChecked
  if(!$uiFace.IsChecked){$uiBody.IsChecked=$uiPerson.IsChecked=$false}
  $uiResourcesPanel.Visibility=if($lite -and $uiBeauty.IsChecked){'Visible'}else{'Collapsed'}
  $uiOnline.IsEnabled=$uiFace.IsChecked
  $uiNotice.Visibility=if($uiFace.IsChecked){'Visible'}else{'Collapsed'}
 }
 $uiBeauty.Add_Click($update)
 $uiFace.Add_Click($update)
 & $update
 $uiBrowse.Add_Click({
  $picker=New-Object Windows.Forms.FolderBrowserDialog
  try{if($picker.ShowDialog() -eq 'OK'){$uiAssets.Text=$picker.SelectedPath}}finally{$picker.Dispose()}
 })
 $uiApply.Add_Click({
  if($lite -and $uiBeauty.IsChecked -and ![IO.Directory]::Exists($uiAssets.Text)){
   [void][Windows.MessageBox]::Show($window,'请先选择本地资源目录。');return
  }
  if($State.Components -contains 'Beauty' -and !$uiBeauty.IsChecked -and
     [Windows.MessageBox]::Show($window,'将停用 Studio 图像组件并保留播放统计，继续吗？','PotTrace','YesNo') -ne 'Yes'){return}
  $window.Tag='Install'
  $window.DialogResult=$true
 })
 $uiRemove.Add_Click({
  if([Windows.MessageBox]::Show($window,'卸载全部组件并保留历史和设置？','PotTrace','YesNo') -eq 'Yes'){
   $window.Tag='Uninstall';$window.DialogResult=$true
  }
 })
 $uiUndo.Add_Click({$window.Tag='Rollback';$window.DialogResult=$true})
 if($window.ShowDialog()){
  $components=@('Core')
  foreach($id in 'Beauty','Face','Body','Person'){if($window.FindName($id).IsChecked){$components+=$id}}
  return @{Action=$window.Tag;Components=$components;AssetDirectory=$uiAssets.Text;DownloadModels=($uiOnline.IsChecked -and $uiFace.IsChecked)}
 }
}
