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
        foreach($relative in @('packaging\Install.ps1','packaging\Uninstall.ps1','packaging\Components.ps1','packaging\Environment.ps1','packaging\Compatibility.ps1','packaging\RendererRepair.ps1','packaging\Manager.ps1','packaging\QuickSetup.ps1','packaging\Rollback.ps1','scripts\publish.ps1','packaging\PackageResources.ps1','packaging\mpv\Install.ps1','packaging\mpv\Manage.ps1','packaging\mpv\MpvMaintenance.ps1','scripts\publish-mpv.ps1')) {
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
Describe 'PotTrace package version check' {
    . "$repo\packaging\Components.ps1"
    It 'distinguishes first install, upgrade, reinstall and downgrade' {
        (Get-InstallVersionPlan '0.3.1' $null).Action | Should Be 'Install'
        (Get-InstallVersionPlan '0.3.10' @{Version='0.3.9'}).Action | Should Be 'Upgrade'
        (Get-InstallVersionPlan '0.3.1' @{Version='0.3.1';Product='Studio'}).Action | Should Be 'Same'
        (Get-InstallVersionPlan '0.3.2-compat.2' @{Version='0.3.2-compat.10'}).Action | Should Be 'Downgrade'
        (Get-InstallVersionPlan '0.3.2-rc.1' @{Version='0.3.2'}).Action | Should Be 'Downgrade'
    }
    It 'keeps malformed registration data out of diagnostics' {
        $plan=Get-InstallVersionPlan '0.3.1' @{Version='C:\private\secret'}
        $plan.Action | Should Be 'Unknown'
        ($plan | ConvertTo-Json) | Should Not Match 'secret'
        (Get-InstallVersionPlan '0.3.1-' $null).Action | Should Be 'Invalid'
    }
}
Describe 'Start menu hotkeys' {
    . "$repo\packaging\Components.ps1"
    . "$repo\packaging\mpv\MpvMaintenance.ps1"
    It 'accepts Windows shortcut combinations and rejects invalid or repeated modifiers' {
        ConvertTo-ShortcutHotkey ' alt + CTRL + shift + f11 ' | Should Be 'Ctrl+Alt+Shift+F11'
        ConvertTo-ShortcutHotkey 'shift+ctrl+0' | Should Be 'Ctrl+Shift+0'
        ConvertTo-ShortcutHotkey 'none' | Should Be ''
        foreach($invalid in 'A','Ctrl+H','Ctrl+Alt+','Win+Shift+K','Ctrl+Alt+F12','Ctrl+Alt+F0','Alt+Alt+K','Alt+Ctrl+Shift+Shift+K','Ctrl++Alt+K','Ctrl+Alt+Delete'){
            {ConvertTo-ShortcutHotkey $invalid} | Should Throw
        }
    }
    It 'edits, clears and resets both hotkeys without displaying a window' {
        Add-Type -AssemblyName PresentationFramework
        foreach($mpv in $true,$false){
            $window=[Windows.Markup.XamlReader]::Parse([IO.File]::ReadAllText("$repo\packaging\Manager.xaml"))
            try {
                Initialize-ShortcutEditor $window -Mpv:$mpv
                $field=$window.FindName('ShortcutHotkey')
                $expected=if($mpv){'Ctrl+Alt+Shift+P'}else{'Ctrl+Alt+Shift+H'}
                $field.Text | Should Be $expected
                $field.Text='Ctrl+Alt+K'
                $window.FindName('ClearHotkey').RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
                $field.Text | Should Be ''
                $window.FindName('ResetHotkey').RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
                $field.Text | Should Be $expected
            }finally{$window.Close()}
        }
    }
    It 'round trips an owned mpv link and protects other copies' {
        function Get-MpvOwner { @{Id='test-copy'} }
        function Get-MpvText($Chinese,$English){$English}
        $folder=Join-Path $TestDrive 'links'
        [void][IO.Directory]::CreateDirectory($folder)
        $path=Get-MpvLink $folder
        $shell=New-Object -ComObject WScript.Shell
        Set-MpvShortcut $TestDrive $true $folder
        Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Alt+Shift+P'
        Set-MpvShortcut $TestDrive $true $folder -ShortcutHotkey 'Alt+Shift+K'
        Set-MpvShortcut $TestDrive $true $folder
        Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Alt+Shift+K'
        {Set-MpvShortcut $TestDrive $true $folder -ShortcutHotkey 'Ctrl++K'} | Should Throw
        {Set-MpvShortcut "$TestDrive\other" $true $folder -ShortcutHotkey Default} | Should Throw
        Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Alt+Shift+K'
        Set-MpvShortcut $TestDrive $true $folder -ShortcutHotkey None
        Set-MpvShortcut $TestDrive $true $folder
        [BitConverter]::ToUInt16([IO.File]::ReadAllBytes($path),64) | Should Be 0
        Set-MpvShortcut $TestDrive $true $folder -ShortcutHotkey Default
        Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Alt+Shift+P'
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
    It 'preserves a custom Start menu hotkey during upgrade and repair in a private menu' {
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
            $output=& "$package\QuickSetup.ps1" @argsForSetup -ShortcutHotkey 'alt+ctrl+k'
            ($output -join ' ') | Should Match 'Press Ctrl\+Alt\+K'
            $before=(Get-FileHash $record).Hash
            {& "$package\QuickSetup.ps1" @argsForSetup -ShortcutHotkey 'ctrl+ctrl+k'} | Should Throw
            (Get-FileHash $record).Hash | Should Be $before
            $active=(Get-Content $record -Raw -Encoding UTF8 | ConvertFrom-Json).ActiveDirectory
            & "$package\QuickSetup.ps1" -PotPlayerPath $player -Action Shortcut -ShortcutHotkey 'Alt+Ctrl+4'
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Alt+4'
            $saved=Get-Content $record -Raw -Encoding UTF8 | ConvertFrom-Json
            $saved.ActiveDirectory | Should Be $active
            $saved.ShortcutHotkey | Should Be 'Ctrl+Alt+4'
            {& "$package\QuickSetup.ps1" -PotPlayerPath $player -Action Shortcut} | Should Throw
            $link=$shell.CreateShortcut($path)
            $link.TargetPath="$player\other.exe"
            $link.Save()
            {& "$package\QuickSetup.ps1" -PotPlayerPath $player -Action Shortcut -ShortcutHotkey None} | Should Throw
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Alt+4'
            $link.TargetPath="$active\PotTrace.exe"
            $link.Save()
            $link=$shell.CreateShortcut($path)
            $link.Hotkey='Ctrl+Shift+F7'
            $link.Save()
            $manifest=Get-Content "$package\manifest.json" -Raw | ConvertFrom-Json
            $manifest.Version='0.2.0'
            $manifest | ConvertTo-Json -Depth 4 | Set-Content "$package\manifest.json"
            & "$package\QuickSetup.ps1" @argsForSetup
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Shift+F7'
            [IO.File]::Delete($path)
            & "$package\Install.ps1" -PotPlayerPath $player
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Shift+F7'
            $output=& "$package\QuickSetup.ps1" @argsForSetup -ShortcutHotkey None
            ($output -join ' ') | Should Not Match 'Press Ctrl'
            [BitConverter]::ToUInt16([IO.File]::ReadAllBytes($path),64) | Should Be 0
            & "$package\QuickSetup.ps1" @argsForSetup
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be ''
            & "$package\QuickSetup.ps1" @argsForSetup -ShortcutHotkey Default
            Get-ShortcutHotkey ($shell.CreateShortcut($path)) | Should Be 'Ctrl+Alt+Shift+H'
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
        $result=& $installer @options 3>&1
        ($result -join ' ') | Should Match '降级.*0\.3\.10.*0\.3\.9'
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
        $failure | Should Match 'Full'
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
    It 'removes owned recovery copies only when history removal is explicit' {
        & (Join-Path $repo 'packaging\Install.ps1') -PotPlayerPath $player -PackagePath $package -InstallRoot $install -DataRoot $data
        $recovery=Join-Path $data ('pottrace.db.before-restore-'+[Guid]::NewGuid().ToString('N'))
        Set-Content $recovery 'owned recovery'
        $migration=Join-Path $data ('pottrace.db.before-v2-'+[Guid]::NewGuid().ToString('N'))
        Set-Content $migration 'owned migration backup'
        $unrelated=Join-Path $data 'pottrace.db.before-restore-my-notes.txt'
        Set-Content $unrelated 'keep'
        & (Join-Path $repo 'packaging\Uninstall.ps1') -PotPlayerPath $player -RemoveHistory
        Test-Path $recovery | Should Be $false
        Test-Path $migration | Should Be $false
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
        }finally{$tempKey.Dispose();$owner.DeleteSubKeyTree($testKey)}
    }
    It 'restores existing numbered filters and preserves unrelated settings changes' {
        $before="[Settings]`r`nVolume=30`r`n[Override\0000]`r`nType=1`r`nName=Existing`r`n[Override\0001]`r`nType=-2`r`n[Other]`r`nKey=value`r`n"
        $installed=Add-CollectorOverride $before $ax
        (Remove-CollectorOverride ($installed.Replace('Volume=30','Volume=40')) $ax $true) | Should Be ($before.Replace('Volume=30','Volume=40'))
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
