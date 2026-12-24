# Shared by Windows PowerShell 5.1 setup, the offline bootstrap and the managers.
function Get-MaintenanceTarget($Index,$State,[string]$Player,[string[]]$Components){
 if(!$State -or $State.Product -cnotin 'Standard','Studio' -or $State.Edition -cnotin 'Lite','Full'){
  throw '[Record] Repair the existing installation or use a complete setup package.'
 }
 $product=if($State.PackageProduct){$State.PackageProduct}else{$State.Product}
 $variant=if($State.Variant){$State.Variant}else{'win11'}
 $channel=if($State.Channel){$State.Channel}else{'dev'}
 if($Index.Format -ne 1 -or $Index.History -ne 2 -or $Index.Player -cne $Player -or
    $Player -cnotin 'potplayer','mpv' -or $Index.Architecture -cne 'x64' -or
    $Index.Channel -cne $channel -or $channel -cnotin 'stable','dev' -or
    $Index.Variant -cne $variant -or $variant -cnotin 'win10','win11' -or
    $product -cnotin 'Standard','Studio' -or ($State.Product -eq 'Studio' -and $product -ne 'Studio')){
  throw '[Build] Incompatible player, variant, channel or history format.'
 }
 $order=Get-InstallVersionPlan $Index.Version $State
 if($order.Status -eq 'Fail' -or $order.Action -notin 'Same','Upgrade' -or
    ![PotTrace.Versioning.ReleaseVersion]::IsValid($Index.Minimum) -or
    [PotTrace.Versioning.ReleaseVersion]::Compare($State.Version,$Index.Minimum) -lt 0){
  throw '[Version] Unsupported source. Check the minimum version or use a compatible full installer.'
 }
 $features=@('Core','Beauty','Face','Body','Person')
 $selection=@($State.Components)
 if($Index.PackageKind -ceq 'Upgrade'){
  if($order.Action -ne 'Same' -or $product -cne 'Standard' -or ($selection -join ',') -cne 'Core'){throw '[Upgrade] Requires Standard at the exact target version.'}
  $product='Studio'
  $requested=@($Components -split ','|Where-Object {$_})
  if(@($requested|Where-Object {$_ -notin $features}).Count){throw '[Components] Invalid feature'}
  $requested+=@('Core','Beauty')
  if('Body' -in $requested -or 'Person' -in $requested){$requested+='Face'}
  $selection=@($features|Where-Object {$_ -in $requested})
 }elseif($Index.PackageKind -cne 'Update' -or $order.Action -ne 'Upgrade' -or $Components){
  throw '[Update] Only a newer version with unchanged components is supported.'
 }
 $target=@($Index.Targets|Where-Object {$_.Product -ceq $product -and $_.Edition -ceq $State.Edition})
 if($target.Count -ne 1 -or $selection[0] -cne 'Core' -or
    ($selection -join ',') -cne (($features|Where-Object {$_ -in $selection}) -join ',') -or
    ('Beauty' -in $selection -and $product -ne 'Studio') -or ('Face' -in $selection -and 'Beauty' -notin $selection) -or
    (('Body' -in $selection -or 'Person' -in $selection) -and 'Face' -notin $selection)){
  throw '[Target] Missing or ambiguous target, or invalid component registration.'
 }
 [pscustomobject]@{From=$State.Version;Version=$Index.Version;Product=$product;Edition=$State.Edition
  Components=$selection;PackageKind=$Index.PackageKind;Target=$target[0]}
}

function Get-SetupPreview($Report,$State,[string[]]$Selection){
 $checks=@($Report.Checks|Where-Object {$_.Scope -ne 'Studio' -or 'Beauty' -in $Selection})
 $errors=@($checks|Where-Object Status -eq Fail)
 $warnings=@($checks|Where-Object Status -eq Warn)
 [pscustomobject]@{
  Allowed=($errors.Count -eq 0);Blocker=$errors[0];Warning=$warnings[0]
  Added=@($Selection|Where-Object {$_ -notin $State.Components})
  Removed=@($State.Components|Where-Object {$_ -and $_ -notin $Selection})
  Kept=@($Selection|Where-Object {$_ -in $State.Components})
 }
}

# No recursion or globs. Auto backups require a separate provenance receipt.
function Get-SetupDataFiles([string]$Root){
 $dir=[IO.Path]::GetFullPath($Root).TrimEnd('\')
 if($dir -notmatch '^[a-z]:\\[^:]+' -or $dir.Substring(2).Contains(':')){throw '[Data] Unsafe data root'}
 Assert-NoRedirect $dir
 foreach($name in 'pottrace.db','pottrace.db-wal','pottrace.db-shm','settings.json','capture-policy.json','diagnostics.log'){
  $file=Join-Path $dir $name
  Assert-NoRedirect $file
  if([IO.File]::Exists($file)){$file}
 }
}

function Read-SetupReceipt([string]$Data){
 $file="$Data\pottrace-owner.json"
 Assert-NoRedirect $file
 if(![IO.File]::Exists($file)){return}
 try{
  $receipt=[IO.File]::ReadAllText($file)|ConvertFrom-Json -ErrorAction Stop
  if(!$receipt.PSObject.Properties['ReconnectId'] -and $receipt.Owner -is [string]){return $receipt.Owner}
 }catch{return}
}
function Assert-SetupCleanup([string]$Data,[string]$Owner,[string]$Registration,$Approval,[switch]$Restored,[switch]$PassThru){
 $Data=[IO.Path]::GetFullPath($Data).TrimEnd('\')
 Assert-HistoryCompatibility $Data $null
 if(!$Owner -or (Read-SetupReceipt $Data) -cne $Owner){
  throw '[Data] Cannot verify exclusive ownership. Uninstall and keep data instead.'
 }
 # Refuse before touching the activation even if a reader permits shared reads but not renames.
 $files=@(Get-SetupDataFiles $Data)
 if($null -ne $Approval){
  # Environment restoration may remove settings it originally created. Never add a file.
  $expected=@($Approval.Files|Where-Object {
   !$Restored -or $_ -notin "$Data\settings.json","$Data\capture-policy.json" -or $_ -in $files
  })
  if(!$Registration -or $Registration -cne $Approval.Registration -or $Owner -cne $Approval.Owner -or
     $Data -cne $Approval.Data -or ($files -join '|') -cne ($expected -join '|')){
   throw '[Data] Installation or files changed. Review again.'
  }
 }
 foreach($file in $files+@("$Data\pottrace-owner.json")){
  $probe=[IO.File]::Open($file,'Open','Read','None')
  $probe.Dispose()
 }
 foreach($file in 'privacy.json','protection.json','settings.json'){
  $path=Join-Path $Data $file
  Assert-NoRedirect $path
  if([IO.File]::Exists($path) -and ($file -ne 'settings.json' -or [IO.File]::ReadAllText($path) -match '"[^"]*(Protect|Privacy|Password)[^"]*"\s*:')){
   throw '[Data] Check protected settings before requesting cleanup.'
  }
 }
 if($PassThru){[pscustomobject]@{Data=$Data;Owner=$Owner;Registration=$Registration;Files=$files}}
}
function Get-SetupCleanupPreview([string]$Data,[string]$Owner,[switch]$Requested,[string]$Registration){
 try{
  $cleanup=Assert-SetupCleanup $Data $Owner -Registration $Registration -PassThru
  $canDelete=$true
 }catch{$canDelete=$false;$cleanup=$null}
 [pscustomobject]@{CanDelete=$canDelete;Allowed=(!$Requested -or $canDelete);KeepData=(!$Requested -or !$canDelete);Cleanup=$cleanup}
}
function Get-ResourceComponent([string]$Name){
 if($Name -eq 'ReShade64.dll'){return 'Beauty'}
 if($Name -like 'pose_*'){return 'Body'}
 if($Name -like '*.onnx' -or $Name -in 'SFace-LICENSE','ORT-LICENSE'){return 'Person'}
 'Face'
}

# Bind only the active version's owned program files. Nested rollback snapshots have their own checks.
function Get-SetupAppDigest($Record,[hashtable]$Digests){
 $root=[IO.Path]::GetFullPath($Record.ActiveDirectory).TrimEnd('\')+'\'
 $list=foreach($file in $Record.AppFiles){
  if(!$file.StartsWith($root,[StringComparison]::OrdinalIgnoreCase)){continue}
  $name=$file.Substring($root.Length)
  if($name.StartsWith('rollback\',[StringComparison]::OrdinalIgnoreCase)){continue}
  Assert-NoRedirect $file
  if(![IO.File]::Exists($file)){throw '[Rollback] Missing program file'}
  $digest=(Get-FileHash -LiteralPath $file -Algorithm SHA256 -ErrorAction Stop).Hash
  if($null -ne $Digests){$Digests.Add($file,$digest)}
  $name+'='+$digest
 }
 if(!($list -match '^PotTrace\.exe=')){throw '[Rollback] Missing application host'}
 $items=[string[]]@($list)
 [Array]::Sort($items,[StringComparer]::Ordinal)
 Get-SetupToken ($items -join '|')
}

function Assert-SetupHistory([string]$App,[string]$Data){
 $db=Join-Path $Data 'pottrace.db'
 Assert-NoRedirect $db
 # A leftover legacy file is not the active database once protection is enabled.
 if(Test-ManagedHistory $Data){
  Assert-HistoryCompatibility $Data $App
  return
 }
 if(![IO.File]::Exists($db)){return}
 foreach($path in "$db-wal","$db-shm"){Assert-NoRedirect $path}
 if($db.Contains('"')){throw '[Data] Invalid directory'}
 $p=[Diagnostics.Process]::new()
 try{
  $p.StartInfo.FileName="$App\PotTrace.exe"
  $p.StartInfo.Arguments='--check-history "'+$db+'"'
  $p.StartInfo.WorkingDirectory=$App
  $p.StartInfo.UseShellExecute=$false
  $p.StartInfo.CreateNoWindow=$true
  $p.StartInfo.EnvironmentVariables['DOTNET_DISABLE_GUI_ERRORS']='1'
  if(!$p.Start()){throw '[History] Cannot start compatibility check'}
  if(!$p.WaitForExit(60000)){$p.Kill();throw '[History] Database check timeout'}
  if($p.ExitCode -notin 0,10){throw '[History] Unsupported or damaged database. Preserve history and check the required transition version.'}
 }finally{$p.Dispose()}
}

function Receive-SetupResource([string]$Version,$Asset,[string]$Destination){
 if(![PotTrace.Versioning.ReleaseVersion]::IsValid($Version) -or
    $Asset.Name -cnotmatch '^pottrace-[a-z]+-[a-f0-9]{24}\.zip\z'){throw '[Download] Invalid asset'}
 $uri=[uri]("https://github.com/ZHercules/PotTrace/releases/download/v$Version/"+$Asset.Name)
 $temp=$Destination+'.'+[guid]::NewGuid().ToString('N')+'.part'
 Assert-NoRedirect $Destination
 try{
  for($redirects=0;$redirects -lt 4;$redirects++){
   if($uri.Scheme -ne 'https' -or !$uri.IsDefaultPort -or $uri.UserInfo -or
      $uri.Host -notin 'github.com','release-assets.githubusercontent.com','objects.githubusercontent.com'){
    throw '[Download] Unknown redirect'
   }
   $request=[Net.HttpWebRequest]::Create($uri)
   $request.AllowAutoRedirect=$false
   $request.Timeout=25000
   $request.ReadWriteTimeout=30000
   $response=$request.GetResponse()
   try{
    if([int]$response.StatusCode -in 301,302,303,307,308){
     $uri=[uri]::new($uri,[string]$response.Headers['Location'])
     continue
    }
    if([int]$response.StatusCode -ne 200 -or $response.ContentLength -gt $Asset.Size){throw '[Download] Invalid size'}
    $stream=$response.GetResponseStream()
    $outFile=[IO.File]::Open($temp,'CreateNew','Write','None')
    try{
     $buffer=New-Object byte[] 65536
     while(($length=$stream.Read($buffer,0,$buffer.Length)) -gt 0){
      if($outFile.Length+$length -gt $Asset.Size){throw '[Download] Invalid size'}
      $outFile.Write($buffer,0,$length)
     }
    }finally{$outFile.Dispose();$stream.Dispose()}
    if([IO.FileInfo]::new($temp).Length -ne $Asset.Size -or (Get-FileHash -LiteralPath $temp).Hash -ne $Asset.Sha256){
     throw '[Download] Invalid digest'
    }
    [IO.File]::Move($temp,$Destination)
    return
   }finally{$response.Dispose()}
  }
  throw '[Download] Too many redirects'
 }finally{if([IO.File]::Exists($temp)){[IO.File]::Delete($temp)}}
}

# Fixed names, no arbitrary paths in the record. An incomplete switch must never look like a clean install.
function Get-SetupChangePath([string]$Player,[ValidateSet('potplayer','mpv')][string]$Backend){
 $folder=if($Backend -eq 'mpv'){$Player}else{"$Player\Extension\Playback\Statistics"}
 $path=Join-Path $folder ".pottrace-$Backend-pending.json"
 Assert-NoRedirect $path
 $path
}
function Assert-SetupIdle([string]$Player,[string]$Backend){
 $path=Get-SetupChangePath $Player $Backend
 if(Test-Path -LiteralPath $path){throw '[Recovery] Pending operation. Preserve the installation and recovery files.'}
}
function Write-SetupChangeFile([string]$Path,$Value){
 $bytes=[Text.Encoding]::UTF8.GetBytes(($Value|ConvertTo-Json -Compress -Depth 4))
 $stream=[IO.File]::Open($Path,'CreateNew','Write','None')
 try{$stream.Write($bytes,0,$bytes.Length);$stream.Flush($true)}finally{$stream.Dispose()}
}
function Start-SetupChange([string]$Player,[string]$Backend,[ValidateSet('Apply','Uninstall')][string]$Action,[string]$Reference){
 if($Reference -cnotmatch '^[a-f0-9]{32}\z'){throw '[Recovery] Invalid operation reference'}
 Assert-SetupIdle $Player $Backend
 $path=Get-SetupChangePath $Player $Backend
 $token=[guid]::NewGuid().ToString('N')
 $record=@{Format=1;Token=$token;Backend=$Backend;Operation=$Action;Reference=$Reference;Step='Prepared'
  Target=(Get-SetupToken ([IO.Path]::GetFullPath($Player).TrimEnd('\').ToUpperInvariant()))}
 Write-SetupChangeFile $path $record
 @{Path=$path;Token=$token;Record=$record}
}
function Assert-SetupChange($Change){
 Assert-NoRedirect $Change.Path
 $saved=[IO.File]::ReadAllText($Change.Path)|ConvertFrom-Json -ErrorAction Stop
 if($saved.Format -ne 1 -or $saved.Token -cne $Change.Token -or $saved.Target -cne $Change.Record.Target -or
    $saved.Reference -cne $Change.Record.Reference){throw '[Recovery] Ownership changed'}
}
function Set-SetupStep($Change,[ValidateSet('Switch','Profile','Verify','Commit','Revert')][string]$Step){
 Assert-SetupChange $Change
 $tmp=$Change.Path+'.'+[guid]::NewGuid().ToString('N')
 $Change.Record.Step=$Step
 Write-SetupChangeFile $tmp $Change.Record
 try{[IO.File]::Replace($tmp,$Change.Path,$tmp+'.old')}finally{
  foreach($file in @($tmp,($tmp+'.old'))){if([IO.File]::Exists($file)){[IO.File]::Delete($file)}}
 }
}
function Complete-SetupChange($Change){
 if(!$Change){return}
 Assert-SetupChange $Change
 [IO.File]::Delete($Change.Path)
}

function Assert-SetupFullPackage([string]$From,[string]$To,[ValidateSet('potplayer','mpv')][string]$Player){
 foreach($root in @($From,$To)){
  Assert-NoRedirect "$root\manifest.json"
  if($root -notmatch '^[a-z]:\\[^:]+' -or $root.Substring(2).Contains(':')){throw '[Package] Local package required'}
 }
 $lite=[IO.File]::ReadAllText("$From\manifest.json")|ConvertFrom-Json
 $full=[IO.File]::ReadAllText("$To\manifest.json")|ConvertFrom-Json
 if($lite.Edition -cne 'Lite' -or $full.Edition -cne 'Full' -or $lite.Version -cne $full.Version -or
    $lite.Product -cne $full.Product -or $lite.Variant -cne $full.Variant -or $lite.Channel -cne $full.Channel -or
    $full.Player -cne $lite.Player -or $lite.CaptureBackend -cne $full.CaptureBackend -or
    ($Player -eq 'mpv' -and $full.Player -cne 'mpv') -or
    ($Player -eq 'potplayer' -and ($full.Player -or $full.CaptureBackend -cne 'DirectShow'))){throw '[Package] Incompatible Full build'}
 $entry=if($Player -eq 'mpv'){'Manage.ps1'}else{'QuickSetup.ps1'}
 $scripts=@(Get-ChildItem -LiteralPath $From -File -Force|Where-Object {$_.Extension -in '.ps1','.cs','.xaml' -or $_.Name -eq 'Setup.en-US.json'})
 if($entry -notin $scripts.Name){throw '[Package] Missing local installer'}
 foreach($file in $scripts){
  $path=Join-Path $To $file.Name
  Assert-NoRedirect $file.FullName
  Assert-NoRedirect $path
  if(![IO.File]::Exists($path) -or (Get-FileHash -LiteralPath $path -ErrorAction Stop).Hash -cne
     (Get-FileHash -LiteralPath $file.FullName -ErrorAction Stop).Hash){throw '[Package] Installer revision mismatch'}
 }
}
