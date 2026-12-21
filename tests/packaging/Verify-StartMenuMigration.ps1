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
    & "$path\Install.ps1" -PackagePath $source -PotPlayerPath $player -InstallRoot "$root\program" -DataRoot "$root\data" -QuickShortcut
}
function Read-TestLink {
    $shell=New-Object -ComObject WScript.Shell
    $link=$shell.CreateShortcut($linkPath)
    if(!$link.TargetPath.StartsWith("$root\program\versions\",[StringComparison]::OrdinalIgnoreCase)){throw 'Unexpected link target'}
    return $link
}
Stage-MenuInstaller $Previous 'old'
$old=Read-TestLink
$target=$old.TargetPath
$old.Hotkey='Ctrl+Shift+F7'
$old.Save()
if(!(Read-TestLink).Hotkey){throw 'Missing legacy key'}
Stage-MenuInstaller $Package 'current'
if((Read-TestLink).Hotkey -or (Read-TestLink).TargetPath -eq $target){throw 'Update retained a key or stale target'}
& "$root\current\Rollback.ps1" -PotPlayerPath $player
if((Read-TestLink).Hotkey -or (Read-TestLink).TargetPath -ne $target){throw 'Rollback restored a key or wrong target'}
if([BitConverter]::ToUInt16([IO.File]::ReadAllBytes($linkPath),64) -ne 0){throw 'Residual key in link'}
& "$root\current\Uninstall.ps1" -PotPlayerPath $player
if(Test-Path -LiteralPath $linkPath){throw 'Test link was not removed'}
"PASS isolated upgrade, rollback and removal of plain shortcut under $root"
