# Use an unpacked Standard or Studio package and clean x64 player binaries. Never launch
# the input player or copy its INI, playlists, extensions or personal profile.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PlayerDirectory,
    [Parameter(Mandatory)][string]$Package,
    [switch]$ShortcutTest,
    [switch]$CheckRecords,
    [switch]$Mpv,
    [switch]$AcceptMetrics,
    [switch]$MatchRegisteredPlayer,
    [ValidateRange(0,10000)][int]$DelayConfirmationMs=0,
    [ValidateSet('Together','SkipFirst','BatchSecond')][string]$ConfirmationDelivery='Together',
    [ValidateSet('locked','approve','disabled','folder','deny','outside','idle','mixed','resume','soak','beauty','beautyStopped','beautyDenied','cycles','delayed','timeout','conceal','concealEarly','concealPaused','concealDual','concealLoad','concealBusy','concealFour','concealCustom','concealLate')]
    [string[]]$Scenario=@('locked','approve','disabled','folder','deny','outside')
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
    if(!$Mpv -and $Scenario -contains 'idle'){throw 'The paused-at-open probe requires mpv'}
    if($Mpv -and ($MatchRegisteredPlayer -or $DelayConfirmationMs -or $ConfirmationDelivery -ne 'Together')){
        throw 'The registry and delayed confirmation options are for PotPlayer only'
    }
    if($Mpv -and !$ShortcutTest -and ($Scenario | Where-Object {$_ -notin 'locked','approve','disabled','folder','deny','outside','idle','conceal','concealEarly','concealPaused','concealFour','concealCustom','concealBusy','concealLoad'})){
        throw 'Unsupported mpv playback scenario'
    }
    if($CheckRecords -and ($ShortcutTest -or $Scenario[-1] -ne 'approve')){
        throw 'Finish with an approved playback for the record checks'
    }
    if(($Scenario -like 'conceal*' -or $Mpv) -and (Get-Process -Name PotPlayerMini64,mpv,PotTrace -ErrorAction SilentlyContinue)){
        throw 'Another player or host is running'
    }
    if($ShortcutTest){
        if(!$AcceptMetrics){throw 'The shortcut test uses the bundled face model. Review the MediaPipe metrics notice first.'}
        if(Get-Process -Name PotPlayerMini64,mpv,PotTrace,PotTrace.BeautyPreview -ErrorAction SilentlyContinue){throw 'Exit other players and statistics hosts first'}
    }
    if($MatchRegisteredPlayer){
        $profile='Registry::HKEY_CURRENT_USER\Software\DAUM'
        $exe=Get-ItemPropertyValue -LiteralPath "$profile\PotPlayer64" -Name ProgramPath
        $registered=Split-Path -LiteralPath $exe
        $settings=Get-Item -LiteralPath "$profile\PotPlayerMini64\Settings"
        if((Test-Path -LiteralPath "$registered\PotPlayerMini64.ini") -or
            $settings.GetValueKind('VideoRen2') -ne 'DWord' -or $settings.GetValue('VideoRen2') -ne 15){
            throw 'Expected a registered D3D11 player without an adjacent INI'
        }
        foreach($name in 'PotPlayerMini64.exe','PotPlayer64.dll'){
            if((Get-FileHash -LiteralPath "$registered\$name").Hash -ne (Get-FileHash -LiteralPath "$source\$name").Hash){
                throw 'Player binaries do not match the registered version'
            }
        }
        Write-Output 'Registered player matches both binaries and D3D11. Playback uses the disposable INI.'
    }
    $project=Join-Path $PSScriptRoot 'PrivatePlayback\PrivatePlayback.csproj'
    & "$repo\scripts\dotnet.ps1" -Arguments @('build',$project,'-c','Release','-p:RestoreLockedMode=true','-m:1','-nr:false')
    if($LASTEXITCODE){throw 'Probe build failed'}
    if(Test-Path -LiteralPath "$repo\.tools\dotnet\dotnet.exe"){$env:DOTNET_ROOT="$repo\.tools\dotnet"}
    if(Get-Process -Name PotPlayerMini64 -ErrorAction SilentlyContinue){throw 'Another PotPlayer is already running'}
    if($Mpv){
        if ($ShortcutTest) {
            & "$bundle\Install.ps1" -MpvDirectory $source -Destination $case -Components Beauty,Face -ConfigureEnvironment -AcceptMetrics
        } else {
            & "$bundle\Install.ps1" -MpvDirectory $source -Destination $case -ConfigureEnvironment
        }
        if (!$ShortcutTest -and ($Scenario -like 'conceal*')) {
            # Instrument only this fresh fixture. Release builds contain no QPC reporting code.
            $cmake=& "$repo\scripts\find-cmake-tool.ps1" cmake
            $timed=Join-Path $repo 'out/records-mpv-probe'
            & $cmake -S native/PotTrace.Mpv -B $timed -G 'Visual Studio 18 2026' -A x64 -DPOTTRACE_MPV_STOP_PROBE=ON
            if($LASTEXITCODE){throw 'Timing probe configure failed'}
            & $cmake --build $timed --config Release --target PotTraceMpv
            if($LASTEXITCODE){throw 'Timing probe build failed'}
            Copy-Item -LiteralPath "$timed/Release/PotTrace.dll" -Destination "$case/portable_config/scripts/PotTrace.dll" -Force
        }
        $null=New-Item -ItemType Directory -Path "$case\Local"
        $env:LOCALAPPDATA="$case\Local"
    }else{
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
    $studio=@($Scenario | Where-Object {$_ -in 'beauty','beautyStopped','beautyDenied'}).Count -gt 0
    $component=if($ShortcutTest){'Face'}elseif($studio){'Beauty'}else{'Core'}
    & "$bundle\Install.ps1" -PotPlayerPath $player -InstallRoot "$case\Programs" -DataRoot $data -Components $component -ConfigureEnvironment
    $bridge="$player\Extension\Playback\Statistics\pottrace-bridge.ini"
    if ($Scenario -like 'conceal*') {
        $config = Join-Path (Split-Path $bridge) 'pottrace-collector.ini'
        $trace = 'PerProcess'
        [IO.File]::AppendAllText($config, "`r`nDiagnostics=$trace`r`n", [Text.Encoding]::Unicode)
    }
    if($DelayConfirmationMs -or $ConfirmationDelivery -ne 'Together'){
        # In this disposable copy only, deliver the opening burst on a real
        # Time callback. Leave DirectShow, player clocks and positions intact.
        $scriptPath="$player\Extension\Playback\Statistics\PlaybackStatistics - PotTrace.as"
        $src=[IO.File]::ReadAllText($scriptPath)
        $start=$src.IndexOf('void PlaybackOpen(')
        $end=$src.IndexOf('void PlaybackComplete(')
        if($start -lt 0 -or $end -le $start){throw 'Unexpected player script'}
        $delayed=@'
int pendingDuration = -1;
int previousPosition = -1;
bool sentFirst = false;
bool pendingOpen = false;
void PlaybackOpen(const string &in path) { pendingOpen = true; pendingDuration = -1; previousPosition = -1; sentFirst = false; }
void PlaybackStart(const string &in path,int duration) { pendingDuration = duration; }
void PlaybackTime(const string &in path,int duration,int position)
{
    if (pendingOpen) {
        if (position < DELAY_MS || pendingDuration <= 0) return;
        pendingOpen = false;
        Send("Open",path);
        Send("Start",path,pendingDuration);
        if (SKIP_FIRST) return;
    }
    if (BATCH_SECOND && sentFirst && previousPosition == -1) {
        previousPosition = position;
        return;
    }
    if (previousPosition >= 0) {
        Send("Time",path,duration,previousPosition);
        previousPosition = -2;
    }
    sentFirst = true;
    Send("Time",path,duration,position);
}
void PlaybackPause(const string &in path) { if (!pendingOpen) Send("Pause",path); }
void PlaybackResume(const string &in path) { if (!pendingOpen) Send("Resume",path); }
'@
        $delayed=$delayed.Replace('DELAY_MS',[string]$DelayConfirmationMs)
        $delayed=$delayed.Replace('SKIP_FIRST',($ConfirmationDelivery -eq 'SkipFirst').ToString().ToLowerInvariant())
        $delayed=$delayed.Replace('BATCH_SECOND',($ConfirmationDelivery -eq 'BatchSecond').ToString().ToLowerInvariant())
        [IO.File]::WriteAllText($scriptPath,$src.Substring(0,$start)+$delayed+[Environment]::NewLine+$src.Substring($end))
        Write-Output "Test copy defers startup callbacks until a reported position of at least $DelayConfirmationMs ms ($ConfirmationDelivery)."
    }
    $channel='test'+[guid]::NewGuid().ToString('N')
    [IO.File]::WriteAllText($bridge,[IO.File]::ReadAllText($bridge).Replace('Channel=main',"Channel=$channel"),[Text.Encoding]::Unicode)
    }
    $ffmpeg=python -c "import site; site.addsitedir('.tools/python'); import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())"
    if($LASTEXITCODE){throw 'Install imageio-ffmpeg for the synthetic clip'}
    if($ShortcutTest){
        $image="$repo\.tools\beauty-runtime\astronaut.png"
        if((Get-FileHash -LiteralPath $image).Hash -ne '88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5'){throw 'Invalid public fixture'}
        & $ffmpeg -nostdin -hide_banner -loglevel error -loop 1 -i $image -vf 'crop=384:216:32:12,scale=960:540' -t 120 -r 25 -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\keys.mp4"
        if($LASTEXITCODE){throw 'Fixture generation failed'}
        Write-Output "Isolated shortcut test $case"
        & "$PSScriptRoot\PrivatePlayback\bin\Release\net10.0-windows\PrivatePlayback.exe" $case shortcuts
        if($LASTEXITCODE){throw 'Shortcut playback probe failed'}
        return
    }
    & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'color=c=blue:s=320x180:r=30:d=15' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\a.mp4"
    if($LASTEXITCODE){throw 'Clip generation failed'}
    if ($Scenario -match '^conceal(Load|Busy|Four|Custom)$') {
        & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'color=c=blue:s=320x180:r=30:d=40' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\load.mp4"
        if($LASTEXITCODE){throw 'Load clip generation failed'}
    }
    if ($Scenario -contains 'concealDual') {
        & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'color=c=blue:s=320x180:r=30:d=24' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\dual.mp4"
        if($LASTEXITCODE){throw 'Dual player clip generation failed'}
    }
    if ($studio) {
        & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'color=c=0x996655:s=640x360:r=30:d=15' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\studio.mp4"
        if($LASTEXITCODE){throw 'Studio clip generation failed'}
    }
    if ($Scenario -contains 'soak') {
        & $ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i 'testsrc2=s=320x180:r=30:d=180' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$case\long.mp4"
        if($LASTEXITCODE){throw 'Long clip generation failed'}
    }
    Write-Output "Isolated playback $case"
    $playbackArgs=@($Scenario)
    if($CheckRecords){$playbackArgs+=@('records')}
    & "$PSScriptRoot\PrivatePlayback\bin\Release\net10.0-windows\PrivatePlayback.exe" $case @playbackArgs
    if($LASTEXITCODE){throw 'Private playback probe failed'}
}finally{
    $env:LOCALAPPDATA=$priorLocal
    $env:DOTNET_ROOT=$priorRuntime
    Pop-Location
}
