# Shared review and operation window. Never run a write from a checkbox handler.
function Get-SetupCaption([string]$Chinese,[string]$English){
 if($potTraceSetupLocale.Code -eq 'en-US'){$English}else{$Chinese}
}
function Show-SetupReview {
 param($Parent,[string]$Player,$State,[string[]]$Selection,[string]$Title,[string]$Note,
       [string]$Data,[string]$Owner,[switch]$Uninstall,[string]$TargetVersion,[switch]$DeleteConfirmation,[string]$Registration)
 Add-Type -AssemblyName PresentationFramework
 $dialog=[Windows.Markup.XamlReader]::Parse(@'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Width="566"
 SizeToContent="Height" WindowStartupLocation="CenterScreen" ResizeMode="NoResize"
 Background="#202124" Foreground="#E3E5E8" FontFamily="Microsoft YaHei UI" FontSize="14">
 <StackPanel Margin="22">
  <TextBlock Name="Heading" FontSize="20" Foreground="#90DFE9" FontWeight="SemiBold" TextWrapping="Wrap"/>
  <TextBlock Name="Path" Margin="0,8,0,12" TextWrapping="Wrap" Foreground="#C1D5E5"/>
  <Border Background="#292F36" Padding="14" CornerRadius="6">
   <TextBlock Name="Summary" LineHeight="23" TextWrapping="Wrap"/>
  </Border>
  <TextBlock Name="Notice" TextWrapping="Wrap" Margin="0,12" Foreground="#FFCB86"/>
  <Expander Name="Advanced" Foreground="#E3E5E8" Visibility="Collapsed">
   <StackPanel>
    <CheckBox Name="Clear" Margin="6,10" Foreground="#FFD69E"/>
    <TextBlock Name="Files" Margin="6,0" TextWrapping="Wrap" FontSize="12" Foreground="#B6C4D1"/>
   </StackPanel>
  </Expander>
  <StackPanel Margin="0,18,0,0" Orientation="Horizontal" HorizontalAlignment="Right">
   <Button Name="Back" IsCancel="True" IsDefault="True" Background="#363C44" Foreground="White" Padding="15,7"/>
   <Button Name="Confirm" Margin="10,0,0,0" Background="#385973" Foreground="White" Padding="15,7"/>
  </StackPanel>
 </StackPanel>
</Window>
'@)
 if($Parent -and $Parent.IsVisible){$dialog.Owner=$Parent;$dialog.WindowStartupLocation='CenterOwner'}
 $dialog.Title='PotTrace'
 $dialog.FindName('Heading').Text=$Title
 $dialog.FindName('Path').Text=$Player
 $clear=$dialog.FindName('Clear')
 $confirm=$dialog.FindName('Confirm')
 $dialog.FindName('Back').Content=Get-SetupCaption '取消' 'Cancel'
 $lines=@()
 if($State){$lines+="v$($State.Version)   $($State.Product) $($State.Edition)"}
 if($Uninstall){
  $lines+=Get-SetupCaption '移除组件和快捷方式，还原受管配置。' 'Remove components and shortcuts. Restore managed settings.'
  $lines+=Get-SetupCaption '默认保留历史和设置。个人文件始终保留。' 'Keep history and settings by default. Personal files are preserved.'
  $lines+=$Data
  $advanced=$dialog.FindName('Advanced')
  $advanced.Visibility='Visible'
  $advanced.Header=Get-SetupCaption '高级选项' 'Advanced'
  $clear.Content=Get-SetupCaption '同时清理本次安装的观看记录和设置' 'Also delete owned history and settings'
  $preview=Get-SetupCleanupPreview $Data $Owner -Registration $Registration
  if($preview.CanDelete -and $Registration){
   $names=@($preview.Cleanup.Files|ForEach-Object {[IO.Path]::GetFileName($_)})
   $dialog.FindName('Files').Text=$names -join ' · '
  }else{
   $clear.IsEnabled=$false
   $dialog.FindName('Files').Text=Get-SetupCaption '当前安装只能保留数据卸载。' 'This installation can only be uninstalled while keeping data.'
  }
  $keep=Get-SetupCaption '卸载并保留数据' 'Uninstall and keep data'
  $confirm.Content=$keep
  $clear.Add_Checked({$confirm.Content=Get-SetupCaption '核对清理清单…' 'Review files…'})
  $clear.Add_Unchecked({$confirm.Content=$keep})
  $advanced.Add_Collapsed({$clear.IsChecked=$false})
 }elseif($DeleteConfirmation){
  $lines+=Get-SetupCaption '卸载组件并永久删除下列观看记录和设置文件。其他文件保留。' 'Uninstall and permanently delete the listed history and settings files. Other files are kept.'
  $confirm.Content=Get-SetupCaption '永久删除并卸载' 'Delete permanently and uninstall'
  $confirm.Background='#903B37'
 }else{
  $plan=Get-SetupPreview $null $State $Selection
  if($plan.Added){$lines+=(Get-SetupCaption '新增　' 'Add    ')+($plan.Added -join ' · ')}
  if($plan.Kept){$lines+=(Get-SetupCaption '保留　' 'Keep    ')+($plan.Kept -join ' · ')}
  if($plan.Removed){$lines+=(Get-SetupCaption '移除　' 'Remove    ')+($plan.Removed -join ' · ')}
  if($State -and $TargetVersion -and $TargetVersion -ne $State.Version){
   $lines+=Get-SetupCaption "将更新到 v$TargetVersion，保留观看记录和设置。升级完成后无法回到上一版本。" "Update to v$TargetVersion and keep history and settings. You cannot return to the previous version after updating."
   $lines+=Get-SetupCaption '如需先备份，请取消并在统计窗口选择「文件 → 备份数据库」。' 'To back up first, cancel and choose File → Back up database in the statistics window.'
  }else{$lines+=Get-SetupCaption '保留现有观看记录和个人文件。' 'Keep current history and personal files.'}
  $confirm.Content=Get-SetupCaption '确认应用' 'Confirm changes'
 }
 $dialog.FindName('Summary').Text=$lines -join [Environment]::NewLine
 $dialog.FindName('Notice').Text=$Note
 $confirm.Add_Click({$dialog.DialogResult=$true})
 if(!$dialog.ShowDialog()){return}
 $cleanup=$null
 if($Uninstall -and $clear.IsChecked){
  $cleanup=$preview.Cleanup
  Assert-SetupCleanup $Data $Owner -Registration $Registration -Approval $cleanup
  $answer=Show-SetupReview -Parent $Parent -Player $Data -State $State -DeleteConfirmation -Title (Get-SetupCaption '永久清理并卸载' 'Permanently delete and uninstall') -Note (($names -join ' · ')+[Environment]::NewLine+(Get-SetupCaption '删除后无法恢复。' 'Deletion cannot be undone.'))
  if(!$answer){return}
  Assert-SetupCleanup $Data $Owner -Registration $Registration -Approval $cleanup
 }
 @{Confirmed=$true;DeleteData=[bool]$cleanup;Cleanup=$cleanup}
}

# Use a separate runspace for blocking I/O. Pump only the modal dispatcher;
# closing the indicator must never interrupt a write or start duplicate work.
function Invoke-SetupWork($Parent,[string]$Title,[scriptblock]$Task,$Options,[switch]$CanCancel){
 Add-Type -AssemblyName PresentationFramework
 $panel=[Windows.Markup.XamlReader]::Parse(@'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Title="PotTrace" Width="430"
 SizeToContent="Height" WindowStartupLocation="CenterScreen" Background="#202124" ResizeMode="NoResize">
 <StackPanel Margin="24"><TextBlock Name="Status" Foreground="#90DFE9" FontSize="15" TextWrapping="Wrap"/>
 <ProgressBar Height="6" Margin="0,16,0,0" IsIndeterminate="True" Foreground="#90DFE9"/>
 <Button Name="CancelCheck" HorizontalAlignment="Right" Padding="14,6" Margin="0,14,0,0" Visibility="Collapsed" Background="#363C44" Foreground="White"/>
 </StackPanel>
</Window>
'@)
 $panel.FindName('Status').Text=$Title
 if($Parent -and $Parent.IsVisible){$panel.Owner=$Parent;$panel.WindowStartupLocation='CenterOwner'}
 $runner=[PowerShell]::Create()
 $poll=New-Object Windows.Threading.DispatcherTimer
 $poll.Interval=[TimeSpan]::FromMilliseconds(90)
 try{
  $null=$runner.AddScript($Task.ToString()).AddArgument($PSScriptRoot).AddArgument($Options).AddArgument($potTraceSetupLocale.Code)
  $operation=$runner.BeginInvoke()
  $cancel=$panel.FindName('CancelCheck')
  $stop=@{Requested=$false}
  $requestStop={
   if($CanCancel -and !$stop.Requested -and !$operation.IsCompleted){
    $stop.Requested=$true
    $cancel.IsEnabled=$false
    $panel.FindName('Status').Text=Get-SetupCaption '正在结束检测…' 'Stopping checks…'
    $null=$runner.BeginStop($null,$null)
   }
  }
  if($CanCancel){
   $cancel.Visibility='Visible'
   $cancel.Content=Get-SetupCaption '取消检测' 'Cancel checks'
   $cancel.Add_Click($requestStop)
  }
  $panel.Add_Closing({param($s,$e) if(!$operation.IsCompleted){$e.Cancel=$true;& $requestStop}})
  $poll.Add_Tick({if($operation.IsCompleted){$poll.Stop();$panel.Close()}})
  $poll.Start()
  [void]$panel.ShowDialog()
  if($stop.Requested){throw [OperationCanceledException]::new((Get-SetupCaption '检测已取消，可重新检测。' 'Check cancelled. Retry when ready.'))}
  $output=$runner.EndInvoke($operation)
  if($runner.HadErrors -and $runner.Streams.Error.Count){throw $runner.Streams.Error[0]}
  $output
 }finally{$poll.Stop();$runner.Dispose()}
}

function Show-UpgradeSelection {
 Add-Type -AssemblyName PresentationFramework
 $win=[Windows.Markup.XamlReader]::Parse(@'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Title="PotTrace · Studio" Width="490" SizeToContent="Height" Background="#202124" WindowStartupLocation="CenterScreen" ResizeMode="NoResize">
 <Window.Resources><Style TargetType="CheckBox"><Setter Property="Foreground" Value="#ECF1F5"/><Setter Property="Margin" Value="0,7"/></Style></Window.Resources>
 <StackPanel Margin="22">
  <TextBlock Name="Base" Foreground="#90DFE9" FontSize="17" Margin="0,0,0,10"/>
  <CheckBox Name="Face"/><CheckBox Name="Body"/><CheckBox Name="Person"/>
  <TextBlock Name="Metrics" Margin="0,10" Foreground="#C1D5E5" TextWrapping="Wrap"/>
  <StackPanel Orientation="Horizontal" HorizontalAlignment="Right">
   <Button IsCancel="True" Name="Cancel" Padding="13,6" Margin="6,0"/>
   <Button Name="Next" Padding="13,6" Background="#385973" Foreground="White"/>
  </StackPanel>
 </StackPanel>
</Window>
'@)
 $win.FindName('Base').Text=Get-SetupCaption '升级到 Studio　·　包含基础美颜' 'Upgrade to Studio · Includes Beauty'
 foreach($name in 'Face','Body','Person','Cancel'){
  $node=([xml][IO.File]::ReadAllText("$PSScriptRoot\Manager.xaml")).SelectSingleNode("//*[@Name='$name']")
  $win.FindName($name).Content=Get-SetupText $node.GetAttribute('Content')
 }
 $win.FindName('Next').Content=Get-SetupCaption '预览变更' 'Review changes'
 $face=$win.FindName('Face')
 $sync={
  foreach($name in 'Body','Person'){
   $win.FindName($name).IsEnabled=$face.IsChecked
   if(!$face.IsChecked){$win.FindName($name).IsChecked=$false}
  }
  $win.FindName('Metrics').Text=if($face.IsChecked){Get-SetupText '选用 AI 即同意 MediaPipe 可能向 Google 发送性能和使用指标。影片画面和人物特征在本机处理。'}else{''}
 }
 $face.Add_Click($sync)
 & $sync
 $win.FindName('Next').Add_Click({$win.DialogResult=$true})
 if($win.ShowDialog()){@('Core','Beauty')+@('Face','Body','Person'|Where-Object {$win.FindName($_).IsChecked})}
}

function Get-SetupCheck($Window,$Session,[string]$Player,$Manifest,[string]$Assets,[switch]$Portable,[switch]$TranslateOnly){
 if(!$TranslateOnly -or !$Session.Check){
  $Session.Check=$null
  $Session.Check=Invoke-SetupWork $Window (Get-SetupCaption '正在检测播放器、组件和运行时…' 'Checking the player, components and runtime…') {
   param($Base,$InputPlan,$Locale)
   $ErrorActionPreference='Stop'
   if($InputPlan.Portable){. "$Base\MpvDiagnostics.ps1"}else{. "$Base\Components.ps1";. "$Base\CollectorConfig.ps1"}
   Set-SetupLanguage en-US
   Set-SetupLanguage zh-CN
   $potTraceSetupLocale.Pairs=@{}
   if($InputPlan.Portable){
    try{$bundle=Read-MpvBundle}catch{$bundle=$null}
    $report=Get-MpvCompatibility $InputPlan.Player $bundle $InputPlan.Assets
   }else{$report=Get-PlayerCompatibility $InputPlan.Player $InputPlan.Manifest}
   [pscustomobject]@{Report=$report;Pairs=$potTraceSetupLocale.Pairs}
  } @{Player=$Player;Manifest=$Manifest;Assets=$Assets;Portable=$Portable.IsPresent} -CanCancel
 }
 $report=$Session.Check.Report.PSObject.Copy()
 $pairs=$Session.Check.Pairs
 $report.Checks=@(foreach($check in $report.Checks){
  $copy=$check.PSObject.Copy()
  if($potTraceSetupLocale.Code -eq 'en-US'){
   foreach($prop in 'Message','Advice'){
    $s=$copy.$prop
    if(!$s){continue}
    # Translate enclosing templates before their already-formatted nested captions.
    foreach($part in $pairs.Keys|Sort-Object Length -Descending){
     if($part -and $s.Contains($part)){$s=$s.Replace($part,$pairs[$part])}
    }
    $copy.$prop=$s
   }
  }
  $copy
 })
 $report
}

function Show-SetupUpdates([string]$Program,$Info){
 $product=if($Info.PackageProduct){$Info.PackageProduct}else{$Info.Product}
 $variant=if($Info.Variant){$Info.Variant}else{'win11'}
 $channel=if($Info.Channel){$Info.Channel}else{'dev'}
 if(!('PotTrace.Versioning.ReleaseVersion' -as [type])){Add-Type -Path "$PSScriptRoot\ReleaseVersion.cs"}
 if(![PotTrace.Versioning.ReleaseVersion]::IsValid($Info.Version) -or $product -cnotin 'Studio','Standard' -or
    $Info.Edition -cnotin 'Full','Lite' -or $variant -cnotin 'win10','win11' -or $channel -cnotin 'dev','stable'){
  throw '[Version] Invalid package'
 }
 $start=[Diagnostics.ProcessStartInfo]::new()
 $start.FileName=$Program
 $start.WorkingDirectory=[IO.Path]::GetDirectoryName($Program)
 $start.UseShellExecute=$false
 $start.Arguments=@('--setup-updates',$Info.Version,$product,$Info.Edition,$potTraceSetupLocale.Code,$variant,$channel) -join ' '
 [void][Diagnostics.Process]::Start($start)
}

function Select-SetupFullPackage($Parent,[string]$Backend){
 $dialog=[Microsoft.Win32.OpenFileDialog]::new()
 $dialog.Filter='PotTrace Full|manifest.json'
 $dialog.Title=Get-SetupCaption '选择可信的同版本 Full 安装包中的 manifest.json' 'Select manifest.json from a trusted matching Full installer'
 if(!$dialog.ShowDialog($Parent)){return}
 $path=[IO.Path]::GetDirectoryName($dialog.FileName)
 try{Assert-SetupFullPackage $PSScriptRoot $path $Backend}
 catch{
  $notice=Get-SetupCaption '请选择同版本、同播放器、同产品的完整 Full 包，并核对安装脚本。' 'Choose the same version, player and product. Check that the Full installer is intact.'
  [void][Windows.MessageBox]::Show($Parent,$notice)
  return
 }
 $path
}
