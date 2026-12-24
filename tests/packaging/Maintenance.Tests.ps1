$repo=[IO.Path]::GetFullPath("$PSScriptRoot\..\..")
. "$repo\packaging\Language.ps1"
. "$repo\packaging\CommonDiagnostics.ps1"
. "$repo\packaging\PackageResources.ps1"
Describe 'Maintenance plan' {
 BeforeEach {
  $state=[pscustomobject]@{Version='0.3.4';Product='Standard';Edition='Full';Components=@('Core');Variant='win11';Channel='dev'}
  $index=[pscustomobject]@{Format=1;Player='potplayer';Version='0.4.2';Minimum='0.3.4';Variant='win11';Channel='dev';Architecture='x64';PackageKind='Update';History=2;Targets=@(
   [pscustomobject]@{Product='Standard';Edition='Full'},[pscustomobject]@{Product='Studio';Edition='Full'})}
 }
 It 'takes a direct jump without any intermediate release' {
  $p=Get-MaintenanceTarget $index $state potplayer
  $p.Product | Should Be Standard
  $p.Edition | Should Be Full
  $p.Version | Should Be '0.4.2'
  ($p.Components -join ',')| Should Be 'Core'
 }
 It 'keeps a Studio registration even when only tracking is selected' {
  $state|Add-Member NoteProperty PackageProduct Studio
  $p=Get-MaintenanceTarget $index $state potplayer
  $p.Product|Should Be Studio
  ($p.Components -join ',')|Should Be Core
 }
 It 'accepts both released sources for 0.4.0 and respects a higher index minimum' {
  $state.Version='0.3.3'
  {Get-MaintenanceTarget $index $state potplayer} | Should Throw
  $index.Minimum='0.3.3'
  $index.Version='0.4.0'
  foreach($old in '0.3.3','0.3.4'){
   $state.Version=$old
   (Get-MaintenanceTarget $index $state potplayer).Version | Should Be '0.4.0'
   (Get-InstallVersionPlan '0.4.0' $state).Status | Should Be Pass
  }
 }
 It 'requires a supported source even if the index has a lower minimum' {
  $state.Version='0.3.3-rc.1'
  $index.Minimum='0.3.2'
  {Get-MaintenanceTarget $index $state potplayer} | Should Throw
  {Assert-ForwardVersion '0.4.0' $state} | Should Throw
  $state.Version='0.4.0'
  {Assert-ForwardVersion '0.3.4' $state} | Should Throw
  (Get-InstallVersionPlan '0.3.4' $state).Status | Should Be Fail
 }
 It 'offers cleanup only for verified ordinary data' {
  $dir="$TestDrive\preview"
  [void][IO.Directory]::CreateDirectory($dir)
  $owner='a'*64
  [IO.File]::WriteAllText("$dir\pottrace-owner.json",(@{Owner=$owner}|ConvertTo-Json))
  (Get-SetupCleanupPreview $dir $owner).KeepData | Should Be $true
  (Get-SetupCleanupPreview $dir $owner -Requested).KeepData | Should Be $false
  (Get-SetupCleanupPreview $dir 'another' -Requested).Allowed | Should Be $false
  [IO.File]::WriteAllText("$dir\privacy.json",'{}')
  (Get-SetupCleanupPreview $dir $owner).CanDelete | Should Be $false
  (Get-SetupCleanupPreview $dir $owner -Requested).KeepData | Should Be $true
  (Get-SetupCleanupPreview $dir $owner -Requested).Allowed | Should Be $false
 }
 It 'binds cleanup to the reviewed registration, directory, owner and file list' {
  $dir="$TestDrive\review"
  [void][IO.Directory]::CreateDirectory($dir)
  [IO.File]::WriteAllText("$dir\pottrace-owner.json",'{"Owner":"sample"}')
  [IO.File]::WriteAllText("$dir\capture-policy.json",'{}')
  $approval=(Get-SetupCleanupPreview $dir sample -Registration 'record').Cleanup
  [IO.File]::WriteAllText("$dir\pottrace.db",'new')
  {Assert-SetupCleanup $dir sample -Registration 'record' -Approval $approval}|Should Throw
  [IO.File]::Delete("$dir\pottrace.db")
  {Assert-SetupCleanup $dir sample -Registration 'changed' -Approval $approval}|Should Throw
  [IO.File]::WriteAllText("$dir\pottrace-owner.json",'{"Owner":"other"}')
  {Assert-SetupCleanup $dir other -Registration 'record' -Approval $approval}|Should Throw
  [IO.File]::WriteAllText("$dir\pottrace-owner.json",'{"Owner":"sample"}')
  [IO.File]::Delete("$dir\capture-policy.json")
  {Assert-SetupCleanup $dir sample -Registration 'record' -Approval $approval}|Should Throw
  Assert-SetupCleanup $dir sample -Registration 'record' -Approval $approval -Restored
  $alternate="$TestDrive\alternate"
  [void][IO.Directory]::CreateDirectory($alternate)
  [IO.File]::WriteAllText("$alternate\pottrace-owner.json",'{"Owner":"sample"}')
  {Assert-SetupCleanup $alternate sample -Registration 'record' -Approval $approval -Restored}|Should Throw
  [IO.File]::WriteAllText("$dir\settings.json",'{}')
  {Assert-SetupCleanup $dir sample -Registration 'record' -Approval $approval -Restored}|Should Throw
 }
 It 'rejects unsupported source versions, variant switches and downgrades' {
  foreach($v in '0.3.2-rc.1','0.4.2','1.0.0','junk'){
   $state.Version=$v
   {Get-MaintenanceTarget $index $state potplayer}|Should Throw
  }
  $state.Version='0.3.4'
  (Get-MaintenanceTarget $index $state potplayer).Version|Should Be '0.4.2'
  {Get-MaintenanceTarget $index $state mpv}|Should Throw
  $index.Variant='win10'
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
 }
 It 'upgrades only a same-version Standard install and preserves the runtime' {
  $index.PackageKind='Upgrade'
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
  $index.Version=$state.Version='0.4.0'
  $p=Get-MaintenanceTarget $index $state potplayer -Components Body
  ($p.Components -join ',')|Should Be 'Core,Beauty,Face,Body'
  $p.Product|Should Be 'Studio'
  $state.Edition='Lite'
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
 }
 It 'rejects broken Standard registrations instead of resetting the component list' {
  $index.PackageKind='Upgrade'
  $index.Version=$state.Version
  $state.Components=@('Core','Face')
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
 }
 It 'detects changed executable bytes in the previous activation before retirement' {
  $app="$TestDrive\old"
  [void][IO.Directory]::CreateDirectory($app)
  [IO.File]::WriteAllText("$app\PotTrace.exe",'app')
  $record=@{ActiveDirectory=$app;AppFiles=@("$app\PotTrace.exe","$TestDrive\inactive\file")}
  $before=Get-SetupAppDigest $record
  $before.Length|Should Be 64
  [IO.File]::WriteAllText("$app\PotTrace.exe",'modified')
  (Get-SetupAppDigest $record) | Should Not Be $before
 }
 It 'resumes Lite choices in a matching Full package only' {
  $from=Join-Path $TestDrive 'Lite'
  $to=Join-Path $TestDrive 'Full'
  foreach($folder in $from,$to){
   [void][IO.Directory]::CreateDirectory($folder)
   $edition=[IO.Path]::GetFileName($folder)
   $meta=@{Version='0.3.5';Product='Studio';Variant='win11';Edition=$edition;Channel='dev';CaptureBackend='DirectShow'}
   [IO.File]::WriteAllText("$folder\manifest.json",($meta|ConvertTo-Json))
   [IO.File]::WriteAllText("$folder\QuickSetup.ps1",'manager')
  }
  Assert-SetupFullPackage $from $to potplayer
  {Assert-SetupFullPackage $from $to mpv}|Should Throw
  [IO.File]::WriteAllText("$to\QuickSetup.ps1",'unrelated')
  {Assert-SetupFullPackage $from $to potplayer}|Should Throw
  [IO.File]::WriteAllText("$to\QuickSetup.ps1",'manager')
  $meta.Version='0.3.6'
  [IO.File]::WriteAllText("$to\manifest.json",($meta|ConvertTo-Json))
  {Assert-SetupFullPackage $from $to potplayer}|Should Throw
 }
 It 'persists a private interruption marker and never reuses stale ownership' {
  $player=Join-Path $TestDrive 'interrupted'
  [void][IO.Directory]::CreateDirectory($player)
  $journal=Start-SetupChange $player mpv Apply ([Guid]::NewGuid().ToString('N'))
  Set-SetupStep $journal 'Switch'
  {Start-SetupChange $player mpv Apply ([Guid]::NewGuid().ToString('N'))}|Should Throw
  {Assert-SetupIdle $player mpv}|Should Throw
  Assert-SetupIdle $player potplayer
  $record=Get-Content -LiteralPath $journal.Path -Raw|ConvertFrom-Json
  $record.Step|Should Be 'Switch'
  $record.Operation|Should Be 'Apply'
  ([IO.File]::ReadAllText($journal.Path).Contains($player))|Should Be $false
  $clone=$journal.Clone()
  $clone.Token=[guid]::NewGuid().ToString('N')
  {Complete-SetupChange $clone}|Should Throw
  {Assert-SetupIdle $player mpv}|Should Throw
  Complete-SetupChange $journal
  Assert-SetupIdle $player mpv
 }
 It 'does not offer cleanup or run a legacy history probe on protected data' {
  $d=Join-Path $TestDrive 'protected'
  [void][IO.Directory]::CreateDirectory($d)
  [IO.File]::WriteAllText("$d\pottrace-owner.json",'{"Owner":"test"}')
  [IO.File]::WriteAllText("$d\privacy.enabled",'PTC1')
  [IO.File]::WriteAllText("$d\pottrace.db",'preserve')
  {Assert-SetupCleanup $d 'test'}|Should Throw
  {Assert-SetupHistory "$d\app" $d}|Should Throw
  [void][IO.Directory]::CreateDirectory("$d\app")
  [IO.File]::WriteAllText("$d\app\PotTrace.runtimeconfig.json",'{"runtimeOptions":{"configProperties":{"PotTrace.HistoryFormat":"PTC1"}}}')
  foreach($name in 'libsodium.dll','e_sqlcipher.dll','PotTrace.Storage.dll'){[IO.File]::WriteAllText("$d\app\$name",'fixture')}
  Assert-SetupHistory "$d\app" $d
  [IO.File]::ReadAllText("$d\pottrace.db") | Should Be 'preserve'
 }
 It 'detects busy history before changing filters, shortcuts or the player' {
  $d=Join-Path $TestDrive 'locked'
  [void][IO.Directory]::CreateDirectory($d)
  [IO.File]::WriteAllText("$d\pottrace-owner.json",'{"Owner":"test"}')
  $busy=[IO.File]::Open("$d\pottrace.db",'Create','ReadWrite','None')
  try{{Assert-SetupCleanup $d 'test'}|Should Throw}finally{$busy.Dispose()}
  Assert-SetupCleanup $d 'test'
 }
 It 'fails closed on ambiguous records and future database contracts' {
  {Get-MaintenanceTarget $index $null potplayer}|Should Throw
  $index.History=77
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
  $index.History=2
  $index.Targets+=@($index.Targets[0])
  {Get-MaintenanceTarget $index $state potplayer}|Should Throw
 }
 It 'previews removed features without treating a renderer warning as a tracking failure' {
  $state.Product='Studio';$state.Components=@('Core','Beauty','Face')
  $report=@{Checks=@(@{Id='System';Status='Warn';Scope='Core'},@{Id='Runtime';Status='Fail';Scope='Core'},@{Id='Graphics';Status='Fail';Scope='Studio'})}
  $plan=Get-SetupPreview $report $state Core
  ($plan.Removed -join ',')|Should Be 'Beauty,Face'
  $plan.Blocker.Id|Should Be Runtime
  $report.Checks=$report.Checks[0,2]
  (Get-SetupPreview $report $state Core).Allowed|Should Be $true
  (Get-SetupPreview $report $state @('Core','Beauty')).Allowed|Should Be $false
 }
 It 'permits only known files from an owned data root and never enumerates personal subfolders' {
  $d=Join-Path $TestDrive 'history'
  [void][IO.Directory]::CreateDirectory("$d\notes")
  foreach($file in 'pottrace.db','notes\settings.json','prefs.json','settings.json','capture-policy.json','pottrace.db.before-v2-0123456789abcdef0123456789abcdef'){
   [IO.File]::WriteAllText("$d\$file",'fixture')
  }
  $names=@(Get-SetupDataFiles $d |ForEach-Object {[IO.Path]::GetFileName($_)}|Sort-Object)
  ($names -join ',')|Should Be 'capture-policy.json,pottrace.db,settings.json'
 }
}
