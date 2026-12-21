# Creates a new portable folder only. No registry, associations or existing profiles.
[CmdletBinding()]
param(
    [string]$MpvDirectory, [string]$Destination, [switch]$AcceptMetrics,
    [string]$AssetDirectory, [switch]$DownloadModels, [string[]]$Components, [switch]$ConfigureEnvironment,[switch]$StartMenuShortcut
)
$ErrorActionPreference='Stop'
$zh=[Globalization.CultureInfo]::CurrentUICulture.TwoLetterISOLanguageName -eq 'zh'
function Get-Text([string]$Chinese,[string]$English){if($zh){$Chinese}else{$English}}
$interactiveSetup=!$MpvDirectory
if($interactiveSetup){$MpvDirectory=Read-Host (Get-Text '输入 mpv x64 的目录或 mpv.exe 路径' 'Path to mpv x64 folder or mpv.exe')}
$source=Get-Item -LiteralPath $MpvDirectory.Trim().Trim('"')
if(!$source.PSIsContainer){if($source.Name -ne 'mpv.exe'){throw 'Expected mpv.exe'};$source=$source.Directory}
. "$PSScriptRoot\MpvDiagnostics.ps1"
Set-SetupLanguage auto
$original=Read-MpvBundle
$bundle=Select-MpvBundle $original $Components
$manifest=$bundle.Manifest
$files=$bundle.Files
$studio=$bundle.Studio
$lite=$bundle.Lite
if(!$Destination){$Destination=Join-Path $source.FullName "PotTrace-mpv-$($manifest.Product)"}
$Destination=[IO.Path]::GetFullPath($Destination)
if($Destination.StartsWith('\\') -or (Test-Path -LiteralPath $Destination)){
    throw (Get-Text '需要新的本地目录，已有文件不会覆盖。' 'Choose a new local folder. Existing files will not be overwritten.')
}
Assert-NoRedirect $Destination
$before=Get-MpvCompatibility $source.FullName $bundle -SourceOnly
Assert-MpvReady $before $studio
if('Face' -in $bundle.Selection -and !$AcceptMetrics){
    $answer=Read-Host (Get-Text 'AI 功能使用本机模型。MediaPipe 可能向 Google 发送使用和性能指标。输入 Y 确认' 'AI uses local models. MediaPipe may send usage and performance metrics to Google. Type Y to accept')
    if($answer -ne 'Y'){throw (Get-Text '未安装，可使用 Standard 包。' 'Installation cancelled. Standard is also available.')}
}
if($lite -and $studio){
    if(!$AssetDirectory -and $interactiveSetup){
        $AssetDirectory=Read-Host (Get-Text '输入包含 ReShade_Setup_6.9.0_Addon.exe 或 ReShade64.dll 的资源目录' 'Folder containing ReShade_Setup_6.9.0_Addon.exe or ReShade64.dll')
    }
    if(!$AssetDirectory){throw (Get-Text 'Studio Lite 需要通过 -AssetDirectory 指定图形库资源目录。' 'Studio Lite requires a graphics resource folder. Use -AssetDirectory.')}
    $AssetDirectory=(Get-Item -LiteralPath $AssetDirectory.Trim().Trim('"')).FullName
    if(!(Test-Path -LiteralPath "$AssetDirectory\ReShade64.dll" -PathType Leaf) -and
       !(Test-Path -LiteralPath "$AssetDirectory\ReShade_Setup_6.9.0_Addon.exe" -PathType Leaf)){
        throw (Get-Text '资源目录缺少 ReShade_Setup_6.9.0_Addon.exe 或 ReShade64.dll。' 'Missing ReShade_Setup_6.9.0_Addon.exe or ReShade64.dll in the resource folder.')
    }
    $missing=@($modelFiles | Where-Object {$bundle.Hashes.ContainsKey("app/models/$_") -and !(Test-Path -LiteralPath "$AssetDirectory\$_" -PathType Leaf)})
    if($missing.Count -and !$DownloadModels -and $interactiveSetup){
        $answer=Read-Host (Get-Text '本地模型不全。输入 Y 联网下载缺少的模型及依赖，其他输入取消安装' 'Type Y to download missing AI models and dependencies, or cancel setup')
        $DownloadModels=$answer -eq 'Y'
    }
    if($missing.Count -and !$DownloadModels){throw (Get-SetupText '缺少 {0} ，请选择完整资源目录或允许下载模型。' $missing[0])}
}
$stage="$Destination.new-$([guid]::NewGuid().ToString('N'))"
if(Test-Path -LiteralPath $stage){throw 'Staging folder already exists'}
[void][IO.Directory]::CreateDirectory($stage)
try {
    foreach($item in $files.GetEnumerator()){
        $target=Join-Path $stage $item.Key
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        [IO.File]::Copy($item.Value,$target)
    }
    if($lite -and $studio){
        Install-Resources "$stage\app" $AssetDirectory "$stage\app" $bundle.Selection $DownloadModels.IsPresent $false
    }
    foreach($name in 'mpv.exe','mpv.com','LICENSE.GPL','libbluray-awt-j2se-1.5.1.jar','libbluray-j2se-1.5.1.jar'){
        $file=Join-Path $source.FullName $name
        if([IO.File]::Exists($file)){[IO.File]::Copy($file,"$stage\$name")}
    }
    [IO.File]::WriteAllText("$stage\app\mpv.id",[guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory("$stage\Data")
    [IO.File]::WriteAllText("$stage\Data\capture-policy.json",'{"Enabled":true,"RecordingPaused":false,"Revision":1}')
    $variant=if($original.Manifest.Variant){$original.Manifest.Variant}else{'win11'}
    $channel=if($original.Manifest.Channel){$original.Manifest.Channel}else{'dev'}
    $record=[ordered]@{Product=$manifest.Product;PackageProduct=$original.Manifest.Product;Variant=$variant;Channel=$channel;HistoryProbe=[bool]$original.Manifest.HistoryProbe;Edition=$manifest.Edition;Version=$manifest.Version;Components=$bundle.Selection;Package=''}
    [IO.File]::WriteAllText("$stage\app\installation.json",($record|ConvertTo-Json))
    $marker=@{Id=[IO.File]::ReadAllText("$stage\app\mpv.id");PlayerHash=(Get-FileHash -LiteralPath "$stage\mpv.exe").Hash
        Record=(Get-MpvFileHash "$stage\app\installation.json");Files=@($bundle.Hashes.Keys)}
    [IO.File]::WriteAllText("$stage\Data\pottrace-owner.json",(@{Owner=$marker.Id;PlayerHash=$marker.PlayerHash}|ConvertTo-Json))
    [IO.File]::WriteAllText("$stage\app\mpv-managed.json",($marker|ConvertTo-Json))
    $outputUnsupported=($before.Checks | Where-Object Id -eq Output).Status -eq 'Warn'
    if($studio -and ($outputUnsupported -or $ConfigureEnvironment)){
        # A new portable copy has no pre-existing user renderer. Restore it to mpv defaults.
        [IO.File]::WriteAllText("$stage\portable_config\mpv.conf",'')
    }
    if($ConfigureEnvironment){
        Invoke-SetupEnvironment -Player $stage -Data "$stage\Data" -Backend mpv -Studio ($studio -and !$outputUnsupported)
    }
    $after=Get-MpvCompatibility $stage $bundle
    Assert-MpvReady $after $studio
    # A short-lived Windows file handle can survive the last probe process.
    # Only retry sharing/access errors. Directory.Move never replaces an existing target.
    for($attempt=0;;$attempt++){
        try{[IO.Directory]::Move($stage,$Destination);break}
        catch{
            $reason=$_.Exception.GetBaseException().HResult -band 0xffff
            if($attempt -ge 5 -or $reason -notin 5,32,33 -or (Test-Path -LiteralPath $Destination)){throw}
            Start-Sleep -Milliseconds (60 -shl $attempt)
            Assert-NoRedirect $stage
            Assert-NoRedirect $Destination
        }
    }
    Write-Output (Get-MpvText '安装自检通过，mpv 插件已连接独立测试通道。' 'Self-test passed. The mpv plugin connected to the isolated test channel.')
} finally {
    # Only remove this invocation's private staging directory if activation failed.
    if([IO.Directory]::Exists($stage)){
        $leftover=Get-Item -LiteralPath $stage -Force
        if($leftover.FullName -eq $stage -and $leftover.Parent.FullName -eq [IO.Path]::GetDirectoryName($Destination) -and
            !($leftover.Attributes -band [IO.FileAttributes]::ReparsePoint)){
            Remove-Item -LiteralPath $leftover.FullName -Recurse -Force
        }
    }
}
Write-Output (Get-Text '已创建独立播放器。请用以下程序打开影片' 'Open your videos with the new portable player')
Write-Output "$Destination\mpv.exe"
Write-Output "$Destination\app\PotTrace.exe"
if($StartMenuShortcut){Set-MpvShortcut $Destination $true}
