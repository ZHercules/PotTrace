. "$PSScriptRoot\Language.ps1"
# PotPlayer stores private filters in numbered Override sections followed by Type=-2.
$collectorClsid='{A5092F25-09C8-46EB-9138-638E3C0B4287}'
$studioFeedClsid='{D2B62792-14F3-408C-82D0-B4F47D400346}'
function Read-PlayerIni([string]$Path) {
 if(-not [IO.File]::Exists($Path)){throw (Get-SetupText '[Profile] 此配置需要现有的 PotPlayerMini64.ini，请核对版本和配置来源。')}
 $bytes=[IO.File]::ReadAllBytes($Path)
 if($bytes.Length -lt 2 -or $bytes[0] -ne 255 -or $bytes[1] -ne 254){throw (Get-SetupText '[Profile] PotPlayer INI 需要带 BOM 的 UTF-16LE 编码，请先备份再由播放器保存。')}
 return [Text.UnicodeEncoding]::new($false,$true,$true).GetString($bytes,2,$bytes.Length-2)
}
function Save-PlayerIni([string]$Path,[string]$Before,[string]$After) {
 if((Read-PlayerIni $Path) -cne $Before){throw (Get-SetupText '播放器配置在操作期间发生变化，请关闭播放器后重试。')}
 $temp=Join-Path (Split-Path $Path) ([Guid]::NewGuid().ToString('N')+'.tmp')
 try {
  [IO.File]::WriteAllText($temp,$After,[Text.Encoding]::Unicode)
  [IO.File]::Replace($temp,$Path,$temp+'.bak')
 }finally{
  foreach($f in @($temp,($temp+'.bak'))){if([IO.File]::Exists($f)){[IO.File]::Delete($f)}}
 }
}
function Get-OverrideSections([string]$Text){
 $blocks=[regex]::Matches($Text,'(?ims)^\[Override\\(?<index>\d{4})\][ \t]*\r?\n(?<body>.*?)(?=^\[|\z)')
 if($blocks.Count -ne [regex]::Matches($Text,'(?im)^\[Override\\').Count){throw (Get-SetupText '存在未知滤镜配置格式。')}
 for($i=0;$i -lt $blocks.Count;$i++){
  $block=$blocks[$i]
  if([int]$block.Groups['index'].Value -ne $i){throw (Get-SetupText '滤镜编号不连续，无法安全修改。')}
  if(($block.Groups['body'].Value.Trim() -eq 'Type=-2') -ne ($i -eq $blocks.Count-1)){throw (Get-SetupText '滤镜配置结束标记不正确。')}
  $block
 }
}
function Get-CollectorLines([string]$Ax){
 @('Type=1',"Path=$Ax","CLSID=$collectorClsid",'Name=PotTrace Collector','Disabled=0','FilterType=0','Merit=2097152','MeritHi=0','mod0000={73646976-0000-0010-8000-00AA00389B71}','mod0001={00000000-0000-0000-0000-000000000000}')
}
function Get-StudioFeedLines([string]$Ax){
 (Get-CollectorLines $Ax) -replace [regex]::Escape($collectorClsid),$studioFeedClsid -replace '^Name=PotTrace Collector$','Name=PotTrace Studio Feed'
}

function Test-CollectorPath([string]$Path,[string]$Ax){
 if(!$Path){return $false}
 $value=$Path.Trim().Trim('"')
 if(![IO.Path]::IsPathRooted($value)){return $value -eq [IO.Path]::GetFileName($Ax)}
 try{[IO.Path]::GetFullPath($value) -eq [IO.Path]::GetFullPath($Ax)}catch{$false}
}
# Inspection only. Do not append to third-party lists until real playback order is validated.
function Get-RegistryFilterLayout($Key,[string]$Ax){
 $list=$Key.OpenSubKey('Override')
 if(!$list){return 'Absent'}
 try{
  $names=@($list.GetSubKeyNames()|Sort-Object)
  if($list.ValueCount -or $names.Count -gt 9999){return 'Invalid'}
  for($i=0;$i -lt $names.Count;$i++){
   if($names[$i] -cne ('{0:D4}' -f $i)){return 'Invalid'}
   $item=$list.OpenSubKey($names[$i])
   if(!$item){return 'Invalid'}
   try{
    if($item.SubKeyCount -or 'Type' -notin $item.GetValueNames() -or $item.GetValueKind('Type') -ne 'DWord'){return 'Invalid'}
    $type=$item.GetValue('Type')
    if($type -eq -2){
     if($i -ne $names.Count-1 -or $item.ValueCount -ne 1){return 'Invalid'}
     return 'Terminated'
    }
    if($type -notin 0,1){return 'Invalid'}
    if($item.GetValue('CLSID') -in @($collectorClsid,$studioFeedClsid) -or (Test-CollectorPath $item.GetValue('Path') $Ax)){return 'Duplicate'}
   }finally{$item.Dispose()}
  }
  return 'Existing'
 }finally{$list.Dispose()}
}

# The diagnostic registry installation owns only a newly created filter list.
# Existing lists need insertion/renumbering and are left to the INI installer.
function New-RegistryCollectorList($playerProfileKey,[string]$Ax,[bool]$StudioFeed=$false) {
 if($playerProfileKey.GetSubKeyNames() -contains 'Override'){throw (Get-SetupText '已有外部滤镜配置，无法以空列表方式安装。')}
 $list=$playerProfileKey.CreateSubKey('Override')
 $created=@()
 try {
  $names=@('0000','0001')
  if($StudioFeed){$names+='0002'}
  foreach($name in $names){
   $entry=$list.CreateSubKey($name);$created+=$name
   try{
    $lines=if($name -eq '0000'){Get-CollectorLines $Ax}elseif($StudioFeed -and $name -eq '0001'){Get-StudioFeedLines $Ax}else{'Type=-2'}
    foreach($line in $lines){
     $field,$value=$line -split '=',2
     if($field -in @('Type','Disabled','FilterType','Merit','MeritHi')){$entry.SetValue($field,[int]$value,[Microsoft.Win32.RegistryValueKind]::DWord)}
     else{$entry.SetValue($field,$value,[Microsoft.Win32.RegistryValueKind]::String)}
    }
   }finally{$entry.Dispose()}
  }
 }catch{
  foreach($name in $created){$list.DeleteSubKey($name,$false)}
  $list.Dispose();$playerProfileKey.DeleteSubKey('Override',$false);throw
 }finally{$list.Dispose()}
}
function Assert-RegistryCollectorList($playerProfileKey,[string]$Ax,[bool]$StudioFeed=$false){
 $list=$playerProfileKey.OpenSubKey('Override')
 if(-not $list){throw (Get-SetupText '登记的滤镜列表已移除。')}
 try{
  $names=@($list.GetSubKeyNames() | Sort-Object)
  # Registry mode drops the trailing -2 sentinel when PotPlayer saves its preferences.
  $expected=if($StudioFeed){'0000,0001','0000,0001,0002'}else{'0000','0000,0001'}
  if($list.ValueCount -or ($names -join ',') -notin $expected){throw (Get-SetupText '滤镜列表已有其他配置，请保留并检查。')}
  foreach($name in $names){
   $entry=$list.OpenSubKey($name)
   try{
    $lines=@(if($name -eq '0000'){Get-CollectorLines $Ax}elseif($StudioFeed -and $name -eq '0001'){Get-StudioFeedLines $Ax}else{'Type=-2'})
    if($entry.SubKeyCount -or $entry.ValueCount -ne $lines.Count){throw (Get-SetupText '滤镜登记字段已修改。')}
    foreach($line in $lines){
     $field,$value=$line -split '=',2
     $kind=if($field -in @('Type','Disabled','FilterType','Merit','MeritHi')){'DWord'}else{'String'}
     if($entry.GetValueKind($field).ToString() -ne $kind -or [string]$entry.GetValue($field) -ne $value){throw (Get-SetupText '滤镜登记值已修改。')}
    }
   }finally{$entry.Dispose()}
  }
 }finally{$list.Dispose()}
}
function Remove-RegistryCollectorList($playerProfileKey,[string]$Ax,[bool]$StudioFeed=$false){
 Assert-RegistryCollectorList $playerProfileKey $Ax $StudioFeed
 $list=$playerProfileKey.OpenSubKey('Override',$true)
 try{if($StudioFeed){$list.DeleteSubKey('0002',$false)};foreach($name in @('0000','0001')){$list.DeleteSubKey($name,$false)}}finally{$list.Dispose()}
 $playerProfileKey.DeleteSubKey('Override')
}
function Add-CollectorOverride([string]$Text,[string]$Ax,[bool]$StudioFeed=$false){
 $blocks=@(Get-OverrideSections $Text)
 foreach($block in $blocks){
  foreach($field in [regex]::Matches($block.Groups['body'].Value,'(?im)^\s*Path\s*=(.*)$')){
   if(Test-CollectorPath $field.Groups[1].Value $Ax){throw (Get-SetupText '已有相同路径的未登记滤镜。')}
  }
 }
 if($Text.IndexOf($collectorClsid,[StringComparison]::OrdinalIgnoreCase) -ge 0 -or
    $Text.IndexOf($studioFeedClsid,[StringComparison]::OrdinalIgnoreCase) -ge 0){throw (Get-SetupText '已有同 CLSID 的未登记滤镜。')}
 $nl=if($Text.Contains("`r`n")){"`r`n"}else{"`n"}
 $index=[Math]::Max(0,$blocks.Count-1)
 if($index+[int]$StudioFeed -ge 9999){throw (Get-SetupText '滤镜列表已满。')}
 $header='[Override\{0:D4}]' -f $index
 $next='[Override\{0:D4}]' -f ($index+1)
 $entry=$header+$nl+((Get-CollectorLines $Ax) -join $nl)+$nl
 if($StudioFeed){
  $entry+=$next+$nl+((Get-StudioFeedLines $Ax) -join $nl)+$nl
  $next='[Override\{0:D4}]' -f ($index+2)
 }
 if($blocks.Count){
  $offset=$blocks[-1].Index
  return $Text.Remove($offset,$header.Length).Insert($offset,$entry+$next)
 }
 $sep=if($Text.EndsWith("`n")){''}else{$nl}
 return $Text+$sep+$entry+$next+$nl+'Type=-2'+$nl
}
function Remove-CollectorOverride([string]$Text,[string]$Ax,[bool]$HadTerminator,[bool]$StudioFeed=$false){
 $blocks=@(Get-OverrideSections $Text)
 if($blocks.Count -lt 2){throw (Get-SetupText '登记的滤镜配置已变动，保留当前配置。')}
 $ours=$blocks[-2]
 $lines=@($ours.Groups['body'].Value.Trim() -split '\r?\n' | Where-Object {$_.Trim()} | Sort-Object)
 $expected=if($StudioFeed){Get-StudioFeedLines $Ax | Sort-Object}else{Get-CollectorLines $Ax | Sort-Object}
 if(($lines -join "`n") -ne ($expected -join "`n")){throw (Get-SetupText '登记的滤镜内容或顺序已修改，请检查后再卸载。')}
 $last=$blocks[-1]
 $result=if($HadTerminator -or $StudioFeed){
  $Text.Remove($last.Index,("[Override\0000]").Length).Insert($last.Index,('[Override\{0:D4}]' -f ($blocks.Count-2)))
 }else{$Text.Remove($last.Index,$last.Length)}
 $result=$result.Remove($ours.Index,$ours.Length)
 if($StudioFeed){return Remove-CollectorOverride $result $Ax $HadTerminator}
 return $result
}
