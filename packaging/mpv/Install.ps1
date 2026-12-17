# Creates a new portable folder only. No registry, associations or existing profiles.
[CmdletBinding()]
param(
    [string]$MpvDirectory, [string]$Destination, [switch]$AcceptMetrics,
    [string]$AssetDirectory, [switch]$DownloadModels
)
$ErrorActionPreference='Stop'
$zh=[Globalization.CultureInfo]::CurrentUICulture.TwoLetterISOLanguageName -eq 'zh'
function Get-Text([string]$Chinese,[string]$English){if($zh){$Chinese}else{$English}}
$interactiveSetup=!$MpvDirectory
if($interactiveSetup){$MpvDirectory=Read-Host (Get-Text '输入 mpv 0.42.0 x64 的目录或 mpv.exe 路径' 'Path to mpv 0.42.0 x64 folder or mpv.exe')}
$source=Get-Item -LiteralPath $MpvDirectory.Trim().Trim('"')
if(!$source.PSIsContainer){if($source.Name -ne 'mpv.exe'){throw 'Expected mpv.exe'};$source=$source.Directory}
$exe=Get-Item -LiteralPath (Join-Path $source.FullName 'mpv.exe')
if($exe.VersionInfo.ProductName -ne 'mpv' -or $exe.VersionInfo.ProductVersion -notmatch '^v?0\.42\.0$'){
    throw (Get-Text '此预览版适配 mpv 0.42.0 x64。' 'This preview targets mpv 0.42.0 x64.')
}
$reader=[IO.BinaryReader]::new($exe.OpenRead())
try {
    $reader.BaseStream.Position=0x3c
    $reader.BaseStream.Position=$reader.ReadInt32()
    if($reader.ReadInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664){throw 'Expected Windows x64 mpv'}
} finally {$reader.Dispose()}
$manifest=Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
if($manifest.Player -ne 'mpv' -or $manifest.Product -notin 'Standard','Studio' -or $manifest.Edition -notin 'Lite','Full'){throw 'Invalid package'}
if(!$Destination){$Destination=Join-Path $source.FullName "PotTrace-mpv-$($manifest.Product)"}
$Destination=[IO.Path]::GetFullPath($Destination)
if($Destination.StartsWith('\\') -or (Test-Path -LiteralPath $Destination)){
    throw (Get-Text '需要新的本地目录，已有文件不会覆盖。' 'Choose a new local folder. Existing files will not be overwritten.')
}
$base=[IO.Path]::GetFullPath("$PSScriptRoot\payload\")
$files=@{}
foreach($file in $manifest.Files){
    $path=[IO.Path]::GetFullPath((Join-Path $base $file.Path))
    if(!$path.StartsWith($base,[StringComparison]::OrdinalIgnoreCase) -or
        $file.Path -notmatch '^[\w./-]+$' -or $file.Path.Contains('..') -or
        [IO.Path]::IsPathRooted($file.Path) -or
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $file.Sha256){throw "Invalid file: $($file.Path)"}
    $files.Add($file.Path,$path)
}
foreach($key in 'app/PotTrace.exe','portable_config/scripts/PotTrace.dll','app/installation.json'){
    if(!$files.ContainsKey($key)){throw "Missing $key"}
}
$info=Get-Content -LiteralPath $files['app/installation.json'] -Raw -Encoding UTF8 | ConvertFrom-Json
if($info.Product -ne $manifest.Product -or $info.Edition -ne $manifest.Edition -or $info.Version -ne $manifest.Version){
    throw 'Inconsistent package metadata'
}
$lite=$manifest.Edition -eq 'Lite'
$studio=$manifest.Product -eq 'Studio'
foreach($key in 'app/coreclr.dll','app/hostfxr.dll','app/PresentationFramework.dll'){
    if($files.ContainsKey($key) -eq $lite){throw "Runtime mismatch: $key"}
}
if($studio){
    foreach($key in 'app/PotTrace.BeautyPreview.exe','app/PotTrace.FaceHost.exe','PotTraceFace.addon64','ReShade.ini'){
        if(!$files.ContainsKey($key)){throw "Missing $key"}
    }
    if($lite -ne $files.ContainsKey('app/Assets.json') -or $lite -eq $files.ContainsKey('app/ReShade64.dll')){
        throw 'Invalid Studio resources'
    }
}
if($lite){
    . "$PSScriptRoot\Language.ps1"
    . "$PSScriptRoot\PackageResources.ps1"
    Set-SetupLanguage auto
    Assert-LiteRuntime "$base\app"
}
if($manifest.Product -eq 'Studio' -and !$AcceptMetrics){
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
    $missing=@($modelFiles | Where-Object {!(Test-Path -LiteralPath "$AssetDirectory\$_" -PathType Leaf)})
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
        Install-Resources "$stage\app" $AssetDirectory "$stage\app" @('Face','Body','Person') $DownloadModels.IsPresent $false
    }
    foreach($name in 'mpv.exe','mpv.com','LICENSE.GPL','libbluray-awt-j2se-1.5.1.jar','libbluray-j2se-1.5.1.jar'){
        $file=Join-Path $source.FullName $name
        if([IO.File]::Exists($file)){[IO.File]::Copy($file,"$stage\$name")}
    }
    [IO.File]::WriteAllText("$stage\app\mpv.id",[guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory("$stage\Data")
    [IO.Directory]::Move($stage,$Destination)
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
