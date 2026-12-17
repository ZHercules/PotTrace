# Runs only against an isolated test build under out. No real viewing history.
param([Parameter(Mandatory=$true)][string]$Directory,[Parameter(Mandatory=$true)][string]$Video,[switch]$BodyFixture)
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
function Show-State([string]$Step) {
    $feedback=(Get-Control Feedback).Current.Name
    $status='no channel'
    try {
        $map=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Face5.$($player.Id).$created")
        $view=$map.CreateViewAccessor(0,15800,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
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
                $snapshot="status={0} rendered={1} meshes={2} identity={3} body={4} ack={5} letter={6} flags={7}" -f $view.ReadInt32(40),$view.ReadInt32(52),$view.ReadInt32(120),$view.ReadInt32(124),$view.ReadInt32(15796),$view.ReadInt32(84),$view.ReadByte(15760),$view.ReadInt32(132)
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
    $map=[IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\PotTrace.Face5.$($player.Id).$created")
    $view=$map.CreateViewAccessor(0,15800,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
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
function Switch-Control([string]$Name) {
    (Get-Control $Name).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
}
function Set-Control([string]$Name,[double]$Value) {
    (Get-Control $Name).GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).SetValue($Value)
}
$argsList=@("--input-ipc-server=\\.\pipe\$ipc",'--no-osc','--ao=null','--geometry=720x405+30+30','--pause',
            ('--log-file="'+$root+'\playback.log"'),('--'),('"'+$media+'"'))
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
    (Get-Control SwitchEffect).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 950
    Show-State 'paused basic'
    Measure-Adjustment 48
    Start-Sleep -Milliseconds 600
    Show-State 'paused lift'
    Switch-Control Precise
    Start-Sleep -Milliseconds 3200
    Show-State 'paused face'
    Switch-Control Mesh
    Start-Sleep -Milliseconds 700
    Show-State 'paused mesh'
    Switch-Control PersonSync
    Start-Sleep -Milliseconds 1600
    Show-State 'paused sync'
    (Get-Control BodyGroup).GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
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
}
