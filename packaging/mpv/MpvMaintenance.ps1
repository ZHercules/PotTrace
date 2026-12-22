# Maintain only explicitly registered portable players. No writes to the original player.
function Get-MpvOwner([string]$Player,[switch]$RequireClosed){
    $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
    if($Player -notmatch '^[a-z]:\\[^:]+' -or $Player.Substring(2).Contains(':')){throw 'Local player directory required'}
    foreach($file in 'mpv.exe','app\mpv.id','app\mpv-managed.json','Data','portable_config\scripts\PotTrace.dll','portable_config\mpv.conf','ReShade.ini','PotTraceFace.addon64','.pottrace-previous'){
        Assert-NoRedirect "$Player\$file"
    }
    $marker=Get-Content -LiteralPath "$Player\app\mpv-managed.json" -Encoding UTF8 -Raw|ConvertFrom-Json
    $id=[IO.File]::ReadAllText("$Player\app\mpv.id")
    if($id -cnotmatch '^[a-f0-9]{32}\z' -or $marker.Id -cne $id -or
       ![IO.Directory]::Exists("$Player\Data") -or !(Test-MpvPlayer "$Player\mpv.exe") -or
       (Get-MpvFileHash "$Player\mpv.exe") -ne $marker.PlayerHash -or
       ($marker.Record -and (Get-MpvFileHash "$Player\app\installation.json") -ne $marker.Record)){
        throw (Get-MpvText '无法核实便携副本归属。' 'Portable copy ownership check failed.')
    }
    $state=Read-MpvState $Player
    if($RequireClosed){
        $busy=Get-Process -Name mpv,PotTrace,PotTrace.BeautyPreview,PotTrace.FaceHost -ErrorAction SilentlyContinue |
            Where-Object {
                $processPath=$_.Path
                $processPath -and $processPath.StartsWith($Player+'\',[StringComparison]::OrdinalIgnoreCase)
            }
        if($busy){throw (Get-MpvText '请先退出此副本、托盘和面板。' 'Close this player, tray and panel first.')}
    }
    [pscustomobject]@{Id=$id;State=$state;Marker=$marker;Record=(Get-MpvFileHash "$Player\app\installation.json")}
}
function Get-MpvCleanupOwner([string]$Player,$Owner){
    $path="$Player\Data\pottrace-owner.json"
    try{
        Assert-NoRedirect $path
        $receipt=[IO.File]::ReadAllText($path)|ConvertFrom-Json -ErrorAction Stop
        if($receipt.Owner -is [string] -and $receipt.Owner -ceq $Owner.Id -and
           !$receipt.PSObject.Properties['ReconnectId'] -and $receipt.PlayerHash -is [string] -and
           $receipt.PlayerHash -ceq $Owner.Marker.PlayerHash){return $Owner.Id}
    }catch{return}
}
function Get-RetainedMpv([string]$Player){
    if($Player -notmatch '^[a-z]:\\[^:]+' -or $Player.Substring(2).Contains(':')){throw 'Local player required'}
    foreach($item in 'app','portable_config\scripts\PotTrace.dll','PotTraceFace.addon64','ReShade.ini'){
        Assert-NoRedirect "$Player\$item"
        if(Test-Path -LiteralPath "$Player\$item"){throw '[Record] Target already in use'}
    }
    $path="$Player\Data\pottrace-owner.json"
    Assert-NoRedirect $path
    Assert-NoRedirect "$Player\mpv.exe"
    $receipt=[IO.File]::ReadAllText($path)|ConvertFrom-Json
    $id=$receipt.Owner
    if($receipt.PSObject.Properties['ReconnectId']){
        if($receipt.PSObject.Properties['Owner']){throw '[Record] Ambiguous receipt'}
        $id=$receipt.ReconnectId
    }
    if($receipt -isnot [pscustomobject] -or $id -isnot [string] -or
       $id -cnotmatch '^[a-f0-9]{32}\z' -or !(Test-MpvPlayer "$Player\mpv.exe") -or
       $receipt.PlayerHash -isnot [string] -or $receipt.PlayerHash -ne (Get-MpvFileHash "$Player\mpv.exe")){throw '[Record] Retained player identity mismatch'}
    if(Get-Process mpv -ErrorAction SilentlyContinue|Where-Object {$_.Path -eq "$Player\mpv.exe"}){throw '[Closed] Close this copy first'}
    # Original receipts did not register a version. An explicit invalid version
    # is never treated as a legacy receipt.
    $state=$null
    if($receipt.PSObject.Properties['Version']){
        if($receipt.Version -isnot [string] -or (Get-InstallVersionPlan $receipt.Version $null).Action -eq 'Invalid'){throw '[Record] Invalid retained version'}
        $state=[pscustomobject]@{Version=$receipt.Version}
    }
    [pscustomobject]@{Id=$id;State=$state;Marker=$receipt;Record=(Get-MpvFileHash $path)}
}
function Get-MpvLink([string]$Folder){
    if(!$Folder){$Folder=[Environment]::GetFolderPath('Programs')}
    if(!$Folder){throw 'Start menu unavailable'}
    $path=Join-Path $Folder 'PotTrace mpv.lnk'
    Assert-NoRedirect $path
    $path
}
function Test-MpvShortcutOwner($Link,[string]$Player,$Owner){
    $Link.TargetPath -eq "$Player\app\PotTrace.exe" -and $Link.Description -ceq "PotTrace mpv $($Owner.Id)"
}
function Set-MpvShortcut([string]$Player,[bool]$Enable,[string]$Folder){
    $owner=Get-MpvOwner $Player
    $path=Get-MpvLink $Folder
    if(!$Enable -and ![IO.File]::Exists($path)){return}
    $shell=New-Object -ComObject WScript.Shell
    $link=$shell.CreateShortcut($path)
    $program="$Player\app\PotTrace.exe"
    if([IO.File]::Exists($path) -and !(Test-MpvShortcutOwner $link $Player $owner)){
        if($Enable){throw (Get-MpvText '快捷方式已由其他副本占用。' 'Another copy owns the shortcut.')}
        return
    }
    if(!$Enable){[IO.File]::Delete($path);return}
    $link.TargetPath=$program
    $link.Arguments=''
    $link.WorkingDirectory="$Player\app"
    $link.Description="PotTrace mpv $($owner.Id)"
    Save-SetupShortcut $link
}
function Clear-MpvLegacyHotkey([string]$Player,[string]$Folder){
    $path=Get-MpvLink $Folder
    if(![IO.File]::Exists($path)){return}
    $link=(New-Object -ComObject WScript.Shell).CreateShortcut($path)
    if($link.Hotkey -and (Test-MpvShortcutOwner $link $Player (Get-MpvOwner $Player))){
        Save-SetupShortcut $link
    }
}
function Get-MpvTree([string]$Root){
    # No following junctions, including in a legacy snapshot or uninstall target.
    $pending=New-Object 'Collections.Generic.Stack[string]'
    $pending.Push($Root)
    while($pending.Count){
        $dir=$pending.Pop()
        Assert-NoRedirect $dir
        foreach($entry in [IO.Directory]::EnumerateFileSystemEntries($dir)){
            $a=[IO.File]::GetAttributes($entry)
            if($a -band [IO.FileAttributes]::ReparsePoint){throw 'Redirected files are not supported'}
            if($a -band [IO.FileAttributes]::Directory){$pending.Push($entry)}else{$entry}
        }
    }
}
function Get-MpvSnapshotDigest([string]$Root){
    $lines=foreach($path in @(Get-MpvTree $Root | Sort-Object)){
        $key=$path.Substring($Root.Length+1)
        if($key -eq 'snapshot.json'){continue}
        "$key="+(Get-FileHash -LiteralPath $path).Hash
    }
    Get-SetupToken ($lines -join '|')
}
function Test-MpvLegacySnapshot([string]$Dir,$Owner){
    try{
        $digest=Get-MpvSnapshotDigest $Dir
        $record=[IO.File]::ReadAllText("$Dir\snapshot.json")|ConvertFrom-Json
        $marker=[IO.File]::ReadAllText("$Dir\app\mpv-managed.json")|ConvertFrom-Json
        if($Owner.Id -cne $record.Id -or $digest -cne $record.Digest -or
           $Owner.Id -cne [IO.File]::ReadAllText("$Dir\app\mpv.id") -or $Owner.Id -cne $marker.Id -or
           $Owner.Marker.PlayerHash -cne $marker.PlayerHash -or !$marker.Files -or
           (Get-MpvFileHash "$Dir\app\installation.json") -cne $marker.Record){return $false}
        $null=Read-MpvState $Dir
        foreach($path in Get-MpvTree $Dir){
            $key=$path.Substring($Dir.Length+1).Replace('\','/')
            if($key -in 'snapshot.json','app/mpv.id','app/mpv-managed.json','app/mpv-repair.json',
                'portable_config/mpv.conf','ReShade.ini' -or $key -match '^app/backup-[a-f0-9]{32}/'){continue}
            if($key -notin $marker.Files -or ($key -notlike 'app/*' -and
               $key -notin 'portable_config/scripts/PotTrace.dll','PotTraceFace.addon64')){return $false}
        }
        return $true
    }catch{return $false}
}
function Assert-MpvAppFiles([string]$Root,$Owner){
    foreach($file in Get-MpvTree "$Root\app"){
        $key=$file.Substring($Root.Length+1).Replace('\','/')
        if($key -in 'app/mpv.id','app/mpv-managed.json','app/mpv-repair.json' -or
           $key -match '^app/backup-[a-f0-9]{32}/'){continue}
        if($Owner.Marker.Files){
            if($key -in $Owner.Marker.Files){continue}
        }elseif($key -match '^app/(?:models/[^/]+|(?:[\w-]+/)?[\w.-]+\.(?:exe|dll|json|md|dat))$'){continue}
        throw (Get-MpvText "app 目录含额外文件，请先移出 $key" "Move the extra file out of app first, $key")
    }
    if([IO.File]::Exists("$Root\ReShade.ini") -and
      ($Owner.State.Product -ne 'Studio' -or !([IO.File]::ReadAllLines("$Root\ReShade.ini") -ccontains 'Owner=PotTraceStudio'))){
        throw 'ReShade.ini ownership conflict'
    }
    if($Owner.State.Product -ne 'Studio' -and [IO.File]::Exists("$Root\PotTraceFace.addon64")){throw 'Graphics add-on conflict'}
}
function Move-MpvItem([string]$From,[string]$To){
    Assert-NoRedirect $From
    Assert-NoRedirect $To
    if(!(Test-Path -LiteralPath $From)){return}
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($To))
    if([IO.Directory]::Exists($From)){[IO.Directory]::Move($From,$To)}else{[IO.File]::Move($From,$To)}
    $moves.Push(@{From=$From;To=$To})
}
function Save-MpvPersonalFiles([string]$Root,[string]$Destination,[switch]$KeepRenderer){
    # A repair backup can contain the user's original profile or other files.
    # Never put a previous release's journal back into the active application.
    if([IO.Directory]::Exists("$Root\app")){
        foreach($entry in [IO.Directory]::GetFileSystemEntries("$Root\app")){
            $name=[IO.Path]::GetFileName($entry)
            if($name -match '^(backup-[a-f0-9]{32}|mpv-repair\.json)$'){Move-MpvItem $entry "$Destination\app\$name"}
        }
    }
    Move-MpvItem "$Root\portable_config\mpv.conf" "$Destination\portable_config\mpv.conf"
    if($KeepRenderer){Move-MpvItem "$Root\ReShade.ini" "$Destination\ReShade.ini"}
}
function Save-MpvReceipt([string]$Player,$Owner,[string]$Work){
    $path="$Player\Data\pottrace-owner.json"
    Assert-NoRedirect $path
    if(Test-Path -LiteralPath $path){
        # Preserve unverified receipts untouched. A reconnect receipt never
        # acquires Owner, including when it is saved by a newer installer.
        try{$record=[IO.File]::ReadAllText($path)|ConvertFrom-Json -ErrorAction Stop}catch{return}
        if(($record.PSObject.Properties['Owner'] -and $record.PSObject.Properties['ReconnectId']) -or
           ($Owner.Id -cne $record.Owner -and $Owner.Id -cne $record.ReconnectId) -or
           $Owner.Marker.PlayerHash -cne $record.PlayerHash){return}
        $record | Add-Member NoteProperty Version $Owner.State.Version -Force
        Move-MpvItem $path "$Work\original-receipt.json"
    }else{
        $record=@{ReconnectId=$Owner.Id;PlayerHash=$Owner.Marker.PlayerHash;Version=$Owner.State.Version}
    }
    [IO.File]::WriteAllText("$Work\retained.json",($record|ConvertTo-Json -Depth 10))
    Move-MpvItem "$Work\retained.json" $path
}
function Invoke-MpvMaintenance {
    [CmdletBinding()]
    param([string]$Player,[Parameter(Mandatory)][ValidateSet('Apply','Reconnect','Uninstall')]$Action,[string[]]$Components,
          [string]$AssetDirectory,[switch]$DownloadModels,[switch]$AcceptMetrics,
          [switch]$ConfigureEnvironment,[switch]$DeleteData,$CleanupApproval)
    $ErrorActionPreference='Stop'
    $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
    Assert-SetupIdle $Player mpv
    $reconnect=$Action -eq 'Reconnect'
    $owner=if($reconnect){Get-RetainedMpv $Player}else{Get-MpvOwner $Player -RequireClosed}
    if($reconnect){$Action='Apply'}
    $chosen=@()
    if($Action -eq 'Apply'){
        if($DeleteData){throw '[Data] Uninstall required for cleanup'}
        $bundle=Read-MpvBundle
        $chosen=@(Get-MpvMaintenanceSelection $bundle $owner.State $Components)
        Assert-HistoryCompatibility "$Player\Data" "$PSScriptRoot\payload\app"
    }elseif($DeleteData){
        $approval=Assert-SetupCleanup "$Player\Data" (Get-MpvCleanupOwner $Player $owner) -Registration $owner.Record -Approval $CleanupApproval -PassThru
    }
    $lock="$Player\.pottrace-maintenance.lock"
    Assert-NoRedirect $lock
    $guard=[IO.FileStream]::new($lock,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,
        [IO.FileShare]::None,4096,[IO.FileOptions]::DeleteOnClose)
    $token=[guid]::NewGuid().ToString('N')
    $work="$Player\.pottrace-stage-$token"
    $kept="$Player\.pottrace-kept-$token"
    $previous="$Player\.pottrace-previous"
    $moves=New-Object 'Collections.Generic.Stack[object]'
    $cleanup=$false
    $committed=$false
    $savedLink=$null
    $setupChange=$null
    try{
        if((Test-Path -LiteralPath $work) -or (Test-Path -LiteralPath $kept)){throw 'Staging path occupied'}
        [void][IO.Directory]::CreateDirectory($work)
        $cleanup=$true
        if(!$reconnect){Assert-MpvAppFiles $Player $owner}
        $conf='portable_config\mpv.conf'
        $before=Get-MpvFileHash "$Player\$conf"
        $units=@('app','portable_config\scripts\PotTrace.dll','PotTraceFace.addon64','ReShade.ini')
        $stage="$work\candidate"
        if($Action -eq 'Apply'){
            if('Face' -in $chosen -and !$AcceptMetrics){throw 'Confirm MediaPipe metrics before installing AI components.'}
            if('Beauty' -in $chosen){
                foreach($name in 'dxgi.dll','d3d11.dll','ReShade64.dll'){
                    if(Test-Path -LiteralPath "$Player\$name"){throw "Graphics conflict: $name"}
                }
            }
            [void][IO.Directory]::CreateDirectory("$work\source")
            [IO.File]::Copy("$Player\mpv.exe","$work\source\mpv.exe")
            & "$PSScriptRoot\Install.ps1" -MpvDirectory "$work\source" -Destination $stage -Components $chosen -AssetDirectory $AssetDirectory -DownloadModels:$DownloadModels -AcceptMetrics:$AcceptMetrics | Out-Null
            if($bundle.Manifest.HistoryProbe){Assert-SetupHistory "$stage\app" "$Player\Data"}
            if($owner.State.Product -eq 'Studio' -and 'Beauty' -in $chosen -and [IO.File]::Exists("$Player\ReShade.ini")){
                [IO.File]::Copy("$Player\ReShade.ini","$stage\ReShade.ini",$true)
            }
            [IO.File]::WriteAllText("$stage\app\mpv.id",$owner.Id)
            $marker=Get-Content -LiteralPath "$stage\app\mpv-managed.json" -Raw -Encoding UTF8|ConvertFrom-Json
            $marker.Id=$owner.Id
            # Apply settings as the last transactional operation. The active
            # profile must still contain the originals when the backup is taken.
            [IO.File]::WriteAllText("$stage\app\mpv-managed.json",($marker|ConvertTo-Json))
        }
        $current=if($reconnect){Get-RetainedMpv $Player}else{Get-MpvOwner $Player -RequireClosed}
        if($current.Id -cne $owner.Id -or $current.Record -cne $owner.Record -or
           $current.Marker.PlayerHash -cne $owner.Marker.PlayerHash -or (Get-MpvFileHash "$Player\$conf") -ne $before){throw 'Target changed'}
        if(!$reconnect){Assert-MpvAppFiles $Player $current}
        $setupChange=Start-SetupChange $Player mpv $Action $token
        Set-SetupStep $setupChange Switch
        if($Action -eq 'Uninstall'){
            if(!$DeleteData){Save-MpvReceipt $Player $current $work}
            $linkPath=Get-MpvLink
            if([IO.File]::Exists($linkPath)){
                $link=(New-Object -ComObject WScript.Shell).CreateShortcut($linkPath)
                if($link.TargetPath -eq "$Player\app\PotTrace.exe" -and $link.Description -ceq "PotTrace mpv $($owner.Id)"){
                    $savedLink=[IO.File]::ReadAllBytes($linkPath)
                    Set-MpvShortcut $Player $false
                }
            }
        }
        if(Test-Path -LiteralPath $previous){
            Move-MpvItem $previous "$work\prior"
            if(Test-MpvLegacySnapshot "$work\prior" $owner){
                Save-MpvPersonalFiles "$work\prior" "$kept\prior" -KeepRenderer
            }else{
                Move-MpvItem "$work\prior" "$kept\prior"
            }
        }
        $saved="$work\saved"
        foreach($key in $units){Move-MpvItem "$Player\$key" "$saved\$key"}
        if(!$reconnect){Save-MpvPersonalFiles $saved $kept -KeepRenderer:($Action -eq 'Uninstall' -or 'Beauty' -notin $chosen)}
        if($Action -ne 'Uninstall'){
            foreach($key in $units){Move-MpvItem "$stage\$key" "$Player\$key"}
            Set-SetupStep $setupChange Verify
            $restored=Get-MpvOwner $Player -RequireClosed
            if($restored.Id -cne $owner.Id){throw 'Invalid identity'}
            $report=Get-MpvCompatibility $Player $bundle $AssetDirectory -ExpectInstalled
            Assert-MpvReady $report ($restored.State.Product -eq 'Studio') -Configuring:$ConfigureEnvironment
            Clear-MpvLegacyHotkey $Player
            if($ConfigureEnvironment){
                Set-SetupStep $setupChange Profile
                $supported=($report.Checks | Where-Object Id -eq Output).Status -ne 'Warn'
                Invoke-SetupEnvironment -Player $Player -Data "$Player\Data" -Backend mpv -Studio ($supported -and 'Beauty' -in $chosen)
            }
        }else{
            Set-SetupStep $setupChange Profile
            $hasBackup=[IO.File]::Exists((Get-EnvironmentBackup "$Player\Data"))
            Invoke-SetupEnvironment -Player $Player -Data "$Player\Data" -Backend mpv -Restore
            if($DeleteData){
                $registration=Get-MpvFileHash "$saved\app\installation.json"
                $verified=Assert-SetupCleanup "$Player\Data" (Get-MpvCleanupOwner $Player $owner) -Registration $registration -Approval $approval -Restored:$hasBackup -PassThru
                foreach($file in $verified.Files+@("$Player\Data\pottrace-owner.json")){
                    Move-MpvItem $file "$saved\Data\$([IO.Path]::GetFileName($file))"
                }
            }
        }
        $committed=$true
    }catch{
        $errorRecord=$_
        while($moves.Count){
            $move=$moves.Pop()
            try{
                if([IO.Directory]::Exists($move.To)){[IO.Directory]::Move($move.To,$move.From)}
                else{[IO.File]::Move($move.To,$move.From)}
            }catch{$cleanup=$false;Write-Warning "Recovery required. Preserved $work"}
        }
        if($savedLink -and ![IO.File]::Exists($linkPath)){
            Assert-NoRedirect $linkPath
            $handle=[IO.File]::Open($linkPath,'CreateNew','Write','None')
            try{$handle.Write($savedLink,0,$savedLink.Length)}finally{$handle.Dispose()}
        }
        if($cleanup){Complete-SetupChange $setupChange}
        throw $errorRecord
    }finally{
        # After activation is verified, an interrupted cleanup must never
        # cause recovery to replace the working application.
        try{
            if($committed){Set-SetupStep $setupChange Commit}
            if($cleanup -and [IO.Directory]::Exists($work)){
                Assert-NoRedirect $work
                $target=Get-Item -LiteralPath $work -Force
                if($target.Parent.FullName -eq $Player -and $target.Name -match '^\.pottrace-stage-[a-f0-9]{32}$'){
                    $null=Get-MpvTree $work
                    try{Remove-Item -LiteralPath $target.FullName -Recurse -Force -ErrorAction Stop}
                    catch{
                        # Only a fully verified activation can proceed past an old file in use.
                        # Failed switches and explicit data removal still require recovery.
                        if(!$committed -or $Action -ne 'Apply'){throw}
                        Write-Warning (Get-MpvText "已更新，部分旧文件仍在使用，请检查 $work" "Updated. Check remaining files in $work")
                    }
                }
            }
            if($committed){Complete-SetupChange $setupChange}
        }finally{$guard.Dispose()}
    }
    "OK $Action"
}
