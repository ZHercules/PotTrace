[CmdletBinding()]
param(
    [ValidateSet('Standard','Studio','All')][string]$Product='Standard',
    [ValidateSet('Lite','Full','Both')][string]$Edition='Both',
    [ValidatePattern('^\d+\.\d+\.\d+(-mpv\.\d+)?$')][string]$Version='0.4.0',
    [string]$ReShadeInclude,[string]$OfflineSetup,[string]$PrerenderArchives
)
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    $cmake=& "$PSScriptRoot\find-cmake-tool.ps1" cmake
    $ctest=& "$PSScriptRoot\find-cmake-tool.ps1" ctest
    $editions=@('Lite','Full') | Where-Object {$Edition -in 'Both',$_}
    $products=@('Standard','Studio') | Where-Object {$Product -in 'All',$_}
    if('Studio' -in $products){
        if(!$ReShadeInclude){throw 'Studio requires -ReShadeInclude'}
        if('Full' -in $editions -and !$OfflineSetup){throw 'Studio Full requires -OfflineSetup. Use -Edition Lite for external resources.'}
    }
    function Get-PackagePath([string]$name,[string]$kind) {
        "artifacts\v$Version-win11-x64-mpv-dev-$($name.ToLowerInvariant())-$($kind.ToLowerInvariant())"
    }
    foreach($kind in $editions){
        foreach($name in $products){
            $path=Get-PackagePath $name $kind
            foreach($output in $path,"$path.zip","$path.zip.sha256"){
                if(Test-Path -LiteralPath $output){throw "Output already exists: $output"}
            }
        }
    }
    function Publish-MpvProgram([string]$project,[string]$output,[bool]$full) {
        $arguments=@('publish',$project,'-c','Release','-r','win-x64','--self-contained',$full.ToString().ToLowerInvariant(),
            "-p:Version=$Version",'-p:PotTraceMpv=true','-p:PublishSingleFile=false',
            '-p:NuGetLockFilePath=obj/publish.packages.lock.json','-p:SatelliteResourceLanguages=zh-Hans',
            '--output',"$repo\out\$output")
        & "$PSScriptRoot\dotnet.ps1" -Arguments $arguments
        if($LASTEXITCODE){throw "Publish failed: $project"}
    }
    & $cmake -S native/PotTrace.Mpv -B out/mpv-build -G 'Visual Studio 18 2026' -A x64 -DPOTTRACE_MPV_STOP_PROBE=OFF
    if($LASTEXITCODE){throw 'mpv configure failed'}
    & $cmake --build out/mpv-build --config Release
    if($LASTEXITCODE){throw 'mpv build failed'}
    & $ctest --test-dir out/mpv-build -C Release --output-on-failure
    if($LASTEXITCODE){throw 'mpv tests failed'}
    if($Product -ne 'Standard'){
        $sdk=(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
        $fxc=Get-ChildItem -Path (Join-Path $sdk 'bin\*\x64\fxc.exe') | Sort-Object FullName |
            Select-Object -Last 1 -ExpandProperty FullName
        & $cmake -S native/PotTrace.Beauty -B out/beauty -G 'Visual Studio 18 2026' -A x64 "-DRESHADE_SDK=$ReShadeInclude" "-DFXC=$fxc" -DPOTTRACE_CONTINUITY_PROBE=OFF
        if($LASTEXITCODE){throw 'Studio configure failed'}
        & $cmake --build out/beauty --config Release --target MpvFace FaceHost StudioFrames Preview11Tests
        if($LASTEXITCODE){throw 'Studio build failed'}
        & $ctest --test-dir out/beauty -C Release -R Preview11 --output-on-failure
        if($LASTEXITCODE){throw 'D3D11 tests failed'}
        $assets="out\mpv-assets-$([guid]::NewGuid().ToString('N'))"
        [void][IO.Directory]::CreateDirectory("$repo\$assets")
        $catalogArgs=@($assets,$ReShadeInclude)
        if('Full' -in $editions){$catalogArgs+=@('--offline-setup',$OfflineSetup)}
        & python scripts/studio-assets.py @catalogArgs
        if($LASTEXITCODE){throw 'Studio assets failed'}
    }
    # A newer timestamp in an old publish can leave a different SQLite
    # provider in place even when deps.json references the correct one.
    $publishRoot="mpv-publish-$([guid]::NewGuid().ToString('N'))"
    $scratch=New-Item -ItemType Directory -Path (Join-Path $repo "out\$publishRoot")
    foreach($kind in $editions){
        $full=$kind -eq 'Full'
        Publish-MpvProgram 'src/PotTrace.App' "$publishRoot\mpv-host-$kind" $full
        if('Studio' -in $products){
            Publish-MpvProgram 'probes/BeautyProbe/Preview' "$publishRoot\mpv-panel-$kind" $full
        }
        foreach($name in $products){
            $path=Get-PackagePath $name $kind
            $parameters=@($path,'--published',"$repo\out\$publishRoot",'--product',$name,'--edition',$kind,'--version',$Version)
            if($name -eq 'Studio'){
                $parameters+=@('--assets',$assets)
                if($PrerenderArchives){$parameters+=@('--prerender-archives',$PrerenderArchives)}
            }
            & python scripts/stage-mpv.py @parameters
            if($LASTEXITCODE){throw "Package failed: $name $kind"}
        }
    }
    # Only the freshly allocated, successfully staged copy can be discarded.
    $expected=[IO.Path]::GetFullPath((Join-Path $repo "out\$publishRoot"))
    $actual=Get-Item -LiteralPath $scratch.FullName
    if($actual.FullName -eq $expected -and !($actual.Attributes -band [IO.FileAttributes]::ReparsePoint)){
        Remove-Item -LiteralPath $actual.FullName -Recurse -Force
    }
}finally{Pop-Location}
