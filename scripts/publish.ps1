param(
 [string]$Version='0.3.4',
 [ValidateSet('Standard','Studio','All')][string]$Product='All',
 [string]$ReShadeInclude,
 [string]$OfflineSetup,
 [ValidateSet('Both','Lite','Full')][string]$Edition='Both',
 [switch]$Win10Compat
)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot -Parent
if($Version -notmatch '^\d+\.\d+\.\d+([-a-z0-9.]*)?$'){throw 'Invalid version'}
$editions=@('Lite','Full') | Where-Object {$Edition -eq 'Both' -or $_ -eq $Edition}
if($Win10Compat -and ($Product -ne 'Studio' -or $Edition -ne 'Full')){
 throw 'Use -Product Studio -Edition Full for the dedicated Windows 10 compatibility package.'
}
$variant=if($Win10Compat){'win10'}else{'win11'}
$base=Join-Path $repo "artifacts\v$Version-$variant-x64-potplayer-dev"
$plans=foreach($productName in 'Standard','Studio'){
 if($Product -ne 'All' -and $Product -ne $productName){continue}
 foreach($kind in $editions){
  if($productName -eq 'Studio' -and $kind -eq 'Full' -and !$OfflineSetup){
   if($Product -eq 'Studio' -and $Edition -eq 'Full'){throw 'Studio Full requires -OfflineSetup'}
   continue
  }
  $path="$base-$($productName.ToLowerInvariant())-$($kind.ToLowerInvariant())"
  foreach($output in $path,($path+'.zip'),($path+'.zip.sha256')){
   if(Test-Path -LiteralPath $output){throw "Package output already exists: $output"}
  }
  [pscustomobject]@{Path=$path;Kind=$kind;Product=$productName}
 }
}

function Publish-PotTraceEdition([string]$Kind,[string]$ProductName,[string]$Package){
 $app=Join-Path $package 'app'
 $plugin=Join-Path $package 'plugin'
 $full=$Kind -eq 'Full'
 $arguments=@('publish','src/PotTrace.App','-c','Release','-r','win-x64',
  '--self-contained',$full.ToString().ToLowerInvariant(),"-p:Version=$Version",
  '-p:PublishSingleFile=false','-p:NuGetLockFilePath=obj/publish.packages.lock.json','--output',$app)
 if($full){$arguments+='-p:SatelliteResourceLanguages=zh-Hans'}
 # Changing CETCompat alone does not invalidate the SDK's cached apphost.
 # Keep both hosts and their outputs separate across variants and editions.
 $arguments+=@("-p:IntermediateOutputPath=obj/publish-$variant-$Kind/","-p:OutputPath=bin/publish-$variant-$Kind/")
 if($Win10Compat){$arguments+='-p:CETCompat=false'}
 & "$PSScriptRoot\dotnet.ps1" -Arguments $arguments
 if($LASTEXITCODE -ne 0){throw "$Kind publish failed"}

 New-Item -ItemType Directory -Path $plugin -Force | Out-Null
 Copy-Item -LiteralPath 'out\collector\Release\PotTrace.Collector.ax','out\native\Release\PotTrace.Bridge.dll','plugin\PlaybackStatistics - PotTrace.as' -Destination $plugin
 Copy-Item -LiteralPath 'out\deps\directshow-baseclasses\LICENSE' -Destination (Join-Path $app 'DirectShow-baseclasses-LICENSE.txt')
 $setupFiles=@('Install.cmd','Manage.cmd','Check.cmd','Uninstall.cmd','Language.ps1','Setup.en-US.json',
  'Compatibility.ps1','CommonDiagnostics.ps1','Environment.ps1','Maintenance.ps1','SetupUI.ps1','ReleaseVersion.cs','RendererRepair.ps1','StudioProfile.cs','GraphicsProbe.cs','Components.ps1','PackageResources.ps1',
  'Rollback.ps1','Manager.ps1','Manager.xaml','Install.ps1','Uninstall.ps1','QuickSetup.ps1','CollectorConfig.ps1',
  '组件管理.cmd','快速安装.cmd','快速卸载.cmd','兼容性检测.cmd')
 Copy-Item -LiteralPath 'README.md','README_EN.md' -Destination $package
 foreach($name in $setupFiles){Copy-Item -LiteralPath "packaging\$name" -Destination $package}
 Copy-Item -LiteralPath 'docs\installation.md' -Destination (Join-Path $package '安装说明.md')
 Copy-Item -LiteralPath 'docs\stable-validation.md' -Destination (Join-Path $package '验收记录.md')

 Get-ChildItem $app -Filter '*.pdb' -File | ForEach-Object {Remove-Item -LiteralPath $_.FullName}
 $sources=@($app,$plugin)
 if($ProductName -eq 'Studio'){
  $studio=Join-Path $package 'studio'
  $output=Join-Path $repo "out\studio-panel-$variant-$Kind"
  $panelArgs=$arguments.Clone()
  $panelArgs[1]='probes/BeautyProbe/Preview'
  $panelArgs[$panelArgs.IndexOf($app)]=$output
  & "$PSScriptRoot\dotnet.ps1" -Arguments $panelArgs
  if($LASTEXITCODE){throw 'Studio panel publish failed'}
  [void][IO.Directory]::CreateDirectory($studio)
  # Two apphosts share the same .NET Desktop + SQLite runtime in the active version.
  foreach($file in Get-ChildItem -LiteralPath $output -File -Recurse){
   $relative=$file.FullName.Substring($output.Length+1)
   if($file.Extension -eq '.pdb'){continue}
   if($relative -like 'PotTrace.BeautyPreview.*'){Copy-Item -LiteralPath $file.FullName -Destination $studio}
   elseif(!(Test-Path -LiteralPath "$app\$relative") -or (Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath "$app\$relative").Hash){
    throw "Panel dependency not shared by core: $relative"
   }
  }
  foreach($name in 'PotTrace.FaceHost.exe','PotTrace.StudioStart.dll','PotTraceFace.addon64'){
   Copy-Item -LiteralPath "out\beauty\Release\$name" -Destination $studio
  }
  $catalogArgs=@($studio,$ReShadeInclude)
  if($full){$catalogArgs+=@('--offline-setup',$OfflineSetup)}
  & python "$PSScriptRoot\studio-assets.py" @catalogArgs
  if($LASTEXITCODE){throw 'Studio resource catalog failed'}
  $sources+=$studio
 }
 foreach($folder in $sources){
  $scriptPath=Join-Path $folder 'PlaybackStatistics - PotTrace.as'
  if(!(Test-Path -LiteralPath $scriptPath)){continue}
  $label=if($folder -eq $plugin){'Standard'}else{'Studio'}
  $scriptText=[IO.File]::ReadAllText($scriptPath).Replace('return "0.1.0";','return "'+$Version+'";')
  $scriptText=$scriptText.Replace('Local playback history and statistics',"PotTrace $label - Local playback history and statistics")
  [IO.File]::WriteAllText($scriptPath,$scriptText,[Text.UTF8Encoding]::new($false))
 }
 $files=Get-ChildItem -LiteralPath $sources -File -Recurse | ForEach-Object {
  @{Path=$_.FullName.Substring($package.Length+1).Replace('\','/');Sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash}
 }
 @{Product=$ProductName;Channel='dev';Variant=$variant;HistoryProbe=$true;CaptureBackend='DirectShow';Version=$Version;Edition=$Kind;Files=@($files)} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $package 'manifest.json') -Encoding UTF8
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
 if($plans.Product -contains 'Studio'){
  if(!$ReShadeInclude -or !(Test-Path -LiteralPath '.tools\beauty-runtime\onnxruntime_c_api.h')){throw 'Provide -ReShadeInclude and prepare the pinned model dependencies first.'}
  $ReShadeInclude=(Resolve-Path -LiteralPath $ReShadeInclude).Path
  & "$PSScriptRoot\test-beauty.ps1" -ReShadeInclude $ReShadeInclude
 }
 foreach($plan in $plans){Publish-PotTraceEdition $plan.Kind $plan.Product $plan.Path}
 & python "$repo\tests\packaging\verify_editions.py" $Version --packages $plans.Path
 if($LASTEXITCODE -ne 0){throw 'Package verification failed'}
}finally{Pop-Location}
