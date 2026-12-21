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
    [pscustomobject]@{Id=$id;State=$state;Marker=$marker}
}
function Get-RetainedMpv([string]$Player){
    if($Player -notmatch '^[a-z]:\\[^:]+' -or $Player.Substring(2).Contains(':')){throw 'Local player required'}
    foreach($item in 'app','.pottrace-previous','portable_config\scripts\PotTrace.dll','PotTraceFace.addon64','ReShade.ini'){
        Assert-NoRedirect "$Player\$item"
        if(Test-Path -LiteralPath "$Player\$item"){throw '[Record] Target already in use'}
    }
    $path="$Player\Data\pottrace-owner.json"
    Assert-NoRedirect $path
    Assert-NoRedirect "$Player\mpv.exe"
    $receipt=[IO.File]::ReadAllText($path)|ConvertFrom-Json
    $id=if($receipt.ReconnectId){$receipt.ReconnectId}else{$receipt.Owner}
    if(($receipt.ReconnectId -and $receipt.Owner) -or $id -isnot [string] -or
       $id -cnotmatch '^[a-f0-9]{32}\z' -or !(Test-MpvPlayer "$Player\mpv.exe") -or
       $receipt.PlayerHash -ne (Get-MpvFileHash "$Player\mpv.exe")){throw '[Record] Retained player identity mismatch'}
    if(Get-Process mpv -ErrorAction SilentlyContinue|Where-Object {$_.Path -eq "$Player\mpv.exe"}){throw '[Closed] Close this copy first'}
    [pscustomobject]@{Id=$id;State=$null}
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
    # No following junctions, including in a rollback snapshot or uninstall target.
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
function Assert-MpvSnapshot([string]$Dir,[string]$Id){
    Assert-NoRedirect "$Dir\snapshot.json"
    $record=Get-Content -LiteralPath "$Dir\snapshot.json" -Encoding UTF8 -Raw|ConvertFrom-Json
    if($record.Id -cne $Id -or (Get-MpvSnapshotDigest $Dir) -ne $record.Digest -or
       [IO.File]::ReadAllText("$Dir\app\mpv.id") -cne $Id){
        throw (Get-MpvText '回退副本已被修改，请先核对。' 'Rollback snapshot changed. Check the files first.')
    }
    $record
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
function Invoke-MpvMaintenance {
    [CmdletBinding()]
    param([string]$Player,[ValidateSet('Apply','Reconnect','Rollback','Uninstall')]$Action,[string[]]$Components,
          [string]$AssetDirectory,[switch]$DownloadModels,[switch]$AcceptMetrics,[switch]$AllowDowngrade,
          [switch]$ConfigureEnvironment,[switch]$DeleteData)
    $ErrorActionPreference='Stop'
    $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
    Assert-SetupIdle $Player mpv
    $reconnect=$Action -eq 'Reconnect'
    $owner=if($reconnect){Get-RetainedMpv $Player}else{Get-MpvOwner $Player -RequireClosed}
    if($reconnect){$Action='Apply'}
    $lock="$Player\.pottrace-maintenance.lock"
    Assert-NoRedirect $lock
    $guard=[IO.FileStream]::new($lock,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,
        [IO.FileShare]::None,4096,[IO.FileOptions]::DeleteOnClose)
    $work="$Player\.pottrace-stage-$([guid]::NewGuid().ToString('N'))"
    $previous="$Player\.pottrace-previous"
    $moves=New-Object 'Collections.Generic.Stack[object]'
    $cleanup=$false
    $savedLink=$null
    $setupChange=$null
    try{
        if(Test-Path -LiteralPath $work){throw 'Staging path occupied'}
        [void][IO.Directory]::CreateDirectory($work)
        $cleanup=$true
        if(!$reconnect){Assert-MpvAppFiles $Player $owner}
        if(Test-Path -LiteralPath $previous){$snapshot=Assert-MpvSnapshot $previous $owner.Id}
        $conf='portable_config\mpv.conf'
        $before=Get-MpvFileHash "$Player\$conf"
        $units=@('app','portable_config\scripts\PotTrace.dll','PotTraceFace.addon64','ReShade.ini')
        $stage="$work\candidate"
        if($Action -eq 'Apply'){
            $bundle=Read-MpvBundle
            Assert-HistoryCompatibility "$Player\Data" "$PSScriptRoot\payload\app"
            $plan=Get-InstallVersionPlan $bundle.Manifest.Version $owner.State
            if($plan.Action -in 'Invalid','Unknown' -or ($plan.Action -eq 'Downgrade' -and !$AllowDowngrade)){throw $plan.Message}
            if(!$Components -and $owner.State.Product -eq $bundle.Manifest.Product){$Components=$owner.State.Components}
            $chosen=@(Get-MpvSelection $bundle $Components)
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
        }elseif($Action -eq 'Rollback'){
            if(!$snapshot){throw (Get-MpvText '没有上一版。' 'No previous version.')}
            Assert-HistoryCompatibility "$Player\Data" "$previous\app"
            if($snapshot.Config){
                if($before -ne $snapshot.Config){throw (Get-MpvText '配置已变化，回退会覆盖个人修改。' 'Profile changed since setup. Rollback would overwrite your edits.')}
                $units+=$conf
            }
            $priorState=Read-MpvState $previous
            if($priorState.HistoryProbe){Assert-SetupHistory "$previous\app" "$Player\Data"}
            $stage="$work\prior"
        }else{
            if($DeleteData){Assert-SetupCleanup "$Player\Data" $owner.Id}
        }
        $current=if($reconnect){Get-RetainedMpv $Player}else{Get-MpvOwner $Player -RequireClosed}
        if($current.Id -cne $owner.Id -or (Get-MpvFileHash "$Player\$conf") -ne $before){throw 'Target changed'}
        $setupChange=Start-SetupChange $Player mpv $Action $work.Substring($work.Length-32)
        Set-SetupStep $setupChange Switch
        if($Action -eq 'Uninstall'){
            # Legacy managed copies prove player identity but not exclusive data ownership.
            # Record only the reconnect ID. Cleanup still requires the original Owner.
            $receipt="$Player\Data\pottrace-owner.json"
            if(!$DeleteData -and !(Test-Path -LiteralPath $receipt)){
                $retained=@{ReconnectId=$current.Id;PlayerHash=$current.Marker.PlayerHash}
                [IO.File]::WriteAllText("$work\retained.json",($retained|ConvertTo-Json))
                Move-MpvItem "$work\retained.json" $receipt
            }
            $linkPath=Get-MpvLink
            if([IO.File]::Exists($linkPath)){
                $link=(New-Object -ComObject WScript.Shell).CreateShortcut($linkPath)
                if($link.TargetPath -eq "$Player\app\PotTrace.exe" -and $link.Description -ceq "PotTrace mpv $($owner.Id)"){
                    $savedLink=[IO.File]::ReadAllBytes($linkPath)
                    Set-MpvShortcut $Player $false
                }
            }
        }
        Move-MpvItem $previous "$work\prior"
        $saved="$work\saved"
        foreach($key in $units){Move-MpvItem "$Player\$key" "$saved\$key"}
        if($Action -ne 'Uninstall'){
            foreach($key in $units){Move-MpvItem "$stage\$key" "$Player\$key"}
            Set-SetupStep $setupChange Verify
            $restored=Get-MpvOwner $Player -RequireClosed
            if($restored.Id -cne $owner.Id){throw 'Invalid identity'}
            if($Action -eq 'Apply'){
                $report=Get-MpvCompatibility $Player $bundle $AssetDirectory -ExpectInstalled
                Assert-MpvReady $report ($restored.State.Product -eq 'Studio') -Configuring:$ConfigureEnvironment
            }else{
                Assert-DesktopRuntime "$Player\app" $restored.State.Edition
                if((Invoke-MpvConnectionCheck "$Player\app" "$Player\mpv.exe" $restored.State.Product) -notin 0,22){throw 'Rollback handshake failed'}
            }
            if(!$reconnect){
                $record=@{Id=$owner.Id;Digest=(Get-MpvSnapshotDigest $saved)}
                if($conf -in $units){$record.Config=Get-MpvFileHash "$Player\$conf"}
                [IO.File]::WriteAllText("$saved\snapshot.json",($record|ConvertTo-Json))
                Move-MpvItem $saved $previous
            }
            if($ConfigureEnvironment -and $Action -eq 'Apply'){
                $supported=($report.Checks | Where-Object Id -eq Output).Status -ne 'Warn'
                Invoke-SetupEnvironment -Player $Player -Data "$Player\Data" -Backend mpv -Studio ($supported -and 'Beauty' -in $chosen)
            }
        }else{
            Set-SetupStep $setupChange Profile
            Invoke-SetupEnvironment -Player $Player -Data "$Player\Data" -Backend mpv -Restore
            if($DeleteData){
                Assert-SetupCleanup "$Player\Data" $owner.Id
                foreach($file in @(Get-SetupDataFiles "$Player\Data")+@("$Player\Data\pottrace-owner.json")){
                    Move-MpvItem $file "$saved\Data\$([IO.Path]::GetFileName($file))"
                }
            }
        }
        if($Action -ne 'Uninstall'){Clear-MpvLegacyHotkey $Player}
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
        $guard.Dispose()
        if($cleanup -and [IO.Directory]::Exists($work)){
            Assert-NoRedirect $work
            $target=Get-Item -LiteralPath $work -Force
            if($target.Parent.FullName -eq $Player -and $target.Name -match '^\.pottrace-stage-[a-f0-9]{32}$'){
                $null=Get-MpvTree $work
                Remove-Item -LiteralPath $target.FullName -Recurse -Force
            }
        }
    }
    Complete-SetupChange $setupChange
    "OK $Action"
}
