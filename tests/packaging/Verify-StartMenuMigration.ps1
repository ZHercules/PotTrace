# Exercise two real DirectShow packages. Both script copies resolve their
# Programs folder to the same private directory before either installer runs.
param([Parameter(Mandatory)][string]$Previous,[Parameter(Mandatory)][string]$Package,
      [Parameter(Mandatory)][string]$PlayerDirectory)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$root=Join-Path $repo ('out\menu-check-'+[guid]::NewGuid().ToString('N'))
$menu="$root\links"
$player="$root\player"
$linkPath="$menu\PotTrace 播放统计.lnk"
$null=New-Item -ItemType Directory -Path $root,$player,$menu
foreach($name in 'PotPlayerMini64.exe','PotPlayer64.dll'){
    Copy-Item -LiteralPath "$PlayerDirectory\$name" -Destination $player
}
Set-Content -LiteralPath "$player\PotPlayerMini64.ini" -Encoding Unicode -Value '[Settings]','VideoRen2=15','[PotTraceFixture]','Isolated=1'
function Stage-MenuInstaller([string]$Bundle,[string]$Name){
    $source=(Resolve-Path -LiteralPath $Bundle).Path
    $path="$root\$Name"
    $null=New-Item -ItemType Directory -Path $path
    Copy-Item -Path "$source\*.ps1","$source\*.cs","$source\Setup.en-US.json" -Destination $path
    # Legacy packages also resolve Programs directly in Install and Uninstall.
    foreach($file in Get-ChildItem -LiteralPath $path -Filter '*.ps1' -File){
        $text=[IO.File]::ReadAllText($file.FullName)
        $redirect=$text.Replace("[Environment]::GetFolderPath('Programs')",'(Join-Path (Split-Path $PSScriptRoot) "links")')
        if($text -cne $redirect){[IO.File]::WriteAllText($file.FullName,$redirect,[Text.Encoding]::UTF8)}
    }
    . "$path\Components.ps1"
    $paths=Get-ActivationPaths $player "$root\program" $false $true
    if($paths['menu.lnk'] -ne $linkPath){throw 'Not a private test menu'}
    if($Name -eq 'fault'){
        # Fault only this disposable script, after plugin, profile and shortcut changes.
        $script=[IO.File]::ReadAllText("$path\Install.ps1")
        $script=$script.Replace('Set-SetupStep $setupChange Verify','throw "Injected verification failure"')
        [IO.File]::WriteAllText("$path\Install.ps1",$script,[Text.Encoding]::UTF8)
    }
    & "$path\Install.ps1" -PackagePath $source -PotPlayerPath $player -InstallRoot "$root\program" -DataRoot "$root\data" -QuickShortcut
}
function Read-TestLink {
    $shell=New-Object -ComObject WScript.Shell
    $link=$shell.CreateShortcut($linkPath)
    if(!$link.TargetPath.StartsWith("$root\program\versions\",[StringComparison]::OrdinalIgnoreCase)){throw 'Unexpected link target'}
    return $link
}
Stage-MenuInstaller $Previous 'old'
$first=(Read-TestLink).TargetPath
Stage-MenuInstaller $Previous 'old-repaired'
$registration="$player\Extension\Playback\Statistics\pottrace-install.json"
$prior=[IO.File]::ReadAllText($registration)|ConvertFrom-Json
if(!$prior.Rollback -or !$prior.PreviousAppDigest){throw 'Expected a real v0.3.4 snapshot'}
$old=Read-TestLink
$target=$old.TargetPath
$old.Hotkey='Ctrl+Shift+F7'
$old.Save()
if(!(Read-TestLink).Hotkey){throw 'Missing legacy key'}
$plugin=Split-Path $registration
$personal="$($prior.ActiveDirectory)\personal.bak"
[IO.File]::WriteAllText($personal,'keep')
function Get-ActivationProof {
    foreach($name in $registration,$linkPath,$target,$first,"$plugin\PotTrace.Collector.ax","$plugin\pottrace-bridge.ini","$player\PotPlayerMini64.ini"){
        (Get-FileHash -LiteralPath $name).Hash
    }
}
$before=(Get-ActivationProof) -join ','
try{Stage-MenuInstaller $Package 'fault';throw 'Fault not reached'}
catch{if($_.Exception.Message -notmatch 'Injected verification failure'){throw}}
if(((Get-ActivationProof) -join ',') -cne $before -or (Test-Path -LiteralPath "$plugin\.pottrace-potplayer-pending.json")){throw 'Failed change modified original installation'}
Stage-MenuInstaller $Package 'current'
$current=[IO.File]::ReadAllText($registration)|ConvertFrom-Json
if($current.Rollback -or $current.PreviousAppDigest -or (Test-Path -LiteralPath $first) -or
   (Test-Path -LiteralPath "$($prior.ActiveDirectory)\rollback\pottrace-install.json") -or
   (Test-Path -LiteralPath "$($current.ActiveDirectory)\.pending")){throw 'Stale activation retained'}
if([IO.File]::ReadAllText($personal) -cne 'keep'){throw 'Unowned file removed'}
if((Read-TestLink).Hotkey -or (Read-TestLink).TargetPath -eq $target){throw 'Update retained a key or stale target'}
if((Test-Path -LiteralPath "$root\current\Rollback.ps1") -or (Test-Path -LiteralPath $target)){throw 'Expired program or rollback entry retained'}
if([BitConverter]::ToUInt16([IO.File]::ReadAllBytes($linkPath),64) -ne 0){throw 'Residual key in link'}
& "$root\current\Uninstall.ps1" -PotPlayerPath $player
if(Test-Path -LiteralPath $linkPath){throw 'Test link was not removed'}
"PASS failure restoration, isolated upgrade, snapshot retirement and removal of plain shortcut under $root"
