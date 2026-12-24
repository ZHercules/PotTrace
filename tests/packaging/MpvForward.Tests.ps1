# Disposable portable tree. No player, application or system shortcut is opened.
$packaging=[IO.Path]::GetFullPath("$PSScriptRoot\..\..\packaging")
Describe 'mpv forward maintenance' {
    function Set-FixtureVersion([string]$Version){
        $manifest=@{Player='mpv';Product='Standard';Edition='Lite';Variant='win11';Channel='dev';Version=$Version}
        [IO.File]::WriteAllText("$pkg\payload\app\installation.json",($manifest|ConvertTo-Json))
        $files=@('app/PotTrace.exe','app/PotTrace.dll','app/installation.json','portable_config/scripts/PotTrace.dll')
        if($Version -eq '0.4.0'){
            $files+=@('app/PotTrace.runtimeconfig.json','app/PotTrace.Storage.dll','app/e_sqlcipher.dll','app/libsodium.dll')
        }
        $manifest.Files=@(foreach($key in $files){
            $file="$pkg\payload\$key"
            if($key -eq 'app/PotTrace.runtimeconfig.json'){
                [IO.File]::WriteAllText($file,'{"runtimeOptions":{"configProperties":{"PotTrace.HistoryFormat":"PTC1"}}}')
            }elseif($key -ne 'app/installation.json'){[IO.File]::WriteAllText($file,"$key $Version")}
            @{Path=$key;Sha256=(Get-FileHash -LiteralPath $file).Hash}
        })
        [IO.File]::WriteAllText("$pkg\manifest.json",($manifest|ConvertTo-Json -Depth 4))
    }
    function Get-FixtureBuild {[pscustomobject]@{Version='0.42.0';Baseline=$true}}
    function Get-FixtureRuntime {[pscustomobject]@{Id='Runtime';Scope='Core';Status='Pass'}}
    function Test-FixtureConnection($App){
        if($App -eq $activeApp){
            if($failCheck){return 20}
            if($hold){
                $stage=Get-ChildItem -LiteralPath $player -Filter '.pottrace-stage-*' -Directory -Force
                $hold.File=[IO.File]::Open("$($stage.FullName)\saved\app\PotTrace.exe",'Open','Read','Read')
            }
        }
        return 0
    }
    function Get-FixtureLink {"$pkg\unused.lnk"}
    Set-Alias Get-MpvBuild Get-FixtureBuild
    Set-Alias Get-DesktopRuntimeCheck Get-FixtureRuntime
    Set-Alias Invoke-MpvConnectionCheck Test-FixtureConnection
    Set-Alias Get-MpvLink Get-FixtureLink
    BeforeEach {
        $case=Join-Path $TestDrive ([guid]::NewGuid().ToString('N'))
        $pkg="$case\package"
        $player="$case\copy"
        $activeApp="$player\app"
        $manager="$pkg\Manage.ps1"
        $receipt="$player\Data\pottrace-owner.json"
        $previous="$player\.pottrace-previous"
        $failCheck=$false
        $hold=$null
        foreach($dir in "$pkg\payload\app","$pkg\payload\portable_config\scripts","$case\source"){
            [void][IO.Directory]::CreateDirectory($dir)
        }
        foreach($file in 'Language.ps1','Setup.en-US.json','CommonDiagnostics.ps1','PackageResources.ps1','Environment.ps1','Maintenance.ps1','ReleaseVersion.cs','SetupUI.ps1'){
            [IO.File]::Copy("$packaging\$file","$pkg\$file")
        }
        Copy-Item "$packaging\mpv\*.ps1" -Destination $pkg
        [IO.File]::WriteAllText("$case\source\mpv.exe",'player')
        Set-FixtureVersion '0.3.4'
        & "$pkg\Install.ps1" -MpvDirectory "$case\source" -Destination $player | Out-Null
        $id=[IO.File]::ReadAllText("$player\app\mpv.id")
        $before=(Get-FileHash "$player\app\installation.json").Hash
        Set-FixtureVersion '0.4.0'
    }
    It 'rejects new data in the mpv worker and allows a fresh cleanup review' {
        . "$pkg\MpvDiagnostics.ps1"
        $approval=(Get-SetupCleanupPreview "$player\Data" $id -Registration $before).Cleanup
        $approval | Should Not BeNullOrEmpty
        [IO.File]::WriteAllText("$player\Data\pottrace.db",'added later')
        {Invoke-MpvMaintenance -Player $player -Action Uninstall -DeleteData -CleanupApproval $approval}|Should Throw 'Review again'
        [IO.File]::ReadAllText("$player\Data\pottrace.db") | Should Be 'added later'
        $approval=(Get-SetupCleanupPreview "$player\Data" $id -Registration $before).Cleanup
        Invoke-MpvMaintenance -Player $player -Action Uninstall -DeleteData -CleanupApproval $approval
        Test-Path -LiteralPath "$player\Data\pottrace.db" | Should Be $false
    }
    It 'rejects retired arguments before preview and execution' {
        foreach($preview in $true,$false){
            { & $manager -MpvDirectory $player -Action Rollback -Preview:$preview } | Should Throw
            { & $manager -MpvDirectory $player -Action Apply -AllowDowngrade -Preview:$preview } | Should Throw
        }
        (Get-FileHash "$player\app\installation.json").Hash | Should Be $before
    }
    It 'keeps a failed switch reversible but never exposes a previous installation on success' {
        $failCheck=$true
        { & $manager -MpvDirectory $player -Action Apply } | Should Throw '[Connection]'
        (Get-FileHash "$player\app\installation.json").Hash | Should Be $before
        [IO.File]::ReadAllText("$player\portable_config\scripts\PotTrace.dll") | Should Match '0\.3\.4'
        $failCheck=$false
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        [IO.File]::ReadAllText("$player\app\mpv.id") | Should Be $id
        [IO.File]::ReadAllText("$player\portable_config\scripts\PotTrace.dll") | Should Match '0\.4\.0'
        Test-Path -LiteralPath $previous | Should Be $false
    }
    It 'keeps a repaired storage dependency when undo would remove it from a protected copy' {
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        $marker="$player\Data\privacy.enabled"
        [IO.File]::WriteAllText($marker,'PTC1')
        $file="$activeApp\e_sqlcipher.dll"
        [IO.File]::Delete($file)
        & $manager -MpvDirectory $player -Action Repair | Out-Null
        $journal=(Get-FileHash "$activeApp\mpv-repair.json").Hash
        $plan=& $manager -MpvDirectory $player -Action Undo -Preview
        $plan.Allowed | Should Be $false
        { & $manager -MpvDirectory $player -Action Undo } | Should Throw
        [IO.File]::ReadAllText($file) | Should Be 'app/e_sqlcipher.dll 0.4.0'
        (Get-FileHash "$activeApp\mpv-repair.json").Hash | Should Be $journal
        [IO.File]::ReadAllText($marker) | Should Be 'PTC1'
    }
    It 'rechecks protection before undoing a mixed repair and leaves both files intact' {
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        $config="$player\portable_config\mpv.conf"
        [IO.File]::WriteAllText($config,'no-load-scripts')
        [IO.File]::WriteAllText("$activeApp\PotTrace.dll",'damaged')
        & $manager -MpvDirectory $player -Action Repair | Out-Null
        (& $manager -MpvDirectory $player -Action Undo -Preview).Allowed | Should Be $true
        [void][IO.Directory]::CreateDirectory("$player\Data\vault")
        { & $manager -MpvDirectory $player -Action Undo } | Should Throw
        [IO.File]::ReadAllText("$activeApp\PotTrace.dll") | Should Be 'app/PotTrace.dll 0.4.0'
        [IO.File]::ReadAllText($config) | Should Be 'load-scripts=yes'
    }
    It 'allows undo of a configuration-only repair with protected history' {
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        [IO.File]::WriteAllText("$player\Data\privacy.enabled",'PTC1')
        $config="$player\portable_config\mpv.conf"
        [IO.File]::WriteAllText($config,'no-load-scripts')
        & $manager -MpvDirectory $player -Action Repair | Out-Null
        (& $manager -MpvDirectory $player -Action Undo -Preview).Allowed | Should Be $true
        & $manager -MpvDirectory $player -Action Undo | Out-Null
        [IO.File]::ReadAllText($config) | Should Be 'no-load-scripts'
    }
    It 'blocks an older package for apply, file repair and reconnect including preview' {
        Set-FixtureVersion '0.3.3'
        foreach($action in 'Apply','Repair','Undo'){
            foreach($preview in $true,$false){
                { & $manager -MpvDirectory $player -Action $action -Preview:$preview } | Should Throw
            }
        }
        (Get-FileHash "$player\app\installation.json").Hash | Should Be $before
        & $manager -MpvDirectory $player -Action Uninstall | Out-Null
        foreach($preview in $true,$false){
            { & $manager -MpvDirectory $player -Action Reconnect -Preview:$preview } | Should Throw
        }
        Test-Path -LiteralPath "$player\app" | Should Be $false
    }
    It 'reconnects a legacy receipt without granting cleanup rights' {
        [IO.File]::Delete($receipt)
        & $manager -MpvDirectory $player -Action Uninstall | Out-Null
        $kept=[IO.File]::ReadAllText($receipt)|ConvertFrom-Json
        $kept.PSObject.Properties.Remove('Version')
        [IO.File]::WriteAllText($receipt,($kept|ConvertTo-Json))
        $plan=& $manager -MpvDirectory $player -Action Reconnect -Preview
        $plan.Allowed | Should Be $true
        $plan.KeepData | Should Be $true
        & $manager -MpvDirectory $player -Action Reconnect | Out-Null
        [IO.File]::ReadAllText("$player\app\mpv.id") | Should Be $id
        foreach($action in 'Uninstall','QuickRemove'){
            $plan=& $manager -MpvDirectory $player -Action $action -Preview -DeleteData
            $plan.KeepData | Should Be $true
            $plan.Allowed | Should Be $false
            $plan.CanDelete | Should Be $false
        }
        { & $manager -MpvDirectory $player -Action Uninstall -DeleteData } | Should Throw
        $kept=[IO.File]::ReadAllText($receipt)|ConvertFrom-Json
        $kept.ReconnectId | Should Be $id
        $kept.Owner | Should BeNullOrEmpty
    }
    It 'preserves unrelated files in an old snapshot and active repair backup during upgrade' {
        $backup="backup-$([guid]::NewGuid().ToString('N'))"
        [void][IO.Directory]::CreateDirectory("$player\app\$backup")
        [IO.File]::WriteAllText("$player\app\$backup\note.txt",'user backup')
        [void][IO.Directory]::CreateDirectory($previous)
        [IO.File]::WriteAllText("$previous\personal.txt",'personal')
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        Test-Path -LiteralPath $previous | Should Be $false
        $files=@(Get-ChildItem -LiteralPath $player -Recurse -Force -File)
        [IO.File]::ReadAllText(($files | Where-Object Name -eq 'personal.txt').FullName) | Should Be 'personal'
        [IO.File]::ReadAllText(($files | Where-Object Name -eq 'note.txt').FullName) | Should Be 'user backup'
        & $manager -MpvDirectory $player -Action Uninstall | Out-Null
        & $manager -MpvDirectory $player -Action Reconnect | Out-Null
        [IO.File]::ReadAllText("$player\app\mpv.id") | Should Be $id
    }
    It 'retires a verified legacy snapshot after commit, preserving it on verification failure' {
        . "$pkg\MpvDiagnostics.ps1"
        [void][IO.Directory]::CreateDirectory($previous)
        Copy-Item -LiteralPath "$player\app","$player\portable_config" -Destination $previous -Recurse
        $snapshot=@{Id=$id;Digest=(Get-MpvSnapshotDigest $previous)}
        [IO.File]::WriteAllText("$previous\snapshot.json",($snapshot|ConvertTo-Json))
        $failCheck=$true
        { & $manager -MpvDirectory $player -Action Apply } | Should Throw '[Connection]'
        (Get-MpvSnapshotDigest $previous) | Should Be $snapshot.Digest
        $failCheck=$false
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        Test-Path -LiteralPath $previous | Should Be $false
        @(Get-ChildItem -LiteralPath $player -Recurse -Force -Filter PotTrace.exe).Count | Should Be 1
    }
    It 'refuses to mix channels during a full package update' {
        $manifest=[IO.File]::ReadAllText("$pkg\manifest.json")|ConvertFrom-Json
        $manifest.Channel='stable'
        [IO.File]::WriteAllText("$pkg\manifest.json",($manifest|ConvertTo-Json -Depth 4))
        foreach($preview in $true,$false){
            { & $manager -MpvDirectory $player -Action Apply -Preview:$preview } | Should Throw
        }
        (Get-FileHash "$player\app\installation.json").Hash | Should Be $before
    }
    It 'requires a matching identity and rejects a malformed retained version' {
        & $manager -MpvDirectory $player -Action Uninstall | Out-Null
        $kept=[IO.File]::ReadAllText($receipt)|ConvertFrom-Json
        $kept|Add-Member NoteProperty Version 'invalid' -Force
        [IO.File]::WriteAllText($receipt,($kept|ConvertTo-Json))
        foreach($preview in $true,$false){
            { & $manager -MpvDirectory $player -Action Reconnect -Preview:$preview } | Should Throw
        }
        $kept.Version='0.4.0'
        $kept.PlayerHash='0'*64
        [IO.File]::WriteAllText($receipt,($kept|ConvertTo-Json))
        { & $manager -MpvDirectory $player -Action Reconnect -Preview } | Should Throw
    }
    It 'keeps a committed version if old program cleanup is interrupted' {
        $hold=@{}
        try{
            & $manager -MpvDirectory $player -Action Apply -WarningAction SilentlyContinue | Out-Null
            Test-Path -LiteralPath "$player\.pottrace-mpv-pending.json" | Should Be $false
            @(Get-ChildItem -LiteralPath $player -Filter '.pottrace-stage-*' -Directory -Force).Count | Should Be 1
            [IO.File]::ReadAllText("$player\app\PotTrace.exe") | Should Match '0\.4\.0'
        }finally{if($hold.File){$hold.File.Dispose()}}
        $hold=$null
        & $manager -MpvDirectory $player -Action Apply | Out-Null
        Test-Path -LiteralPath "$player\.pottrace-mpv-pending.json" | Should Be $false
    }
    It 'denies cleanup when a receipt has mixed rights or belongs to another player' {
        $kept=[IO.File]::ReadAllText($receipt)|ConvertFrom-Json
        $kept|Add-Member NoteProperty ReconnectId $id
        foreach($caseName in 'mixed','mismatched'){
            if($caseName -eq 'mismatched'){
                $kept.PSObject.Properties.Remove('ReconnectId')
                $kept.PlayerHash='0'*64
            }
            [IO.File]::WriteAllText($receipt,($kept|ConvertTo-Json))
            $plan=& $manager -MpvDirectory $player -Action Uninstall -Preview -DeleteData
            $plan.Allowed | Should Be $false
            $plan.KeepData | Should Be $true
            { & $manager -MpvDirectory $player -Action Uninstall -DeleteData } | Should Throw
            (Get-FileHash "$player\app\installation.json").Hash | Should Be $before
        }
    }
    It 'shows keep only and rejects deletion during reconnect even with a valid Owner' {
        & $manager -MpvDirectory $player -Action Uninstall | Out-Null
        $plan=& $manager -MpvDirectory $player -Action Reconnect -Preview -DeleteData
        $plan.KeepData | Should Be $true
        $plan.Allowed | Should Be $false
        $plan.CanDelete | Should Be $false
        { & $manager -MpvDirectory $player -Action Reconnect -DeleteData } | Should Throw
        Test-Path -LiteralPath "$player\app" | Should Be $false
    }
}
