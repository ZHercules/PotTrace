# Use an unpacked Standard package and clean x64 player binaries. Never launch
# the input player or copy its INI, playlists, extensions or personal profile.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PlayerDirectory,
    [Parameter(Mandatory)][string]$Package
)
$ErrorActionPreference='Stop'
$repo=Split-Path (Split-Path $PSScriptRoot)
$source=(Resolve-Path -LiteralPath $PlayerDirectory).Path
$bundle=(Resolve-Path -LiteralPath $Package).Path
$case=Join-Path $repo ('out\pp-private-'+[guid]::NewGuid().ToString('N'))
$player=Join-Path $case 'player'
$data=Join-Path $case 'data'
$priorLocal=$env:LOCALAPPDATA
$priorRuntime=$env:DOTNET_ROOT
Push-Location $repo
try {
    $project=Join-Path $PSScriptRoot 'PrivatePlayback\PrivatePlayback.csproj'
    & "$repo\scripts\dotnet.ps1" -Arguments @('build',$project,'-c','Release','-p:RestoreLockedMode=true','-m:1','-nr:false')
    if($LASTEXITCODE){throw 'Probe build failed'}
    if(Test-Path -LiteralPath "$repo\.tools\dotnet\dotnet.exe"){$env:DOTNET_ROOT="$repo\.tools\dotnet"}
    if(Get-Process -Name PotPlayerMini64 -ErrorAction SilentlyContinue){throw 'Another PotPlayer is already running'}
    $null=New-Item -ItemType Directory -Path $case
    $null=New-Item -ItemType Directory -Path $data,$player,"$case\Local"
    $env:LOCALAPPDATA="$case\Local"
    foreach($name in 'Engine','Language','Menus','Module','PxShader','Skins','ATextOut64.dll',
        'd3dcompiler_43.dll','d3dcompiler_47.dll','d3dx9_43.dll','ffcodec64.dll','KakaoUtil64.dll',
        'LGPL.TXT','License.txt','MediaDB64.dll','PotIcons64.dll','PotPlayer64.dll',
        'PotPlayerMini64.exe','WebView2Loader64.dll'){
        $path=Join-Path $source $name
        if(Test-Path -LiteralPath $path){Copy-Item -LiteralPath $path -Destination $player -Recurse}
    }
    Set-Content -LiteralPath "$player\PotPlayerMini64.ini" -Encoding Unicode -Value '[Settings]',
        'VideoRen2=15','RepeatPlay2=1','SeamlessPlay=0','PauseOnMin=0','AutoPauseResume=0',
        '[PotTraceFixture]','Isolated=1'
    & "$bundle\Install.ps1" -PotPlayerPath $player -InstallRoot "$case\Programs" -DataRoot $data -Components Core -ConfigureEnvironment
    $bridge="$player\Extension\Playback\Statistics\pottrace-bridge.ini"
    $channel='test'+[guid]::NewGuid().ToString('N')
    [IO.File]::WriteAllText($bridge,[IO.File]::ReadAllText($bridge).Replace('Channel=main',"Channel=$channel"),[Text.Encoding]::Unicode)
    $ffmpeg=python -c "import site; site.addsitedir('.tools/python'); import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())"
    if($LASTEXITCODE){throw 'Install imageio-ffmpeg for the synthetic clip'}
    & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'color=c=blue:s=320x180:r=30:d=15' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\a.mp4"
    if($LASTEXITCODE){throw 'Clip generation failed'}
    & "$PSScriptRoot\PrivatePlayback\bin\Release\net10.0-windows\PrivatePlayback.exe" $case
    if($LASTEXITCODE){throw 'Private playback probe failed'}
}finally{
    $env:LOCALAPPDATA=$priorLocal
    $env:DOTNET_ROOT=$priorRuntime
    Pop-Location
}
