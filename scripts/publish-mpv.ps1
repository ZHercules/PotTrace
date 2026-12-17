[CmdletBinding()]
param(
    [ValidateSet('Standard','Studio','All')][string]$Product='Standard',
    [ValidatePattern('^\d+\.\d+\.\d+-mpv\.\d+$')][string]$Version='0.3.2-mpv.1',
    [string]$ReShadeInclude,[string]$OfflineSetup
)
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    $cmake=& "$PSScriptRoot\find-cmake-tool.ps1" cmake
    $ctest=& "$PSScriptRoot\find-cmake-tool.ps1" ctest
    function Publish-MpvProgram([string]$project,[string]$output) {
        $arguments=@('publish',$project,'-c','Release','-r','win-x64','--self-contained','true',
            "-p:Version=$Version",'-p:PotTraceMpv=true','-p:PublishSingleFile=false',
            '-p:NuGetLockFilePath=obj/publish.packages.lock.json','-p:SatelliteResourceLanguages=zh-Hans',
            '--output',"$repo\out\$output")
        & "$PSScriptRoot\dotnet.ps1" -Arguments $arguments
        if($LASTEXITCODE){throw "Publish failed: $project"}
    }
    & $cmake -S native/PotTrace.Mpv -B out/mpv-build -G 'Visual Studio 18 2026' -A x64
    if($LASTEXITCODE){throw 'mpv configure failed'}
    & $cmake --build out/mpv-build --config Release
    if($LASTEXITCODE){throw 'mpv build failed'}
    & $ctest --test-dir out/mpv-build -C Release --output-on-failure
    if($LASTEXITCODE){throw 'mpv tests failed'}
    Publish-MpvProgram 'src/PotTrace.App' 'mpv-host'
    if($Product -ne 'Standard'){
        if(!$ReShadeInclude -or !$OfflineSetup){throw 'Supply -ReShadeInclude and -OfflineSetup for Studio'}
        $sdk=(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
        $fxc=Get-ChildItem -Path (Join-Path $sdk 'bin\*\x64\fxc.exe') | Sort-Object FullName |
            Select-Object -Last 1 -ExpandProperty FullName
        & $cmake -S native/PotTrace.Beauty -B out/beauty -G 'Visual Studio 18 2026' -A x64 "-DRESHADE_SDK=$ReShadeInclude" "-DFXC=$fxc"
        if($LASTEXITCODE){throw 'Studio configure failed'}
        & $cmake --build out/beauty --config Release --target MpvFace FaceHost Preview11Tests
        if($LASTEXITCODE){throw 'Studio build failed'}
        & $ctest --test-dir out/beauty -C Release -R Preview11 --output-on-failure
        if($LASTEXITCODE){throw 'D3D11 tests failed'}
        Publish-MpvProgram 'probes/BeautyProbe/Preview' 'mpv-panel'
        $assets="out\mpv-assets-$([guid]::NewGuid().ToString('N'))"
        [void][IO.Directory]::CreateDirectory("$repo\$assets")
        & python scripts/studio-assets.py $assets $ReShadeInclude --offline-setup $OfflineSetup
        if($LASTEXITCODE){throw 'Studio assets failed'}
    }
    foreach($name in 'Standard','Studio'){
        if($Product -notin 'All',$name){continue}
        $path="artifacts\v$Version-win11-x64-mpv-dev-$($name.ToLowerInvariant())-full"
        $parameters=@($path,'--product',$name,'--version',$Version)
        if($name -eq 'Studio'){$parameters+=@('--assets',$assets)}
        & python scripts/stage-mpv.py @parameters
        if($LASTEXITCODE){throw "Package failed: $name"}
    }
}finally{Pop-Location}
