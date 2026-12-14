param(
 [string]$Version='0.2.1',
 [ValidateSet('Both','Lite','Full')][string]$Edition='Both'
)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot -Parent
if($Version -notmatch '^\d+\.\d+\.\d+([-a-z0-9.]*)?$'){throw 'Invalid version'}
$editions=@('Lite','Full') | Where-Object {$Edition -eq 'Both' -or $_ -eq $Edition}
$base=Join-Path $repo "artifacts\v$Version-win11-x64-potplayer-dev"
foreach($kind in $editions){
 $path="$base-$($kind.ToLowerInvariant())"
 foreach($output in $path,($path+'.zip'),($path+'.zip.sha256')){
  if(Test-Path -LiteralPath $output){throw "Package output already exists: $output"}
 }
}

function Publish-PotTraceEdition([string]$Kind){
 $package="$base-$($Kind.ToLowerInvariant())"
 $app=Join-Path $package 'app'
 $plugin=Join-Path $package 'plugin'
 $full=$Kind -eq 'Full'
 $arguments=@('publish','src/PotTrace.App','-c','Release','-r','win-x64',
  '--self-contained',$full.ToString().ToLowerInvariant(),"-p:Version=$Version",
  '-p:PublishSingleFile=false','-p:NuGetLockFilePath=obj/publish.packages.lock.json','--output',$app)
 if($full){$arguments+='-p:SatelliteResourceLanguages=zh-Hans'}
 & "$PSScriptRoot\dotnet.ps1" -Arguments $arguments
 if($LASTEXITCODE -ne 0){throw "$Kind publish failed"}

 New-Item -ItemType Directory -Path $plugin -Force | Out-Null
 Copy-Item -LiteralPath 'out\collector\Release\PotTrace.Collector.ax','out\native\Release\PotTrace.Bridge.dll','plugin\PlaybackStatistics - PotTrace.as' -Destination $plugin
 Copy-Item -LiteralPath 'out\deps\directshow-baseclasses\LICENSE' -Destination (Join-Path $app 'DirectShow-baseclasses-LICENSE.txt')
 Copy-Item -LiteralPath 'packaging\Install.ps1','packaging\Uninstall.ps1','packaging\QuickSetup.ps1','packaging\CollectorConfig.ps1','packaging\快速安装.cmd','packaging\快速卸载.cmd' -Destination $package
 Copy-Item -LiteralPath 'docs\installation.md' -Destination (Join-Path $package '安装说明.md')
 Copy-Item -LiteralPath 'docs\stable-validation.md' -Destination (Join-Path $package '验收记录.md')

 Get-ChildItem $app -Filter '*.pdb' -File | ForEach-Object {Remove-Item -LiteralPath $_.FullName}
 $files=Get-ChildItem $app,$plugin -File -Recurse | ForEach-Object {
  @{Path=$_.FullName.Substring($package.Length+1).Replace('\','/');Sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash}
 }
 @{CaptureBackend='DirectShow';Version=$Version;Edition=$Kind;Files=@($files)} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $package 'manifest.json') -Encoding UTF8
 & python "$PSScriptRoot\check-package-paths.py" $package
 if($LASTEXITCODE -ne 0){throw "$Kind release path check failed"}

 $zip=$package+'.zip'
 Compress-Archive -LiteralPath $package -DestinationPath $zip
 $digest=(Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
 "$digest  $([IO.Path]::GetFileName($zip))" | Set-Content -LiteralPath ($zip+'.sha256') -Encoding ASCII
 Write-Output "Package: $zip"
 Write-Output "SHA-256: $digest"
}

Push-Location $repo
try{
 & "$PSScriptRoot\build.ps1" -Configuration Release
 foreach($kind in $editions){Publish-PotTraceEdition $kind}
 if($Edition -eq 'Both'){
  & python "$repo\tests\packaging\verify_editions.py" $Version
  if($LASTEXITCODE -ne 0){throw 'Dual package verification failed'}
 }
}finally{Pop-Location}
