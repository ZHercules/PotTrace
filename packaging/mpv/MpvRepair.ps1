# Transaction files stay in this portable copy. Paths in a journal are never used
# as destinations unless they also occur in the verified package.
function Read-MpvBackup([string]$Player,$Bundle,[string]$Identity){
    $journal="$Player\app\mpv-repair.json"
    $hash=Get-MpvFileHash $journal
    if($hash -eq 'absent'){return}
    $data=Get-Content -LiteralPath $journal -Raw -Encoding UTF8|ConvertFrom-Json
    if($data.Id -cnotmatch '^[0-9a-f]{32}\z' -or $data.Identity -cne $Identity -or !$data.Items.Count -or
       $data.Previous -notmatch '^(?:[a-f0-9]{64}|absent)\z' -or
       (Get-MpvFileHash "$Player\app\backup-$($data.Id)\previous.json") -ne $data.Previous){throw 'Invalid journal'}
    $changed=$false
    $seen=@{}
    foreach($item in $data.Items){
        $key=[string]$item.Key
        if($seen.ContainsKey($key) -or $key -ceq 'README.md' -or
           ($key -cne 'portable_config/mpv.conf' -and $Bundle.Hashes.Keys -cnotcontains $key)){throw 'Invalid repair target'}
        $seen[$key]=$true
        if($item.After -notmatch '^[a-f0-9]{64}\z' -or $item.Before -notmatch '^(?:[a-f0-9]{64}|absent)\z' -or
           ($key -cne 'portable_config/mpv.conf' -and $item.After -ne $Bundle.Hashes[$key])){throw 'Invalid repair hash'}
        if((Get-MpvFileHash "$Player\$key") -ne $item.After){$changed=$true}
        if((Get-MpvFileHash "$Player\app\backup-$($data.Id)\$key") -ne $item.Before){throw 'Backup changed'}
    }
    [pscustomobject]@{Id=$data.Id;Hash=$hash;Items=$data.Items;Previous=$data.Previous;Changed=$changed}
}

function Test-MpvUndoCompatibility([string]$Player,$Backup){
    # The package verifies the repaired files. The previous core files in the
    # journal can be missing or incompatible. Keep mixed repairs atomic.
    foreach($item in $Backup.Items){
        if((Get-MpvComponent $item.Key) -eq 'Core'){
            return !(Test-ManagedHistory "$Player\Data")
        }
    }
    return $true
}

# Each replacement happens on the target volume. Keep both sides until verification.
function Set-MpvFile([string]$Target,[string]$Source,[string]$Before,[string]$After){
    if((Get-MpvFileHash $Target) -ne $Before){throw 'Target changed'}
    if($After -eq 'absent'){[IO.File]::Delete($Target);return}
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Target))
    $tmp="$Target.$([guid]::NewGuid().ToString('N')).tmp"
    try{
        [IO.File]::Copy($Source,$tmp)
        Assert-Digest $tmp $After
        if($Before -eq 'absent'){[IO.File]::Move($tmp,$Target)}
        else{[IO.File]::Replace($tmp,$Target,[NullString]::Value)}
    }finally{if([IO.File]::Exists($tmp)){[IO.File]::Delete($tmp)}}
}

function Invoke-MpvRepair([string]$Player,$Result,[string]$AssetDirectory,[switch]$Undo){
    $ErrorActionPreference='Stop'
    Assert-SetupIdle $Player mpv
    $owner=Get-MpvOwner $Player -RequireClosed
    $bundle=Read-MpvBundle
    $selection=@(Get-MpvMaintenanceSelection $bundle $owner.State -Repair)
    Assert-HistoryCompatibility "$Player\Data" "$PSScriptRoot\payload\app"
    $now=Get-MpvCompatibility $Player $bundle $AssetDirectory -ExpectInstalled
    $bundle=Select-MpvBundle $bundle $selection
    if($now.Token -ne $Result.Token -or ($Undo -and !$now.CanUndo) -or (!$Undo -and !$now.CanFix)){
        $reasons=@($now.Checks|Where-Object {$_.Id -eq 'Closed' -or $_.Status -eq 'Fail' -or ($Undo -and !$now.CanUndo -and $_.Id -eq 'Backup')}|ForEach-Object {"[$($_.Id)] $($_.Message) $($_.Advice)"})
        if($now.Token -ne $Result.Token){$reasons+=Get-MpvText '文件或修复记录已变化。' 'Files or repair history changed.'}
        throw ((Get-MpvText '无法安全修改，请退出便携副本和托盘，重新检测。' 'Cannot safely modify this copy. Exit the player and tray and recheck.')+' '+($reasons -join ' '))
    }
    $journal="$Player\app\mpv-repair.json"
    $id=[guid]::NewGuid().ToString('N')
    $work="$Player\app\backup-$id"
    Assert-NoRedirect $work
    if(Test-Path -LiteralPath $work){throw 'Backup path occupied'}
    $pending=[Collections.Generic.List[object]]::new()
    $applied=[Collections.Generic.List[object]]::new()
    $preserve=$false
    $assetStore="$work\resources"
    [void][IO.Directory]::CreateDirectory($work)
    try{
        if($Undo){
            foreach($item in $now.Backup.Items){
                $pending.Add(@{Key=$item.Key;Before=$item.After;After=$item.Before;Source="$Player\app\backup-$($now.Backup.Id)\$($item.Key)"})
            }
        }else{
            foreach($key in $now.Fixes.Keys){
                $from=$bundle.Files[$key]
                $after=$bundle.Hashes[$key]
                if($key -ceq 'portable_config/mpv.conf'){
                    $from="$work\settings.new"
                    [IO.File]::WriteAllText($from,$now.Config.Text,[Text.UTF8Encoding]::new($false))
                    $after=Get-MpvFileHash $from
                }elseif(!$from){
                    if(!$AssetDirectory){throw (Get-MpvText '请选择完整的本地资源目录。' 'Select the complete local assets folder.')}
                    if(![IO.Directory]::Exists($assetStore)){
                        [void][IO.Directory]::CreateDirectory($assetStore)
                        Install-Resources "$($bundle.Base)app" $AssetDirectory $assetStore $bundle.Selection $false $false
                    }
                    $from=Join-Path $assetStore $key.Substring(4)
                }
                $pending.Add(@{Key=$key;Before=$now.Fixes[$key];After=$after;Source=$from})
            }
        }
        foreach($item in $pending){
            $key=$item.Key
            if($item.After -ne 'absent'){Assert-Digest $item.Source $item.After}
            if($item.Before -ne 'absent'){
                $copy="$work\$key"
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($copy))
                [IO.File]::Copy("$Player\$key",$copy)
                Assert-Digest $copy $item.Before
            }
        }
        if($Undo -and !(Test-MpvUndoCompatibility $Player $now.Backup)){
            throw (Get-SetupText '无法确认数据目录的兼容性。请保留原数据并使用兼容版本。')
        }
        foreach($item in $pending){
            Set-MpvFile "$Player\$($item.Key)" $item.Source $item.Before $item.After
            $applied.Add($item)
        }
        foreach($item in $pending){
            if((Get-MpvFileHash "$Player\$($item.Key)") -ne $item.After){throw 'Verification failed'}
        }
        if($Undo){
            $previousDir="$Player\app\backup-$($now.Backup.Id)"
            Set-MpvFile $journal "$previousDir\previous.json" $now.Backup.Hash $now.Backup.Previous
        }else{
            $verified=Get-MpvCompatibility $Player $bundle $AssetDirectory -ExpectInstalled
            Assert-MpvReady $verified $bundle.Studio
            $items=@(foreach($item in $pending){@{Key=$item.Key;Before=$item.Before;After=$item.After}})
            $previous=if($now.Backup){$now.Backup.Hash}else{'absent'}
            if((Get-MpvFileHash $journal) -ne $previous){throw 'Repair history changed'}
            $data=@{Id=$id;Identity=$now.Identity;Items=$items;Previous=$previous}|ConvertTo-Json -Depth 4
            [IO.File]::WriteAllText("$work\journal.tmp",$data)
            if($now.Backup){[IO.File]::Replace("$work\journal.tmp",$journal,"$work\previous.json")}
            else{[IO.File]::Move("$work\journal.tmp",$journal)}
            $preserve=$true
        }
    }catch{
        $failure=$_
        for($i=$applied.Count-1;$i -ge 0;$i--){
            $item=$applied[$i]
            try{Set-MpvFile "$Player\$($item.Key)" "$work\$($item.Key)" $item.After $item.Before}
            catch{$preserve=$true}
        }
        if($preserve){throw (Get-MpvText '自动恢复未完成，请保留 app 下的 backup 目录。' 'Recovery incomplete. Keep the backup folder in app.')}
        throw $failure
    }finally{
        # A successful repair retains only the old bytes and the undo journal.
        if($preserve){
            if([IO.File]::Exists("$work\settings.new")){[IO.File]::Delete("$work\settings.new")}
            $discard=$assetStore
        }else{$discard=$work}
        if([IO.Directory]::Exists($discard)){
            Assert-NoRedirect $discard
            if([IO.Path]::GetFullPath($discard).StartsWith("$Player\app\backup-$id",[StringComparison]::OrdinalIgnoreCase)){
                Remove-Item -LiteralPath $discard -Recurse -Force
            }
        }
    }
    if($Undo){
        # Only discard known, unchanged backup files after the undo has committed.
        # Unknown files in the directory always survive.
        $copies=@($now.Backup.Items)+@(@{Key='previous.json';Before=$now.Backup.Previous})
        foreach($copy in $copies){
            if($copy.Before -eq 'absent'){continue}
            try{
                $file="$previousDir\$($copy.Key)"
                if((Get-MpvFileHash $file) -eq $copy.Before){[IO.File]::Delete($file)}
                $parent=[IO.Path]::GetDirectoryName($file)
                while($parent.StartsWith($previousDir+'\',[StringComparison]::OrdinalIgnoreCase)){
                    [IO.Directory]::Delete($parent,$false)
                    $parent=[IO.Path]::GetDirectoryName($parent)
                }
            }catch{}
        }
        try{[IO.Directory]::Delete($previousDir,$false)}catch{}
    }
}
