$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
Describe 'Windows PowerShell entry points' {
    It 'verifies pinned DirectShow sources and rejects changed inputs' {
        $verifier=Join-Path $repo 'scripts\verify-directshow.ps1'
        (Test-Path -LiteralPath $verifier) | Should Be $true
        $source=Join-Path $TestDrive 'baseclasses'
        New-Item -ItemType Directory -Path $source -Force | Out-Null
        Set-Content (Join-Path $source 'sample.h') 'known source'
        Set-Content (Join-Path $source 'LICENSE') 'known license'
        $manifest=Join-Path $TestDrive 'sources.json'
        @{commit='434f6002bdf9cf9829406c3ff2b33387982d6168';licenseSha256=(Get-FileHash (Join-Path $source 'LICENSE')).Hash;files=@(@{name='sample.h';sha256=(Get-FileHash (Join-Path $source 'sample.h')).Hash})} | ConvertTo-Json -Depth 4 | Set-Content $manifest -Encoding UTF8
        {& $verifier -SourceDirectory $source -ManifestPath $manifest} | Should Not Throw
        Add-Content (Join-Path $source 'sample.h') 'changed'
        {& $verifier -SourceDirectory $source -ManifestPath $manifest} | Should Throw
    }
    It 'parses installer and publishing scripts without encoding errors' {
        foreach($relative in @('packaging\Install.ps1','packaging\Uninstall.ps1','packaging\Components.ps1','packaging\Environment.ps1','packaging\Compatibility.ps1','packaging\RendererRepair.ps1','packaging\Manager.ps1','packaging\QuickSetup.ps1','scripts\publish.ps1','packaging\PackageResources.ps1','packaging\mpv\Install.ps1','packaging\mpv\Manage.ps1','packaging\mpv\MpvMaintenance.ps1','scripts\publish-mpv.ps1')) {
            $tokens=$null;$parseErrors=$null
            [void][System.Management.Automation.Language.Parser]::ParseFile((Join-Path $repo $relative),[ref]$tokens,[ref]$parseErrors)
            @($parseErrors).Count | Should Be 0
        }
    }
    It 'uses the repository-local SDK in a normal checkout' {
        $checkout=Join-Path $TestDrive 'normal-checkout'
        New-Item -ItemType Directory -Path (Join-Path $checkout 'scripts'),(Join-Path $checkout '.tools\dotnet') -Force | Out-Null
        Copy-Item -LiteralPath (Join-Path $repo 'scripts\dotnet.ps1') -Destination (Join-Path $checkout 'scripts\dotnet.ps1')
        # A known executable witnesses which SDK path was actually launched.
        Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\where.exe') -Destination (Join-Path $checkout '.tools\dotnet\dotnet.exe')
        $output=& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $checkout 'scripts\dotnet.ps1') powershell.exe 2>&1
        $LASTEXITCODE | Should Be 0
        ($output -join "`n") | Should Match 'WindowsPowerShell.*powershell.exe'
    }
}
Describe 'Player compatibility' {
    It 'admits untested x64 releases while preserving player identity, file and handshake checks' {
        $log=& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$repo\tests\packaging\Verify-PlayerVersions.ps1" -TestRoot $TestDrive 2>&1
        if($LASTEXITCODE){throw ($log -join [Environment]::NewLine)}
    }
}
Describe 'PotTrace package version check' {
    . "$repo\packaging\Components.ps1"
    It 'distinguishes first install, upgrade, reinstall and downgrade' {
        (Get-InstallVersionPlan '0.3.1' $null).Action | Should Be 'Install'
        (Get-InstallVersionPlan '0.3.10' @{Version='0.3.9'}).Action | Should Be 'Upgrade'
        (Get-InstallVersionPlan '0.3.1' @{Version='0.3.1';Product='Studio'}).Action | Should Be 'Same'
        (Get-InstallVersionPlan '0.3.2-compat.2' @{Version='0.3.2-compat.10'}).Action | Should Be 'Downgrade'
        (Get-InstallVersionPlan '0.3.2-rc.1' @{Version='0.3.2'}).Action | Should Be 'Downgrade'
    }
    It 'keeps channel and variant for repairs but allows same-version changes to components and edition' {
        $state=@{Collector=$true;Version='0.4.0';Product='Standard';Edition='Lite';Components=@('Core');Variant='win11';Channel='dev'}
        $manifest=@{CaptureBackend='DirectShow';Version='0.4.0';Product='Studio';Edition='Full';Variant='win11';Channel='dev'}
        Assert-PotUpdate $manifest $state @('Core','Beauty')
        $manifest.Channel='stable'
        {Assert-PotUpdate $manifest $state @('Core','Beauty')} | Should Throw
        $manifest.Channel='dev'
        $manifest.Variant='win10'
        {Assert-PotUpdate $manifest $state @('Core')} | Should Throw
        $manifest.Variant='win11'
        $state.Version='0.3.4'
        {Assert-PotUpdate $manifest $state @('Core','Beauty')} | Should Throw
    }
    It 'recognizes the registered 0.3.3 apphost before allowing a legacy update' {
        $root="$TestDrive\legacy"
        $app="$root\versions\old"
        $state=@{Collector=$true;Version='0.3.3';Product='Studio';Edition='Full';Components=@('Core','Beauty')
                 InstallRoot=$root;ActiveDirectory=$app;AppFiles=@("$app\PotTrace.exe")}
        $manifest=@{CaptureBackend='DirectShow';Version='0.4.0';Product='Studio';Edition='Full';Variant='win10';Channel='dev'}
        [void][IO.Directory]::CreateDirectory($app)
        [IO.File]::WriteAllText("$app\PotTrace.exe",'unknown')
        {Assert-PotUpdate $manifest $state $state.Components} | Should Throw
        Mock Get-LegacyAppVariant { 'win10' }
        Assert-PotUpdate $manifest $state $state.Components
        $manifest.Variant='win11'
        {Assert-PotUpdate $manifest $state $state.Components} | Should Throw
        $manifest.Variant='win10'
        $manifest.Channel='stable'
        {Assert-PotUpdate $manifest $state $state.Components} | Should Throw
        $manifest.Channel='dev'
        $state.AppFiles=@()
        {Assert-PotUpdate $manifest $state $state.Components} | Should Throw
    }
    It 'keeps malformed registration data out of diagnostics' {
        $plan=Get-InstallVersionPlan '0.3.1' @{Version='C:\private\secret'}
        $plan.Action | Should Be 'Unknown'
        ($plan | ConvertTo-Json) | Should Not Match 'secret'
        (Get-InstallVersionPlan '0.3.1-' $null).Action | Should Be 'Invalid'
    }
}
Describe 'Plain Start menu links' {
    . "$repo\packaging\Components.ps1"
    . "$repo\packaging\mpv\MpvMaintenance.ps1"
    It 'round trips an owned mpv link and protects other copies' {
        function Get-MpvOwner { @{Id='test-copy'} }
        function Get-MpvText($Chinese,$English){$English}
        $folder=Join-Path $TestDrive 'links'
        [void][IO.Directory]::CreateDirectory($folder)
        $path=Get-MpvLink $folder
        $shell=New-Object -ComObject WScript.Shell
        Set-MpvShortcut $TestDrive $true $folder
        $link=$shell.CreateShortcut($path)
        $link.Hotkey | Should Be ''
        $link.Hotkey='Ctrl+Shift+F9'
        $link.Save()
        Clear-MpvLegacyHotkey "$TestDrive\other" $folder
        $shell.CreateShortcut($path).Hotkey | Should Not Be ''
        {Set-MpvShortcut "$TestDrive\other" $true $folder} | Should Throw
        Clear-MpvLegacyHotkey $TestDrive $folder
        $shell.CreateShortcut($path).Hotkey | Should Be ''
        [BitConverter]::ToUInt16([IO.File]::ReadAllBytes($path),64) | Should Be 0
        $shell.CreateShortcut($path).TargetPath | Should Be "$TestDrive\app\PotTrace.exe"
        Set-MpvShortcut $TestDrive $false $folder
        Test-Path -LiteralPath $path | Should Be $false
    }
}

Describe 'PotTrace owned installation' {
    BeforeEach {
        $caseRoot = Join-Path $TestDrive ([Guid]::NewGuid().ToString('N'))
        $player = Join-Path $caseRoot 'Player'
        $package = Join-Path $caseRoot 'Package'
        $install = Join-Path $caseRoot 'Programs'
        $data = Join-Path $caseRoot 'Data'
        New-Item -ItemType Directory -Path $player,(Join-Path $package 'app'),(Join-Path $package 'plugin'),$data -Force | Out-Null
        Set-Content (Join-Path $player 'PotPlayerMini64.exe') 'fixture'
        Set-Content (Join-Path $player 'user-file.txt') 'keep'
        Set-Content (Join-Path $data 'pottrace.db') 'user history'
        Set-Content (Join-Path $package 'app\PotTrace.exe') 'application'
        Set-Content (Join-Path $package 'plugin\PotTrace.Bridge.dll') 'bridge'
        Set-Content (Join-Path $package 'plugin\PlaybackStatistics - PotTrace.as') 'script'
        $files = Get-ChildItem $package -File -Recurse | ForEach-Object { @{ Path=$_.FullName.Substring($package.Length+1).Replace('\','/'); Sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash } }
        @{Version='0.1.0';Files=@($files)} | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $package 'manifest.json')
    }
    It 'records a legacy package as Standard with only Core' {
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $state=Get-Content "$player\Extension\Playback\Statistics\pottrace-install.json" -Raw -Encoding UTF8 | ConvertFrom-Json
        $state.Product | Should Be 'Standard'
        ($state.Components -join ',') | Should Be 'Core'
    }
    It 'creates a plain Start menu link and clears only its own legacy binding on upgrade and repair' {
        # Stage the actual scripts with a private Programs directory. Never redirect HKCU.
        $menu="$package\menu"
        [void][IO.Directory]::CreateDirectory($menu)
        Copy-Item -Path "$repo\packaging\*.ps1","$repo\packaging\*.cs","$repo\packaging\Setup.en-US.json" -Destination $package
        $source=[IO.File]::ReadAllText("$package\Components.ps1")
        $redirected=$source.Replace("[Environment]::GetFolderPath('Programs')",'"$PSScriptRoot\menu"')
        if($source -ceq $redirected){throw 'Test Start menu isolation failed'}
        [IO.File]::WriteAllText("$package\Components.ps1",$redirected,[Text.Encoding]::UTF8)
        . "$package\Components.ps1"
        if((Get-PotMenuPath) -ne "$menu\PotTrace 播放统计.lnk"){throw 'Test menu not private'}
        $oldLocal=$env:LOCALAPPDATA
        try {
            $env:LOCALAPPDATA=$caseRoot
            $argsForSetup=@{Action='Install';PotPlayerPath=$player;Language='en-US'}
            $record="$player\Extension\Playback\Statistics\pottrace-install.json"
            $shell=New-Object -ComObject WScript.Shell
            $path="$menu\PotTrace 播放统计.lnk"
            & "$package\QuickSetup.ps1" @argsForSetup
            $link=$shell.CreateShortcut($path)
            $link.Hotkey | Should Be ''
            $target=$link.TargetPath
            $link.TargetPath="$player\other.exe"
            $link.Hotkey='Ctrl+Shift+F7'
            $link.Save()
            {& "$package\Install.ps1" -PotPlayerPath $player} | Should Throw
            $shell.CreateShortcut($path).Hotkey | Should Not Be ''
            $link.TargetPath=$target
            $link.Save()
            $manifest=Get-Content "$package\manifest.json" -Raw | ConvertFrom-Json
            $manifest.Version='0.2.0'
            $manifest | ConvertTo-Json -Depth 4 | Set-Content "$package\manifest.json"
            & "$package\QuickSetup.ps1" @argsForSetup
            $shell.CreateShortcut($path).Hotkey | Should Be ''
            $saved=Get-Content $record -Raw -Encoding UTF8 | ConvertFrom-Json
            $saved.PSObject.Properties.Name -contains 'ShortcutHotkey' | Should Be $false
            [BitConverter]::ToUInt16([IO.File]::ReadAllBytes($path),64) | Should Be 0
            [IO.File]::Delete($path)
            & "$package\Install.ps1" -PotPlayerPath $player
            $shell.CreateShortcut($path).Hotkey | Should Be ''
            & "$package\Uninstall.ps1" -PotPlayerPath $player
            Test-Path -LiteralPath $path | Should Be $false
        }finally{$env:LOCALAPPDATA=$oldLocal}
    }
    It 'detects an older package before overwriting a newer version' {
        $installer=Join-Path $repo 'packaging\Install.ps1'
        $options=@{PotPlayerPath=$player;PackagePath=$package;InstallRoot=$install;DataRoot=$data}
        $path=Join-Path $package 'manifest.json'
        $manifest=Get-Content $path -Raw | ConvertFrom-Json
        $manifest.Version='0.3.10'
        $manifest | ConvertTo-Json -Depth 4 | Set-Content $path
        & $installer @options
        $manifest.Version='0.3.9'
        $manifest | ConvertTo-Json -Depth 4 | Set-Content $path
        {& $installer @options} | Should Throw
        $state=Get-Content "$player\Extension\Playback\Statistics\pottrace-install.json" -Raw -Encoding UTF8 | ConvertFrom-Json
        $state.Version | Should Be '0.3.10'
    }
    It 'rejects an unknown product instead of silently installing it' {
        $path=Join-Path $package 'manifest.json'
        $manifest=Get-Content $path -Raw | ConvertFrom-Json
        $manifest | Add-Member NoteProperty Product 'Unknown'
        $manifest | ConvertTo-Json -Depth 4 | Set-Content $path
        { & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data } | Should Throw
        Test-Path $install | Should Be $false
    }
    It 'rejects an unknown edition without creating an installation' {
        $path=Join-Path $package 'manifest.json'
        $manifest=Get-Content $path -Raw | ConvertFrom-Json
        $manifest | Add-Member NoteProperty Edition 'Unexpected'
        $manifest | ConvertTo-Json -Depth 4 | Set-Content $path
        { & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data } | Should Throw
        Test-Path $install | Should Be $false
    }
    It 'keeps a working installation intact if Lite cannot start its desktop runtime' {
        $installer=Join-Path $repo 'packaging\Install.ps1'
        & $installer -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $record=Join-Path $player 'Extension\Playback\Statistics\pottrace-install.json'
        $before=(Get-FileHash $record).Hash
        $path=Join-Path $package 'manifest.json'
        $manifest=Get-Content $path -Raw | ConvertFrom-Json
        $manifest | Add-Member NoteProperty Edition 'Lite'
        foreach($name in 'PotTrace.dll','PotTrace.runtimeconfig.json','PotTrace.deps.json'){
            $file=Join-Path $package "app\$name"
            Set-Content $file '{}'
            $manifest.Files+=@{Path="app/$name";Sha256=(Get-FileHash $file).Hash}
        }
        # The fixture is not an executable. Starting the runtime probe must fail closed.
        $manifest | ConvertTo-Json -Depth 4 | Set-Content $path
        $failure=$null
        try{& $installer -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data}catch{$failure=$_.Exception.Message}
        $failure | Should Match 'Lite'
        $failure | Should Match 'Win32 (193|216)\b'
        $failure | Should Not Match 'Desktop Runtime x64'
        (Get-FileHash $record).Hash | Should Be $before
        Get-Content (Join-Path $data 'pottrace.db') | Should Be 'user history'
    }
    It 'installs owned files and preserves unrelated files and history' {
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        Test-Path (Join-Path $player 'Extension\Playback\Statistics\PotTrace.Bridge.dll') | Should Be $true
        Get-Content (Join-Path $player 'user-file.txt') | Should Be 'keep'
        Get-Content (Join-Path $data 'pottrace.db') | Should Be 'user history'
    }
    It 'upgrades without resetting settings and uninstalls only owned files' {
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        Set-Content (Join-Path $data 'settings.json') '{"RecordingPaused":true}'
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        Get-Content (Join-Path $data 'settings.json') | Should Be '{"RecordingPaused":true}'
        Test-Path (Join-Path $player 'Extension\Playback\Statistics\PotTrace.Bridge.dll') | Should Be $true
        & (Join-Path $repo 'packaging\Uninstall.ps1') -PotPlayerPath $player
        Test-Path (Join-Path $player 'Extension\Playback\Statistics\PotTrace.Bridge.dll') | Should Be $false
        Get-Content (Join-Path $data 'pottrace.db') | Should Be 'user history'
        Get-Content (Join-Path $player 'user-file.txt') | Should Be 'keep'
    }
    It 'restores the preview configuration and removes AX if collector upgrade fails after INI edit' {
        $installer=Join-Path $repo 'packaging\Install.ps1'
        & $installer -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $pluginDir=Join-Path $player 'Extension\Playback\Statistics'
        $registration=Get-Item (Join-Path $pluginDir 'pottrace-install.json')
        $bridgeIni=Get-Content (Join-Path $pluginDir 'pottrace-bridge.ini') -Raw
        $ini=Join-Path $player 'PotPlayerMini64.ini'
        Set-Content $ini "[Settings]`r`nVolume=42" -Encoding Unicode
        $iniHash=(Get-FileHash $ini).Hash
        $ax=Join-Path $package 'plugin\PotTrace.Collector.ax'
        Set-Content $ax 'fixture'
        $manifest=Get-Content (Join-Path $package manifest.json) -Raw | ConvertFrom-Json
        $manifest | Add-Member NoteProperty CaptureBackend DirectShow
        $manifest.Files+=@{Path='plugin/PotTrace.Collector.ax';Sha256=(Get-FileHash $ax).Hash}
        $manifest | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $package manifest.json)
        # Use inert x64 PE fixtures to exercise the real metadata and hash checks.
        $source=Join-Path $player 'fixture.cs'
        Set-Content $source 'using System.Reflection;[assembly:AssemblyProduct("PotPlayer")][assembly:AssemblyFileVersion("1.7.24001.0")] class Fixture { static void Main(){} }'
        $compiler="$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
        & $compiler /nologo /target:library /platform:x64 "/out:$player\PotPlayer64.dll" $source
        $LASTEXITCODE | Should Be 0
        & $compiler /nologo /target:exe /platform:x64 "/out:$player\PotPlayerMini64.exe" $source
        $LASTEXITCODE | Should Be 0
        $registration.IsReadOnly=$true
        try{
            $failure=$null
            try{& $installer -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data}catch{$failure=$_.Exception.ToString()}
            $failure | Should Match 'pottrace-install\.json'
            (Get-FileHash $ini).Hash | Should Be $iniHash
            Get-Content (Join-Path $pluginDir 'pottrace-bridge.ini') -Raw | Should Be $bridgeIni
            Test-Path (Join-Path $pluginDir 'PotTrace.Collector.ax') | Should Be $false
            Test-Path (Join-Path $pluginDir 'pottrace-collector.ini') | Should Be $false
        }finally{$registration.IsReadOnly=$false}
    }
    It 'rejects a changed package before writing any plugin file' {
        Add-Content (Join-Path $package 'plugin\PotTrace.Bridge.dll') 'tampered'
        $failure=$null
        try { & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data } catch { $failure=$_.Exception.Message }
        $failure | Should Match '校验失败'
        Test-Path (Join-Path $player 'Extension\Playback\Statistics\PotTrace.Bridge.dll') | Should Be $false
    }
    It 'checks the reviewed registration and data again in the PotPlayer uninstall worker' {
        . "$repo\packaging\Components.ps1"
        $data=Join-Path $caseRoot 'Reviewed'
        & "$repo\packaging\Install.ps1" -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $record="$player\Extension\Playback\Statistics\pottrace-install.json"
        $state=[IO.File]::ReadAllText($record)|ConvertFrom-Json
        $approval=(Get-SetupCleanupPreview $data (Get-PotCleanupOwner $player $state) -Registration (Get-FileHash -LiteralPath $record).Hash).Cleanup
        $approval | Should Not BeNullOrEmpty
        [IO.File]::WriteAllText("$data\pottrace.db",'added later')
        {& "$repo\packaging\Uninstall.ps1" -PotPlayerPath $player -RemoveHistory -CleanupApproval $approval}|Should Throw 'Review again'
        [IO.File]::ReadAllText("$data\pottrace.db") | Should Be 'added later'
        [IO.File]::Delete("$data\pottrace.db")
        [IO.File]::AppendAllText($record,' ')
        {& "$repo\packaging\Uninstall.ps1" -PotPlayerPath $player -RemoveHistory -CleanupApproval $approval}|Should Throw 'Review again'
        Test-Path -LiteralPath $record | Should Be $true
    }
    It 'refuses cleanup when data predates this installation' {
        & "$repo\packaging\Install.ps1" -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        { & "$repo\packaging\Uninstall.ps1" -PotPlayerPath $player -RemoveHistory } | Should Throw
        Get-Content "$data\pottrace.db" | Should Be 'user history'
    }
    It 'keeps recovery-like files without a verified receipt even when removal is explicit' {
        $data=Join-Path $caseRoot 'New Data'
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $recovery=Join-Path $data ('pottrace.db.before-restore-'+[Guid]::NewGuid().ToString('N'))
        Set-Content $recovery 'personal recovery'
        Set-Content "$data\pottrace.db" 'disposable'
        $migration=Join-Path $data ('pottrace.db.before-v2-'+[Guid]::NewGuid().ToString('N'))
        Set-Content $migration 'owned migration backup'
        $unrelated=Join-Path $data 'pottrace.db.before-restore-my-notes.txt'
        Set-Content $unrelated 'keep'
        & (Join-Path $repo 'packaging\Uninstall.ps1') -PotPlayerPath $player -RemoveHistory
        Test-Path "$data\pottrace.db" | Should Be $false
        Test-Path $recovery | Should Be $true
        Test-Path $migration | Should Be $true
        Get-Content $unrelated | Should Be 'keep'
    }
    It 'rolls back an upgrade when a plugin file is read-only' {
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $bridge=Join-Path $player 'Extension\Playback\Statistics\PotTrace.Bridge.dll'
        $config=Join-Path $player 'Extension\Playback\Statistics\pottrace-bridge.ini'
        $before=Get-Content $config -Raw
        (Get-Item $bridge).IsReadOnly=$true
        try {
            $failure=$null
            try { & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data } catch { $failure=$_.Exception.Message }
            [bool]$failure | Should Be $true
            (Get-Content $config -Raw) | Should Be $before
            @(Get-ChildItem (Join-Path $install 'versions') -Filter PotTrace.exe -File -Recurse).Count | Should Be 1
        } finally { (Get-Item $bridge).IsReadOnly=$false }
    }
}

Describe 'DirectShow private filter configuration' {
    . (Join-Path $repo 'packaging\CollectorConfig.ps1')
    $ax='D:\隔离 播放器\PotTrace.Collector.ax'
    It 'installs registry filters with typed values and refuses to remove changed entries' {
        $testKey='Software\PotTrace-FilterTest-'+[guid]::NewGuid().ToString('N')
        $owner=[Microsoft.Win32.Registry]::CurrentUser
        $tempKey=$owner.CreateSubKey($testKey)
        try {
            New-RegistryCollectorList $tempKey $ax
            Assert-RegistryCollectorList $tempKey $ax
            {New-RegistryCollectorList $tempKey $ax} | Should Throw
            $tempEntry=$tempKey.OpenSubKey('Override\0000',$true)
            try {
                $tempEntry.SetValue('Name','changed')
                {Remove-RegistryCollectorList $tempKey $ax} | Should Throw
                $tempEntry.SetValue('Name','PotTrace Collector')
            }finally{$tempEntry.Dispose()}
            $tempList=$tempKey.OpenSubKey('Override',$true)
            try{$tempList.DeleteSubKey('0001')}finally{$tempList.Dispose()}
            Remove-RegistryCollectorList $tempKey $ax
            $tempKey.SubKeyCount | Should Be 0
            New-RegistryCollectorList $tempKey $ax $true
            Assert-RegistryCollectorList $tempKey $ax $true
            {Remove-RegistryCollectorList $tempKey $ax} | Should Throw
            $tempList=$tempKey.OpenSubKey('Override',$true)
            try{$tempList.DeleteSubKey('0002')}finally{$tempList.Dispose()}
            Remove-RegistryCollectorList $tempKey $ax $true
            $tempKey.SubKeyCount | Should Be 0
        }finally{$tempKey.Dispose();$owner.DeleteSubKeyTree($testKey)}
    }
    It 'classifies third party lists without editing them, including duplicate paths and absent terminators' {
        $testKey='Software\PotTrace-LayoutTest-'+[guid]::NewGuid().ToString('N')
        $owner=[Microsoft.Win32.Registry]::CurrentUser
        $tempKey=$owner.CreateSubKey($testKey)
        try {
            (Get-RegistryFilterLayout $tempKey $ax) | Should Be Absent
            $other=$tempKey.CreateSubKey('Override\0000')
            $other.SetValue('Type',1)
            $other.SetValue('Custom','kept')
            (Get-RegistryFilterLayout $tempKey $ax) | Should Be Existing
            $end=$tempKey.CreateSubKey('Override\0001')
            $end.SetValue('Type',-2)
            (Get-RegistryFilterLayout $tempKey $ax) | Should Be Terminated
            $other.SetValue('Path',$ax)
            (Get-RegistryFilterLayout $tempKey $ax) | Should Be Duplicate
            $other.DeleteValue('Path')
            $end.SetValue('Type','-2')
            (Get-RegistryFilterLayout $tempKey $ax) | Should Be Invalid
            $other.GetValue('Custom')|Should Be kept
        }finally{if($end){$end.Dispose()};if($other){$other.Dispose()};$tempKey.Dispose();$owner.DeleteSubKeyTree($testKey)}
    }
    It 'rejects an existing INI registration with the same path and a different CLSID' {
        $before="[Override\0000]`nType=1`nPath=$ax`n[Override\0001]`nType=-2`n"
        {Add-CollectorOverride $before $ax}|Should Throw
    }
    It 'restores existing numbered filters and preserves unrelated settings changes' {
        $before="[Settings]`r`nVolume=30`r`n[Override\0000]`r`nType=1`r`nName=Existing`r`n[Override\0001]`r`nType=-2`r`n[Other]`r`nKey=value`r`n"
        $installed=Add-CollectorOverride $before $ax
        (Remove-CollectorOverride ($installed.Replace('Volume=30','Volume=40')) $ax $true) | Should Be ($before.Replace('Volume=30','Volume=40'))
        $studio=Add-CollectorOverride $before $ax $true
        $studio | Should Match 'PotTrace Studio Feed'
        (Remove-CollectorOverride $studio $ax $true $true) | Should Be $before
        {Remove-CollectorOverride $studio $ax $true} | Should Throw
        {Remove-CollectorOverride ($studio.Replace('Studio Feed','Changed')) $ax $true $true} | Should Throw
        {Remove-CollectorOverride ($studio.Replace('PotTrace Collector','Changed')) $ax $true $true} | Should Throw
    }
    It 'does not remove an externally modified collector or accept duplicate registration' {
        $installed=Add-CollectorOverride "[Settings]`n" $ax
        {Remove-CollectorOverride ($installed.Replace('Disabled=0','Disabled=1')) $ax $false} | Should Throw
        {Add-CollectorOverride $installed $ax} | Should Throw
    }
    It 'requires an existing supported INI and refuses an unnumbered override section' {
        {Read-PlayerIni (Join-Path $TestDrive 'not-present.ini')} | Should Throw
        {Add-CollectorOverride "[Override\Custom]`nType=-2`n" $ax} | Should Throw
    }
}

Describe 'Setup language' {
    . "$repo\packaging\Components.ps1"

    It 'checks the active PotPlayer host and bridge against the package after installation' {
        $app=Join-Path $TestDrive 'host'
        $plugin=Join-Path $TestDrive 'plugin'
        [void][IO.Directory]::CreateDirectory($app)
        [void][IO.Directory]::CreateDirectory($plugin)
        $file=Join-Path $app 'PotTrace.dll'
        [IO.File]::WriteAllText($file,'application')
        $state=@{ActiveDirectory=$app;Components=@('Core')}
        $manifest=@{Files=@(@{Path='app/PotTrace.dll';Sha256=(Get-FileHash $file).Hash})}
        Assert-PlayerPayload $state $plugin $manifest
        [IO.File]::WriteAllText($file,'changed')
        {Assert-PlayerPayload $state $plugin $manifest} | Should Throw
    }

    It 'covers setup captions and keeps all formatting placeholders' {
        $catalog=Get-Content -LiteralPath "$repo\packaging\Setup.en-US.json" -Raw -Encoding UTF8 | ConvertFrom-Json
        foreach($entry in $catalog.PSObject.Properties){
            $expected=[regex]::Matches($entry.Name,'\{\d+\}').Value | Sort-Object
            $actual=[regex]::Matches($entry.Value,'\{\d+\}').Value | Sort-Object
            ($actual -join ',') | Should Be ($expected -join ',')
        }
        $layout=[xml][IO.File]::ReadAllText("$repo\packaging\Manager.xaml")
        foreach($node in $layout.SelectNodes('//*[@Name] | /*')){
            foreach($property in 'Title','Header','Text','Content'){
                $key=$node.GetAttribute($property)
                if($key -match '[一-龥]'){$catalog.$key | Should Not BeNullOrEmpty}
            }
        }
    }

    It 'translates version plans and retains diagnostic IDs and user data' {
        try {
            Set-SetupLanguage 'en-US'
            $plan=Get-InstallVersionPlan '0.3.2' @{Version='0.3.1'}
            $plan.Message | Should Be 'Upgrade PotTrace v0.3.1 → v0.3.2'
            $plan.Action | Should Be 'Upgrade'
            (Get-SetupText '不支持重定向路径 {0}' '设置 {1}') | Should Be 'Redirected path is not supported: 设置 {1}'
            (Get-SetupFailure Install ([Exception]::new('Filter rollback failed'))).Id | Should Be 'Setup.Recovery'
        } finally { Set-SetupLanguage 'zh-CN' }
        (Get-InstallVersionPlan '0.3.2' @{Version='0.3.1'}).Message | Should Match '升级'
    }
}

Describe 'Desktop runtime diagnostics' {
    . "$repo\packaging\Components.ps1"
    $stub="$TestDrive\private-name"
    [void][IO.Directory]::CreateDirectory($stub)
    # Exercise real process exit codes and the watchdog without a dependency on .NET 10.
    [IO.File]::WriteAllText("$stub\test.cs", @"
using System;
using System.IO;
class Probe {
    static int Main(string[] args) {
        if (args.Length != 1 || args[0] != "--check-runtime" ||
            Environment.GetEnvironmentVariable("DOTNET_DISABLE_GUI_ERRORS") != "1") return 11;
        string mode = File.ReadAllText("mode.txt").Trim();
        if (mode == "sleep") System.Threading.Thread.Sleep(30000);
        if (mode == "cet" || mode == "other-clr") {
            Console.Error.WriteLine(@"C:\private-name\secret.mp4");
            Console.Error.WriteLine(mode == "cet" ? "Your Windows doesn't fully support CET. Please install all available Windows updates." : "Internal CLR error.");
            Console.Error.WriteLine(new string('x', 131072));
            return unchecked((int)0x80131506);
        }
        return int.Parse(mode);
    }
}
"@)
    & "$env:windir\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe "/out:$stub\PotTrace.exe" "$stub\test.cs"
    if($LASTEXITCODE){throw 'Failed to compile runtime fixture'}

    It 'distinguishes a Win32 start failure from a nonzero exit and redacts the path' {
        $folder="$stub\missing-host"
        [void][IO.Directory]::CreateDirectory($folder)
        $check=Get-DesktopRuntimeCheck $folder Full
        $check.Status | Should Be 'Fail'
        $check.Probe.Stage | Should Be 'Start'
        $check.Probe.CodeKind | Should Be 'Win32'
        $check.Probe.Code | Should Be 2
        $check.Message | Should Match 'Win32 2\b'
        ($check|ConvertTo-Json -Depth 4) | Should Not Match 'private-name|missing-host|Desktop Runtime x64'
    }

    It 'records normal startup and preserves signed exit codes in the exported report' {
        [IO.File]::WriteAllText("$stub\mode.txt",'0')
        $pass=Get-DesktopRuntimeCheck $stub Full
        $pass.Status | Should Be 'Pass'
        $pass.Probe.Code | Should Be 0
        [IO.File]::WriteAllText("$stub\mode.txt",'-1073741515')
        $failure=Get-DesktopRuntimeCheck $stub Full
        $failure.Status | Should Be 'Fail'
        $failure.Message | Should Match '0xC0000135'
        $failure.Advice | Should Match 'DLL'
        $path="$TestDrive\report.json"
        Export-CompatibilityReport ([pscustomobject]@{Checks=@($failure)}) $path
        $json=[IO.File]::ReadAllText($path)
        $json | Should Not Match 'private-name|mode\.txt|重新解压|Desktop Runtime x64'
        $probe=($json|ConvertFrom-Json).Checks[0].Probe
        $probe.Stage | Should Be 'Exit'
        $probe.CodeKind | Should Be 'ExitCode'
        $probe.Code | Should Be -1073741515
        $probe.HexCode | Should Be '0xC0000135'
        $probe.ElapsedMs | Should BeGreaterThan 0
        $probe.TimeoutMs | Should Be 15000
    }

    It 'probes a verified Full package only after all hashes pass' {
        $stage="$TestDrive\staging"
        [void][IO.Directory]::CreateDirectory("$stage\app")
        foreach($file in 'Environment.ps1','CommonDiagnostics.ps1','Maintenance.ps1','Compatibility.ps1'){
            Copy-Item -LiteralPath "$repo\packaging\$file" -Destination $stage
        }
        . "$stage\Compatibility.ps1"
        Copy-Item -LiteralPath "$stub\PotTrace.exe" -Destination "$stage\app"
        [IO.File]::WriteAllText("$stage\app\mode.txt",'42')
        foreach($file in 'PotTrace.dll','PotTrace.deps.json','PotTrace.runtimeconfig.json'){
            [IO.File]::WriteAllText("$stage\app\$file",'fixture')
        }
        $files=Get-ChildItem "$stage\app" -File | ForEach-Object {
            [pscustomobject]@{Path="app/$($_.Name)";Sha256=(Get-FileHash -LiteralPath $_.FullName).Hash}
        }
        $manifest=[pscustomobject]@{Edition='Full';Files=@($files)}
        $checks=[Collections.Generic.List[object]]::new()
        Test-PlayerBundle $manifest
        ($checks.Id -join ',') | Should Be 'Bundle,Runtime'
        $checks[0].Status | Should Be 'Pass'
        $checks[1].Status | Should Be 'Fail'
        $checks[1].Probe.Code | Should Be 42
        $checks.Clear()
        [IO.File]::WriteAllText("$stage\app\mode.txt",'0')
        Test-PlayerBundle $manifest
        ($checks.Id -join ',') | Should Be 'Bundle'
        $checks[0].Status | Should Be 'Fail'
    }

    It 'requires the CLR diagnostic before attributing 0x80131506 to Windows CET support' {
        [IO.File]::WriteAllText("$stub\mode.txt",'other-clr')
        $other=Get-DesktopRuntimeCheck $stub Full
        $other.Probe.HexCode | Should Be '0x80131506'
        ($other|ConvertTo-Json -Depth 4) | Should Not Match 'CET|secret\.mp4|private-name'

        [IO.File]::WriteAllText("$stub\mode.txt",'cet')
        try{
            foreach($language in 'zh-CN','en-US'){
                Set-SetupLanguage $language
                $check=Get-DesktopRuntimeCheck $stub Full
                $check.Status | Should Be 'Fail'
                $check.Probe.Cause | Should Be 'WindowsCET'
                $check.Probe.HexCode | Should Be '0x80131506'
                $check.Advice | Should Match 'CET'
                $check.Advice | Should Match '更新|update'
                $json=$check | ConvertTo-Json -Depth 4
                $json | Should Not Match 'secret\.mp4|private-name|xxxxxxxx|fully support CET|Desktop Runtime x64'
                if($language -eq 'en-US'){$json | Should Not Match '[一-龥]'}
            }
        }finally{Set-SetupLanguage zh-CN}
    }

    It 'distinguishes timeouts from return codes and stops the test child' {
        [IO.File]::WriteAllText("$stub\mode.txt",'sleep')
        $check=Get-DesktopRuntimeCheck $stub Full -TimeoutMs 200
        $check.Status | Should Be 'Fail'
        $check.Probe.Stage | Should Be 'Timeout'
        $check.Probe.Code | Should BeNullOrEmpty
        $check.Message | Should Match '超时.*200'
        @(Get-Process -Name PotTrace -ErrorAction SilentlyContinue | Where-Object Path -eq "$stub\PotTrace.exe").Count | Should Be 0
    }

    It 'localizes .NET host guidance by edition and keeps setup failures actionable' {
        try{
            Set-SetupLanguage en-US
            [IO.File]::WriteAllText("$stub\mode.txt",'-2147450730')
            $lite=Get-DesktopRuntimeCheck $stub Lite
            $lite.Message | Should Match '0x80008096'
            $lite.Advice | Should Match 'Desktop Runtime x64.*Full'
            $full=Get-DesktopRuntimeCheck $stub Full
            $full.Advice | Should Not Match 'Desktop Runtime x64'
            ($full.Message+$full.Advice+$lite.Message+$lite.Advice) | Should Not Match '[一-龥]'
            [IO.File]::WriteAllText("$stub\mode.txt",'42')
            $failure=$null
            try {Assert-DesktopRuntime $stub Full} catch {$failure=Get-SetupFailure Install $_.Exception}
            $failure.Id | Should Be 'Setup.Runtime'
            $failure.Message | Should Match '0x0000002A'
            $failure.Probe.Code | Should Be 42
            $failure.Advice | Should Match 'Event Viewer'
            ($failure|ConvertTo-Json -Depth 4) | Should Not Match 'private-name|[一-龥]'
        }finally{Set-SetupLanguage zh-CN}
    }
}
