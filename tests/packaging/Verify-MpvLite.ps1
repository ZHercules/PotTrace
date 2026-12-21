# Use the local .NET SDK only for this test process. The player's original
# installation and both active profiles remain untouched.
param(
    [Parameter(Mandatory=$true)][string]$MpvDirectory,
    [Parameter(Mandatory=$true)][string]$AssetDirectory,
    [Parameter(Mandatory=$true)][string]$Version,
    [switch]$CheckDownload
)
$ErrorActionPreference='Stop'
$repo=(Resolve-Path "$PSScriptRoot\..\..").Path
$base="$repo\artifacts\v$Version-win11-x64-mpv-dev"
$case="$repo\out\mpv-lite-$([guid]::NewGuid().ToString('N'))"
$cache="$case\test assets"
$standard="$base-standard-lite"
$studio="$base-studio-lite"
$oldRoot=$env:DOTNET_ROOT_X64
$original=(Get-FileHash -LiteralPath "$MpvDirectory\mpv.exe").Hash
[void][IO.Directory]::CreateDirectory($cache)
function Assert-Rejection([scriptblock]$Operation,[string]$Reason) {
    $errorText=$null
    try{& $Operation}catch{$errorText=$_.Exception.Message}
    if(!$errorText -or $errorText -notmatch $Reason){throw "Expected $Reason. Got $errorText"}
    if(@(Get-ChildItem -LiteralPath $case -Filter 'reject*').Count){throw 'Rejected setup left files behind'}
    "Rejected as expected: $Reason"
}
try {
    $env:DOTNET_ROOT_X64=$cache
    Assert-Rejection { & "$standard\Install.ps1" -MpvDirectory $MpvDirectory -Destination "$case\reject" } 'Desktop Runtime x64'
    $env:DOTNET_ROOT_X64="$repo\.tools\dotnet"
    $options=@{MpvDirectory=$MpvDirectory;AcceptMetrics=$true;AssetDirectory=$cache;Destination="$case\reject"}
    Assert-Rejection { & "$studio\Install.ps1" @options } 'ReShade_Setup'
    [IO.File]::WriteAllText("$cache\ReShade64.dll",'bad dll')
    Assert-Rejection { & "$studio\Install.ps1" @options } 'libmediapipe.dll'
    $models=Get-Content -Raw -Encoding UTF8 -LiteralPath "$studio\payload\app\Assets.json"|ConvertFrom-Json
    foreach($model in $models){[IO.File]::WriteAllText("$cache\$($model.Name)",'bad model')}
    Assert-Rejection { & "$studio\Install.ps1" @options } 'ReShade64.dll'
    & "$standard\Install.ps1" -MpvDirectory $MpvDirectory -Destination "$case\Standard"
    & "$studio\Install.ps1" -MpvDirectory $MpvDirectory -Destination "$case\Studio" -AssetDirectory $AssetDirectory -AcceptMetrics
    foreach($item in $models){
        $file="$case\Studio\app\models\$($item.Name)"
        if((Get-FileHash -LiteralPath $file).Hash -ne $item.Hash){throw "Invalid $file"}
    }
    if((Get-FileHash -LiteralPath "$case\Studio\app\ReShade64.dll").Hash -ne '3077d9683d2a567dc86c2d936d817b6e9cb7bdd31f060eb8223f6abd6addc75b'){throw 'Bad graphics runtime'}
    Copy-Item -LiteralPath "$case\Studio\app\ReShade64.dll" -Destination $cache -Force
    Assert-Rejection { & "$studio\Install.ps1" @options } 'libmediapipe.dll'
    foreach($sku in 'Standard','Studio'){
        if(Test-Path -LiteralPath "$case\$sku\app\coreclr.dll"){throw 'Unexpected bundled runtime'}
        if((Get-FileHash -LiteralPath "$case\$sku\mpv.exe").Hash -ne $original){throw 'Unexpected player'}
        if((((Get-ChildItem -LiteralPath "$case\$sku\Data" -Force).Name | Sort-Object) -join ',') -ne 'capture-policy.json,pottrace-owner.json'){throw 'Unexpected history'}
    }
    if((Get-Content "$case\Studio\app\mpv.id") -eq (Get-Content "$case\Standard\app\mpv.id")){throw 'Shared channel'}
    if($CheckDownload){
        $online="$case\partial cache"
        [void][IO.Directory]::CreateDirectory($online)
        Copy-Item -LiteralPath "$case\Studio\app\ReShade64.dll" -Destination $online
        foreach($item in $models){
            if($item.Name -ne 'SFace-LICENSE'){
                Copy-Item -LiteralPath "$case\Studio\app\models\$($item.Name)" -Destination $online
            }
        }
        & "$studio\Install.ps1" -MpvDirectory $MpvDirectory -Destination "$case\Online" -AssetDirectory $online -AcceptMetrics -DownloadModels
        if((Get-FileHash "$case\Online\app\models\SFace-LICENSE").Hash -ne (Get-FileHash "$case\Studio\app\models\SFace-LICENSE").Hash){throw 'Download mismatch'}
        'Optional dependency download verified'
    }
    Write-Output "Verified $case"
}finally{$env:DOTNET_ROOT_X64=$oldRoot}
