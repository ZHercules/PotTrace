# Runs only against an isolated test build under out. No real viewing history.
param([Parameter(Mandatory=$true)][string]$Directory,[Parameter(Mandatory=$true)][string]$Video,[switch]$BodyFixture,
      [string]$DiagnosticPackage,[switch]$PersonFixture,[switch]$PauseCapture,[switch]$RendererMismatch)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$root=(Resolve-Path -LiteralPath $Directory).Path
$out=(Resolve-Path -LiteralPath "$PSScriptRoot\..\..\out").Path
if(!$root.StartsWith($out+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Test copy required'}
$id=[IO.File]::ReadAllText("$root\app\mpv.id").Trim()
$media=(Resolve-Path -LiteralPath $Video).Path
$ipc='PotTrace-Test-'+[guid]::NewGuid().ToString('N')
$pipe=[IO.Pipes.NamedPipeClientStream]::new('.',$ipc,[IO.Pipes.PipeDirection]::InOut,[IO.Pipes.PipeOptions]::Asynchronous)
function Send-Player([object[]]$Command) {
    $line=@{command=$Command;request_id=1}|ConvertTo-Json -Compress
    $writer.WriteLine($line)
    do {
        $task=$reader.ReadLineAsync()
        if(!$task.Wait(3000) -or !$task.Result){throw 'mpv IPC timed out'}
        $response=$task.Result|ConvertFrom-Json
    }while(!$response.request_id)
    if($response.error -ne 'success'){throw $response.error}
    return $response.data
}
function Get-Control([string]$Name){
    $condition=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty,$Name)
    $item=$window.FindFirst([Windows.Automation.TreeScope]::Descendants,$condition)
    if(!$item){throw "Missing $Name"}
    return $item
}
function Select-PanelTab([string]$Name) {
    (Get-Control $Name).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
}
function Show-State([string]$Step) {
    $feedback=(Get-Control Feedback).Current.Name
    $status='no channel'
    try {
        $map=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Face8.$($player.Id).$created")
        $view=$map.CreateViewAccessor(0,15904,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        try {
            # FaceHost clears poseStatus while analysing the next frame.
            # Read a single completed generation, not the previous Present
            # mixed with in-progress tracking. Keep all result checks below.
            $timer=[Diagnostics.Stopwatch]::StartNew()
            do {
                $frame=$view.ReadInt32(64)
                $seq=$view.ReadInt32(744)
                $busy=$view.ReadInt32(80) -eq 1
                [Threading.Thread]::MemoryBarrier()
                $snapshot="status={0} rendered={1} meshes={2} identity={3} body={4} ack={5} letter={6} flags={7}" -f $view.ReadInt32(40),$view.ReadInt32(52),$view.ReadInt32(120),$view.ReadInt32(124),$view.ReadInt32(15900),$view.ReadInt32(84),$view.ReadByte(15760),$view.ReadInt32(132)
                [Threading.Thread]::MemoryBarrier()
                if(!$busy -and $view.ReadInt32(80) -ne 1 -and $view.ReadInt32(76) -eq $frame -and
                   $view.ReadInt32(64) -eq $frame -and ($seq -band 1) -eq 0 -and $view.ReadInt32(744) -eq $seq){
                    $status=$snapshot
                    break
                }
                Start-Sleep -Milliseconds 2
            }while($timer.ElapsedMilliseconds -lt 500)
            if($status -eq 'no channel'){throw "No complete frame at $Step"}
        }finally{$view.Dispose();$map.Dispose()}
    }catch [IO.FileNotFoundException]{}
    Write-Output "$Step $feedback $status"
    if($status -eq 'no channel' -or $status -notmatch '^status=[12] '){throw "$Step failed"}
    if($BodyFixture -and $Step -in 'paused body','playing','repaused' -and $status -notmatch 'body=1 '){throw 'Missing pose'}
    if(!$BodyFixture -and $Step -in 'paused sync','playing','repaused' -and $status -notmatch 'letter=65 '){throw 'Missing person A'}
}
function Measure-Adjustment([double]$Value) {
    Select-PanelTab BeautyPage
    Select-PanelTab SkinTab
    $map=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Face8.$($player.Id).$created")
    $view=$map.CreateViewAccessor(0,15904,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
    try {
        $before=$view.ReadInt32(84)
        $watch=[Diagnostics.Stopwatch]::StartNew()
        Set-Control Lift $Value
        while(($view.ReadInt32(84) -le $before -or $view.ReadInt32(40) -ne 1) -and $watch.ElapsedMilliseconds -lt 1000){
            Start-Sleep -Milliseconds 10
        }
        Write-Output "Slider to render $($watch.ElapsedMilliseconds) ms"
        if($watch.ElapsedMilliseconds -ge 1000){throw 'Preview did not render within one second'}
    }finally{$view.Dispose();$map.Dispose()}
}
function Wait-Model {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 40
        try {
            $map=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Face8.$($player.Id).$created")
            $view=$map.CreateViewAccessor(0,15904,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
            try{
                if(($view.ReadInt32(132) -band 8) -eq 0 -and $view.ReadInt32(84) -gt 0 -and
                   $view.ReadInt32(84) -eq $view.ReadInt32(128) -and $view.ReadInt32(40) -in 1,2){
                    "Model startup to first confirmed output $($timer.ElapsedMilliseconds) ms"
                    return
                }
            }finally{$view.Dispose();$map.Dispose()}
        }catch [IO.FileNotFoundException]{}
    }while($timer.ElapsedMilliseconds -lt 12000)
    throw ('Model did not acknowledge rendering. '+(Get-Control Feedback).Current.Name)
}
function Switch-Control([string]$Name) {
    (Get-Control $Name).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
}
function Set-Control([string]$Name,[double]$Value) {
    (Get-Control $Name).GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).SetValue($Value)
}
$argsList=@("--input-ipc-server=\\.\pipe\$ipc",'--no-osc','--ao=null','--geometry=720x405+30+30','--pause',
            ('--log-file="'+$root+'\playback.log"'),('--'),('"'+$media+'"'))
if($RendererMismatch){$argsList=@('--vo=gpu')+$argsList}
$player=Start-Process -FilePath "$root\mpv.exe" -ArgumentList $argsList -WorkingDirectory $root -WindowStyle Hidden -PassThru
try {
    $created=$player.StartTime.ToFileTimeUtc()
    $show=$null
    $pipe.Connect(18000)
    $enc=[Text.UTF8Encoding]::new($false)
    $writer=[IO.StreamWriter]::new($pipe,$enc)
    $writer.AutoFlush=$true
    $reader=[IO.StreamReader]::new($pipe,$enc)
    for($i=0;$i -lt 120;$i++){
        $player.Refresh()
        if($player.MainWindowHandle -ne 0 -and [Threading.EventWaitHandle]::TryOpenExisting("Local\PotTrace.Studio.mpv-$id",[ref]$show)){break}
        Start-Sleep -Milliseconds 100
    }
    if(!$show){throw 'Studio listener not ready'}
    $null=$show.Set()
    $show.Dispose()
    for($i=0;$i -lt 70;$i++){
        Start-Sleep -Milliseconds 100
        $panel=Get-Process -Name PotTrace.BeautyPreview -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq "$root\app\PotTrace.BeautyPreview.exe"}
        if($panel -and $panel.MainWindowHandle -ne [IntPtr]::Zero){break}
    }
    if(!$panel -or $panel.MainWindowHandle -eq [IntPtr]::Zero){throw 'Studio panel not visible'}
    $window=[Windows.Automation.AutomationElement]::FromHandle($panel.MainWindowHandle)
    Start-Sleep -Milliseconds 500
    $position=Send-Player @('get_property','time-pos')
    Write-Output "start $position, VO $(Send-Player @('get_property','current-vo'))"
    if($RendererMismatch){
        $edit=$window.FindFirst([Windows.Automation.TreeScope]::Descendants,
            [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::Edit))
        $message=$edit.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value
        if($message -notlike '*portable_config\mpv.conf*' -or $message -notlike '*vo=gpu-next*'){throw 'Missing renderer guidance'}
        if($player.Modules.ModuleName -contains 'ReShade64.dll'){throw 'Unexpected graphics hook'}
        Send-Player @('set_property','pause',$false)
        Start-Sleep -Milliseconds 700
        if((Send-Player @('get_property','time-pos')) -le $position){throw 'Playback interrupted'}
        'PASS renderer guidance, no graphics hook, continued playback'
        return
    }
    (Get-Control SwitchEffect).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 950
    Show-State 'paused basic'
    if($DiagnosticPackage){
        # Exercise the packaged observer against a running copy without enabling AI.
        Send-Player @('set_property','pause',$false)
        Start-Sleep -Milliseconds 750
        $report=Join-Path $root ('probe-'+[guid]::NewGuid().ToString('N')+'.json')
        & "$DiagnosticPackage\Manage.ps1" -Action Diagnose -MpvDirectory $root -ReportPath $report -Language en-US
        $result=Get-Content -LiteralPath $report -Raw -Encoding UTF8 | ConvertFrom-Json
        if(!$result.StudioReady -or ($result.Checks | Where-Object Id -eq 'Live').Status -ne 'Pass' -or
           ($result.Checks | Where-Object Id -eq 'Closed').Status -ne 'Warn' -or $result.CanFix -or $result.CanUndo){
            throw 'Live output or running-player interlock was not confirmed'
        }
        if((Send-Player @('get_property','time-pos')) -le $position){throw 'Playback interrupted'}
        'PASS live mpv D3D11 diagnosis, running player protected'
        return
    }
    Measure-Adjustment 48
    Start-Sleep -Milliseconds 600
    Show-State 'paused lift'
    if($PauseCapture){
        $policy="$root\Data\capture-policy.json"
        $oldPolicy=[IO.File]::ReadAllBytes($policy)
        [IO.File]::WriteAllText($policy,'{"Enabled":true,"RecordingPaused":true,"Revision":10}')
        Start-Sleep -Milliseconds 200
    }
    Switch-Control Precise
    Wait-Model
    Show-State 'paused face'
    Switch-Control Mesh
    Start-Sleep -Milliseconds 700
    Show-State 'paused mesh'
    Select-PanelTab RetouchTab
    Switch-Control PersonSync
    Start-Sleep -Milliseconds 1600
    Show-State 'paused sync'
    if($PersonFixture){
        Switch-Control EditMode
        Start-Sleep -Milliseconds 700
        & python "$PSScriptRoot\verify_person.py" $root $player.Id $created $panel.Id bind
        if($LASTEXITCODE){throw 'Manual edit did not bind'}
        Switch-Control EditMode
        Send-Player @('seek',9.5,'absolute+exact')
        Send-Player @('set_property','pause',$false)
        & python "$PSScriptRoot\verify_person.py" $root $player.Id $created $panel.Id follow
        if($LASTEXITCODE){throw 'Person did not follow'}
        Send-Player @('set_property','pause',$true)
        Show-State 'repaused'
        return
    }
    Select-PanelTab BodyGroup
    Select-PanelTab BodySkinTab
    Start-Sleep -Milliseconds 250
    Set-Control BodySmooth 35
    Start-Sleep -Milliseconds 900
    Show-State 'paused body'
    if(!(Send-Player @('get_property','pause')) -or (Send-Player @('get_property','time-pos')) -ne $position){throw 'Paused clock moved'}
    Send-Player @('set_property','pause',$false)
    Start-Sleep -Milliseconds 800
    Send-Player @('set_property','window-scale',0.65)
    Start-Sleep -Milliseconds 1700
    Measure-Adjustment 58
    Show-State 'playing'
    $drops=Send-Player @('get_property','frame-drop-count')
    $fps=Send-Player @('get_property','estimated-vf-fps')
    "Output rate $fps fps, dropped frames $drops"
    Send-Player @('set_property','pause',$true)
    Start-Sleep -Milliseconds 350
    Measure-Adjustment 72
    Start-Sleep -Milliseconds 800
    Show-State 'repaused'
    # Reopening even the same path must invalidate the old binding.
    Send-Player @('loadfile',$media,'replace')
    Start-Sleep -Milliseconds 1200
    $film=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Mpv.$($player.Id).$created")
    $tokens=$film.CreateViewAccessor(0,12,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
    try {
        if([Math]::Abs($tokens.ReadInt32(0)) -ne 2 -or $tokens.ReadInt32(4) -ne 0){throw 'Film token not released'}
        Write-Output 'New file cleared previous Studio binding'
    }finally{$tokens.Dispose();$film.Dispose()}
}finally{
    if($writer -and $pipe.IsConnected){$writer.WriteLine('{"command":["quit"]}')}
    $pipe.Dispose()
    if(!$player.WaitForExit(5000)){[void]$player.CloseMainWindow()}
    if($player.HasExited){"mpv exit $($player.ExitCode)"}
    if($RendererMismatch -and $panel -and !$panel.WaitForExit(3500)){throw 'Guidance listener outlived mpv'}
    if($PauseCapture -and $oldPolicy){[IO.File]::WriteAllBytes($policy,$oldPolicy)}
}
