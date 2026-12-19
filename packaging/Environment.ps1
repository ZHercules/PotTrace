$mpvRendererOptions=[ordered]@{
 'vo'='gpu-next';'gpu-api'='d3d11';'gpu-context'='d3d11'
 'd3d11-output-mode'='window';'d3d11-output-format'='rgba8';'d3d11-output-csp'='srgb'
}

# Both installers create Windows shell links. Their hotkeys are independent of
# the shortcuts registered by the running app.
function ConvertTo-ShortcutHotkey([string]$Hotkey,[switch]$Mpv){
 $text=$Hotkey.Trim()
 if(!$text -or $text -eq 'None'){return ''}
 if($text -eq 'Default'){
  if($Mpv){return 'Ctrl+Alt+Shift+P'}
  return 'Ctrl+Alt+Shift+H'
 }
 $parts=$text -split '\s*\+\s*'
 $key=$parts[-1].ToUpperInvariant()
 $modifiers=@('Ctrl','Alt','Shift' | Where-Object {$_ -in $parts})
 if($modifiers.Count -lt 2 -or $modifiers.Count+1 -ne $parts.Count -or $key -cnotmatch '^([A-Z0-9]|F([1-9]|10|11))\z'){
  throw (Get-SetupText '启动热键需包含 Ctrl、Alt、Shift 中的两个或三个，再加 A–Z、0–9 或 F1–F11。留空可清除热键。')
 }
 return ($modifiers+$key) -join '+'
}
function Get-ShortcutHotkey($Link){
 # WScript can return Alt+Ctrl in the opposite order. Preserve custom keys
 # outside the editor's supported range when upgrading an existing link.
 $text=[string]$Link.Hotkey
 try{ConvertTo-ShortcutHotkey $text}catch{$text}
}
function Save-SetupShortcut($Link,[string]$Hotkey){
 if($Hotkey -and $Hotkey -ne $Link.Hotkey){$Link.Hotkey=$Hotkey}
 $Link.Save()
 if(!$Hotkey -and $Link.Hotkey){
  # WScript.Hotkey = '' can store VK_XBUTTON1. Set a real zero via the shell.
  $path=$Link.FullName
  $folder=(New-Object -ComObject Shell.Application).NameSpace([IO.Path]::GetDirectoryName($path))
  $item=$folder.ParseName([IO.Path]::GetFileName($path)).GetLink
  $item.Hotkey=0
  $item.Save($path)
 }
}
function Initialize-ShortcutEditor($Window,[switch]$Mpv){
 $field=$Window.FindName('ShortcutHotkey')
 $default=ConvertTo-ShortcutHotkey Default -Mpv:$Mpv
 $Window.FindName('ResetHotkey').Add_Click({$field.Text=$default}.GetNewClosure())
 $Window.FindName('ClearHotkey').Add_Click({$field.Clear()}.GetNewClosure())
 $field.Text=$default
}

# Only fixed playback, extension and renderer keys are eligible. Never persist a
# full player profile, a file path, an exclusion list or a history database.
function Get-EnvironmentBackup([string]$Data){
 Join-Path $Data 'pottrace-environment.json'
}
function Read-EnvironmentFile([string]$Path){
 Assert-NoRedirect $Path
 if([IO.File]::Exists($Path)){
  if((Get-Item -LiteralPath $Path).Length -gt 16777216){throw 'Unexpected configuration size'}
  return [Convert]::ToBase64String([IO.File]::ReadAllBytes($Path))
 }
}
function Set-EnvironmentFile($Path,$Before,$After){
 if($Before -ceq $After -and ($null -eq $Before) -eq ($null -eq $After)){return}
 if((Read-EnvironmentFile $Path) -cne $Before){throw 'Configuration changed during setup'}
 if($null -eq $After){[IO.File]::Delete($Path);return}
 $tmp=$Path+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
 try{
  [IO.File]::WriteAllBytes($tmp,[Convert]::FromBase64String($After))
  if($null -eq $Before){[IO.File]::Move($tmp,$Path)}
  else{
   $original=$tmp+'.old'
   [IO.File]::Replace($tmp,$Path,$original)
   [IO.File]::Delete($original)
  }
 }finally{if([IO.File]::Exists($tmp)){[IO.File]::Delete($tmp)}}
}
function ConvertTo-EnvironmentJson($Object){
 $json=ConvertTo-Json -InputObject $Object -Compress -Depth 32
 [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
}
function Read-EnvironmentJson($Raw){
 if($null -eq $Raw){return [pscustomobject]@{}}
 $text=[Text.UTF8Encoding]::new($false,$true).GetString([Convert]::FromBase64String($Raw)).TrimStart([char]0xfeff)
 if(!$text.TrimStart().StartsWith('{')){throw 'Invalid settings object'}
 return ($text | ConvertFrom-Json)
}
function Get-EnvironmentSection([string]$Text,[string]$Section){
 if(!$Section){
  $first=[regex]::Match($Text,'(?m)^[ \t]*\[')
  $length=if($first.Success){$first.Index}else{$Text.Length}
  return @{Offset=0;Text=$Text.Substring(0,$length)}
 }
 $pattern='(?im)^[ \t]*\['+[regex]::Escape($Section)+'\][ \t]*(?:\r?\n|$)(?<body>[\s\S]*?)(?=^[ \t]*\[|\z)'
 $found=[regex]::Matches($Text,$pattern)
 if($found.Count -gt 1){throw "Ambiguous section [$Section]"}
 if($found.Count){$body=$found[0].Groups['body'];return @{Offset=$body.Index;Text=$body.Value;Header=$found[0].Index}}
}
function Set-EnvironmentLine([string]$Text,[string]$Section,[string]$Key,$Value,$LineIndex=$null){
 $nl=if($Text.Contains("`r`n") -or !$Text){"`r`n"}else{"`n"}
 $part=Get-EnvironmentSection $Text $Section
 if(!$part){
  if($null -eq $Value){return $Text}
  # Keep the collector's terminal Override block last.
  return "[$Section]"+$nl+$Key+'='+$Value+$nl+$Text
 }
 $pattern='(?im)^[ \t]*'+[regex]::Escape($Key)+'[ \t]*=[ \t]*(?<value>[^\r\n]*?)(?<end>' + $(if($Section){'[ \t]*'}else{'[ \t]*(?:#[^\r\n]*)?'}) + ')(?:\r?\n|$)'
 $found=[regex]::Matches($part.Text,$pattern)
 if($found.Count -gt 1){throw "Duplicate option $Key"}
 if($found.Count){
  $line=$found[0]
  if($null -eq $Value){return $Text.Remove($part.Offset+$line.Index,$line.Length)}
  $v=$line.Groups['value']
  return $Text.Remove($part.Offset+$v.Index,$v.Length).Insert($part.Offset+$v.Index,[string]$Value)
 }
 if($null -eq $Value){return $Text}
 $index=$part.Offset+$part.Text.Length
 # Do not add a permanent line break to an unterminated global profile.
 if(!$Section -and $index -and $Text[$index-1] -ne [char]10){$index=0}
 if($null -ne $LineIndex){
  $lines=[regex]::Matches($part.Text,'(?m)^')
  if($LineIndex -ge 0 -and $LineIndex -lt $lines.Count){$index=$part.Offset+$lines[[int]$LineIndex].Index}
 }
 $separator=if($index -and $Text[$index-1] -ne [char]10){$nl}else{''}
 return $Text.Insert($index,$separator+$Key+'='+$Value+$nl)
}
function Get-EnvironmentEntries([string]$Text,[string]$Section,[bool]$Registry){
 $values=@{}
 if($Registry){
  $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Software\DAUM\PotPlayerMini64\$Section")
  if($key){
   try{
    foreach($name in $key.GetValueNames()){
     if($name -notmatch '^(PlaybackStatistics|VideoRen2|\d+(?:DN)?)$'){continue}
     $kind=if($name -match 'DN$|^VideoRen2$'){'DWord'}else{'String'}
     if($key.GetValueKind($name).ToString() -ne $kind){throw "Unexpected registry value $Section/$name"}
     $values[$name]=[string]$key.GetValue($name)
    }
   }finally{$key.Dispose()}
  }
 }else{
  $part=Get-EnvironmentSection $Text $Section
  foreach($line in ($part.Text -split '\r?\n')){
   if($line -notmatch '^\s*([\w-]+)\s*=\s*(.*)$'){continue}
   $name=$Matches[1];$value=$Matches[2].Trim()
   if(!$Section){$value=($value -split '#',2)[0].Trim()}
   if($values.ContainsKey($name)){$values[$name]=$null}else{$values[$name]=$value}
  }
 }
 return $values
}
function Set-EnvironmentRegistry($Section,$Name,$Value){
 $key=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey("Software\DAUM\PotPlayerMini64\$Section")
 try{
  if($null -eq $Value){$key.DeleteValue($Name,$false)}
  elseif($Name -match 'DN$|^VideoRen2$'){$key.SetValue($Name,[int]$Value,[Microsoft.Win32.RegistryValueKind]::DWord)}
  else{$key.SetValue($Name,[string]$Value,[Microsoft.Win32.RegistryValueKind]::String)}
 }finally{$key.Dispose()}
}
function Remove-EmptyEnvironmentSections($Absent){
 # Never remove a pre-existing key, another extension or a populated subkey.
 $profile=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\DAUM\PotPlayerMini64',$true)
 if(!$profile){return}
 try{
  foreach($section in 'ExtensionInfoList','ExtensionSection','Settings'){
   if($Absent -notcontains $section){continue}
   $key=$profile.OpenSubKey($section)
   if(!$key){continue}
   try{$empty=!$key.ValueCount -and !$key.SubKeyCount}finally{$key.Dispose()}
   if($empty){$profile.DeleteSubKey($section,$false)}
  }
 }finally{$profile.Dispose()}
}
function Update-MpvScriptLoading([string]$Text,$Archive,[bool]$Restore){
 # Only handle an explicit opt-out in the global section, leaving comments
 # and named profiles alone. No entry means mpv already loads scripts.
 $part=Get-EnvironmentSection $Text ''
 $option='(?i)(?:no-load-scripts|load-scripts[ \t]*=[ \t]*(?:no|"no"|''no''|yes))'
 $matchesForKey=[regex]::Matches($part.Text,'(?im)^[ \t]*(?<option>'+$option+')[ \t]*(?:#[^\r\n]*)?\r?$')
 if($matchesForKey.Count -gt 1){throw 'Duplicate load-scripts'}
 if(!$matchesForKey.Count){return $Text}
 $item=$matchesForKey[0].Groups['option']
 if($Restore){
  if(!$Archive.ScriptOption -or $item.Value -cne 'load-scripts=yes'){return $Text}
  if($Archive.ScriptOption -isnot [string] -or $Archive.ScriptOption -notmatch ('^'+$option+'\z')){throw 'Invalid script option backup'}
  $replacement=$Archive.ScriptOption
 }else{
  if($item.Value -match 'yes$'){return $Text}
  if(!$Archive.ScriptOption){$Archive|Add-Member NoteProperty ScriptOption $item.Value}
  $replacement='load-scripts=yes'
 }
 $Text.Remove($item.Index,$item.Length).Insert($item.Index,$replacement)
}
function Invoke-SetupEnvironment {
 [CmdletBinding()]
 param([string]$Player,[string]$Data,[ValidateSet('mpv','INI','Registry')][string]$Backend,
       [bool]$Studio=$false,[bool]$Legacy=$false,[switch]$Restore)
 $ErrorActionPreference='Stop'
 $mpv=$Backend -eq 'mpv'
 $registry=$Backend -eq 'Registry'
 $journal=Get-EnvironmentBackup $Data
 $oldJournal=Read-EnvironmentFile $journal
 if($Restore -and !$oldJournal){return}
 if($registry -and ([IO.File]::Exists("$Player\PotPlayerMini64.ini") -or !(Test-RegisteredPlayer "$Player\PotPlayerMini64.exe"))){
  throw (Get-SetupText '播放器登记或配置来源已变化。')
 }
 $owner=if($mpv){'mpv'}else{Get-SetupToken ([IO.Path]::GetFullPath($Player).TrimEnd('\').ToUpperInvariant()+'|'+$Backend)}
 $utf8=[Text.UTF8Encoding]::new($false,$true)
 $profile=if($mpv){"$Player\portable_config\mpv.conf"}else{"$Player\PotPlayerMini64.ini"}
 $text=''
 if(!$registry){
  $raw=Read-EnvironmentFile $profile
  if($mpv){
   if($null -ne $raw){$text=$utf8.GetString([Convert]::FromBase64String($raw))}
   $bom=$text.StartsWith([string][char]0xfeff,[StringComparison]::Ordinal)
   $text=$text.TrimStart([char]0xfeff)
  }else{
   $bytes=[Convert]::FromBase64String($raw)
   if($bytes.Length -lt 2 -or $bytes[0] -ne 255 -or $bytes[1] -ne 254){throw 'Expected UTF-16LE player INI'}
   $text=[Text.UnicodeEncoding]::new($false,$true,$true).GetString($bytes,2,$bytes.Length-2)
  }
 }
 $sections=if($mpv){'Global'}else{'ExtensionInfoList','ExtensionSection','Settings'}
 $current=@{}
 foreach($section in $sections){
  $name=if($mpv){''}else{$section}
  $current[$section]=Get-EnvironmentEntries $text $name $registry
 }
 $archive=[pscustomobject]@{Schema=1;ConfigPresent=($null -ne $raw);Owner=$owner;Studio=$Studio;Legacy=$Legacy;Index=0;Absent=@();Before=[pscustomobject]@{}}
 if($oldJournal){
  $archive=Read-EnvironmentJson $oldJournal
  if($archive.Schema -ne 1 -or $archive.Owner -cne $owner -or $archive.Index -notmatch '^\d{1,4}$' -or $archive.Studio -isnot [bool] -or !$archive.Before){throw 'Invalid or unrelated environment backup'}
  if($archive.Legacy -isnot [bool]){throw 'Invalid renderer backup'}
  if($Restore){
   $Studio=$archive.Studio
   $Legacy=$archive.Legacy
  }elseif($Studio){
   if($archive.Studio -and $archive.Legacy -ne $Legacy){throw 'Restore the previous renderer before changing player builds'}
   $archive.Studio=$true
   $archive.Legacy=$Legacy
  }
 }elseif(!$mpv){
  foreach($section in $sections){
   if($registry){
    $key=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Software\DAUM\PotPlayerMini64\$section")
    if($key){$key.Dispose()}else{$archive.Absent+=@($section)}
   }elseif(!(Get-EnvironmentSection $text $section)){$archive.Absent+=@($section)}
  }
  $list=$current.ExtensionInfoList
  $indexes=@($list.Keys|Where-Object {$_ -match '^\d+$' -and $list[$_] -eq 'PlaybackStatistics - PotTrace.as'})
  if($indexes.Count -gt 1){throw 'Duplicate PotTrace extension entries'}
  if($indexes.Count){$archive.Index=[int]$indexes[0]}
  else{
   while($list[[string]$archive.Index]){$archive.Index++;if($archive.Index -gt 9998){throw 'Extension list full'}}
   if($list.ContainsKey("$($archive.Index)DN")){throw 'Unowned extension entry'}
  }
 }
 $settingsPath=Join-Path $Data 'settings.json'
 $policyPath=Join-Path $Data 'capture-policy.json'
 $prefsRaw=Read-EnvironmentFile $settingsPath
 $policyRaw=Read-EnvironmentFile $policyPath
 $prefs=Read-EnvironmentJson $prefsRaw
 $policy=Read-EnvironmentJson $policyRaw
 if($null -ne $policyRaw -and ($policy.Enabled -isnot [bool] -or $policy.RecordingPaused -isnot [bool] -or
  $policy.Revision -notmatch '^[1-9]\d*$' -or @($policy.PSObject.Properties).Count -ne 3)){throw 'Invalid capture policy'}
 $desired=[ordered]@{}
 if($mpv){
  $text=Update-MpvScriptLoading $text $archive $Restore
  if($Studio){
   foreach($key in $mpvRendererOptions.Keys){$desired["Global/$key"]=$mpvRendererOptions[$key]}
  }
 }else{
  $index=[string]$archive.Index
  # The numbered DN value belongs to its extension. Never change the
  # enabled state of an unrelated script if the player reordered entries.
  if(!$Restore -or $current.ExtensionInfoList[$index] -eq 'PlaybackStatistics - PotTrace.as'){
   $desired["ExtensionInfoList/$index"]='PlaybackStatistics - PotTrace.as'
   $desired["ExtensionInfoList/"+$index+'DN']='1'
  }
  $desired['ExtensionSection/PlaybackStatistics']='PlaybackStatistics - PotTrace.as'
  if($Studio){$desired['Settings/VideoRen2']=if($Legacy){$null}else{'15'}}
 }
 $regChanges=@()
 foreach($entry in $desired.Keys){
  $section,$key=$entry.Split('/')
  $original=$current[$section][$key]
  if($current[$section].ContainsKey($key) -and $null -eq $original){throw "Duplicate setting $key"}
  $next=$desired[$entry]
  if($original -match '[\r\n\x00]'){throw 'Invalid setting'}
  if(!$archive.Before.PSObject.Properties[$entry]){
   if($Restore){throw 'Incomplete backup'}
   $archive.Before|Add-Member NoteProperty $entry $original
   if($Legacy -and $entry -eq 'Settings/VideoRen2' -and $null -ne $original){
    $lines=(Get-EnvironmentSection $text $section).Text -split '\r?\n'
    for($i=0;$i -lt $lines.Count;$i++){
     if($lines[$i] -match '^\s*VideoRen2\s*='){$archive|Add-Member NoteProperty RendererLine $i;break}
    }
   }
  }
  $prior=$archive.Before.$entry
  if($null -ne $prior -and ($prior -isnot [string] -or $prior -match '[\r\n\x00]' -or (!$mpv -and $key -match 'DN$|^VideoRen2$' -and $prior -notmatch '^\d+$'))){throw 'Invalid setting backup'}
  if($Restore){
   # Preserve user changes made after setup.
   if($original -cne $next){continue}
   $next=$prior
  }elseif($entry -like 'ExtensionInfoList/*' -and $original -cne $next -and $original -cne $prior){throw 'Extension list changed'}
  if($original -ceq $next){continue}
  if($registry){$regChanges+=@(@{Section=$section;Key=$key;Old=$original;New=$next})}
  else{
   $name=if($mpv){''}else{$section}
   $line=if($Restore -and $Legacy -and $entry -eq 'Settings/VideoRen2'){$archive.RendererLine}
   $text=Set-EnvironmentLine $text $name $key $next $line
  }
 }
 if($Restore -and !$mpv -and !$registry){
  foreach($section in $sections){
   if($archive.Absent -notcontains $section){continue}
   $part=Get-EnvironmentSection $text $section
   if($part -and !$part.Text){$text=$text.Remove($part.Header,$part.Offset-$part.Header)}
  }
 }
 if(!$oldJournal){
  $archive|Add-Member NoteProperty PreferencesPresent ($null -ne $prefsRaw)
  $archive|Add-Member NoteProperty PolicyPresent ($null -ne $policyRaw)
  $archive|Add-Member NoteProperty Policy $policy
  $archive|Add-Member NoteProperty Preferences ($prefs|Select-Object -Property @('Mode','Enabled','RecordingPaused') -ErrorAction Stop)
  $archive|Add-Member NoteProperty ExistingKeys @($prefs.PSObject.Properties.Name|Where-Object {$_ -in 'Mode','Enabled','RecordingPaused'})
 }
 $fields=@{Mode=1;Enabled=$true;RecordingPaused=$false}
 foreach($key in $fields.Keys){
  if($Restore){
   if($prefs.$key -ne $fields[$key]){continue}
   if($archive.ExistingKeys -notcontains $key){$prefs.PSObject.Properties.Remove($key);continue}
   $value=$archive.Preferences.$key
  }else{$value=$fields[$key]}
  $prefs | Add-Member NoteProperty $key $value -Force
 }
 $writes=@()
 if(!$registry){
  if($mpv){
   if($bom){$text=([char]0xfeff).ToString()+$text}
   $content=if(!$Restore -or $text -or ($archive.ConfigPresent -and $null -ne $raw)){[Convert]::ToBase64String($utf8.GetBytes($text))}
  }else{$content=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetPreamble()+[Text.Encoding]::Unicode.GetBytes($text))}
  $writes+=@(@{Path=$profile;Old=$raw;New=$content})
 }
 $prefNew=if(!$Restore -or ($archive.PreferencesPresent -and $null -ne $prefsRaw) -or @($prefs.PSObject.Properties).Count){ConvertTo-EnvironmentJson $prefs}
 $writes+=@(@{Path=$settingsPath;Old=$prefsRaw;New=$prefNew})
 $policyNew=$policyRaw
 if(!$Restore -or ($policy.Enabled -and !$policy.RecordingPaused)){
  $policyNew=if(!$Restore -or $archive.PolicyPresent){
   $newPolicy=[ordered]@{Enabled=$true;RecordingPaused=$false;Revision=([long]$policy.Revision+1)}
   if($Restore){
    if($archive.Policy.Enabled -isnot [bool] -or $archive.Policy.RecordingPaused -isnot [bool]){throw 'Invalid policy backup'}
    $newPolicy.Enabled=$archive.Policy.Enabled
    $newPolicy.RecordingPaused=$archive.Policy.RecordingPaused
   }
   ConvertTo-EnvironmentJson $newPolicy
  }
 }
 $writes+=@(@{Path=$policyPath;Old=$policyRaw;New=$policyNew})
 $entry=@{Path=$journal;Old=$oldJournal;New=$(if(!$Restore){ConvertTo-EnvironmentJson $archive})}
 $done=[Collections.Generic.Stack[object]]::new()
 try{
  if(!$Restore){Set-EnvironmentFile $journal $oldJournal $entry.New;$done.Push($entry)}
  foreach($change in $regChanges){
   $latest=Get-EnvironmentEntries '' $change.Section $true
   if($latest[$change.Key] -cne $change.Old){throw 'Registry changed during setup'}
   Set-EnvironmentRegistry $change.Section $change.Key $change.New
   $done.Push($change)
  }
  foreach($item in $writes){
   Set-EnvironmentFile $item.Path $item.Old $item.New
   $done.Push($item)
  }
  if($Restore){
   if($registry){Remove-EmptyEnvironmentSections $archive.Absent}
   Set-EnvironmentFile $journal $oldJournal $null
  }
 }catch{
  $failure=$_
  while($done.Count){
   $op=$done.Pop()
   if($op.Path){Set-EnvironmentFile $op.Path $op.New $op.Old}
   else{Set-EnvironmentRegistry $op.Section $op.Key $op.Old}
  }
  if($registry -and !$oldJournal){Remove-EmptyEnvironmentSections $archive.Absent}
  throw $failure
 }
}
