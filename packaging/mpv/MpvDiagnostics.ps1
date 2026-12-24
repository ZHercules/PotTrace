. "$PSScriptRoot\Language.ps1"
. "$PSScriptRoot\CommonDiagnostics.ps1"
. "$PSScriptRoot\PackageResources.ps1"
. "$PSScriptRoot\MpvRepair.ps1"
. "$PSScriptRoot\MpvComponents.ps1"
. "$PSScriptRoot\MpvMaintenance.ps1"

function Get-MpvText([string]$Chinese,[string]$English){
    if($potTraceSetupLocale.Pairs -is [hashtable]){$potTraceSetupLocale.Pairs[$Chinese]=$English}
    if($potTraceSetupLocale.Code -eq 'en-US'){$English}else{$Chinese}
}
function Read-MpvBundle {
    $ErrorActionPreference='Stop'
    $manifest=Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    if($manifest.Player -cne 'mpv' -or $manifest.Product -cnotin 'Standard','Studio' -or $manifest.Edition -cnotin 'Lite','Full'){throw 'Invalid package'}
    $base=[IO.Path]::GetFullPath("$PSScriptRoot\payload\")
    $files=@{}
    foreach($file in $manifest.Files){
        if($file.Path -cnotmatch '^(app/(?:[\w-]+/)?[\w-][\w.-]*(?<!\.)|app/prerender/vs-coreplugins/README\.md|portable_config/(scripts/PotTrace\.dll|mpv\.conf)|PotTraceFace\.addon64|ReShade\.ini|README\.md)\z' -or
           $file.Path -match '^app/(mpv\.id$|mpv-(managed|repair)\.json$|backup-|data/)' -or
           $file.Path.Contains('..') -or $file.Sha256 -notmatch '^[a-f0-9]{64}\z'){throw 'Invalid package entry'}
        $path=[IO.Path]::GetFullPath((Join-Path $base $file.Path))
        Assert-NoRedirect $path
        if(!$path.StartsWith($base,[StringComparison]::OrdinalIgnoreCase) -or
            (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $file.Sha256){throw "Invalid file: $($file.Path)"}
        $files.Add($file.Path,$path)
    }
    foreach($key in 'app/PotTrace.exe','app/PotTrace.dll','portable_config/scripts/PotTrace.dll','app/installation.json'){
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
        foreach($key in 'app/PotTrace.BeautyPreview.exe','app/PotTrace.FaceHost.exe','PotTraceFace.addon64','ReShade.ini','portable_config/mpv.conf'){
            if(!$files.ContainsKey($key)){throw "Missing $key"}
        }
        if($lite -ne $files.ContainsKey('app/Assets.json') -or ($lite -eq $files.ContainsKey('app/ReShade64.dll') -and !($manifest.Maintenance -and !$lite -and 'Beauty' -notin $manifest.Components))){
            throw 'Invalid Studio resources'
        }
    }
    if((Get-InstallVersionPlan $manifest.Version $null).Action -eq 'Invalid'){throw 'Invalid version'}
    $hashes=@{}
    foreach($file in $manifest.Files){$hashes[$file.Path]=$file.Sha256}
    if($studio -and $lite){
        $entries=Get-Content -LiteralPath $files['app/Assets.json'] -Raw -Encoding UTF8|ConvertFrom-Json
        if($entries.Count -ne $modelFiles.Count -or (Compare-Object $modelFiles $entries.Name)){throw 'Invalid assets'}
        foreach($entry in $entries){
            if($entry.Name -cnotin $modelFiles -or $entry.Hash -notmatch '^[a-f0-9]{64}\z'){throw 'Invalid model entry'}
            $hashes.Add("app/models/$($entry.Name)",$entry.Hash)
        }
        $hashes['app/ReShade64.dll']=$graphicsDigest
    }
    [pscustomobject]@{Manifest=$manifest;Files=$files;Hashes=$hashes;Base=$base;Lite=$lite;Studio=$studio}
}


function Get-MpvFileHash([string]$Path){
    Assert-NoRedirect $Path
    if([IO.Directory]::Exists($Path)){throw 'Expected a file'}
    if([IO.File]::Exists($Path)){return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash}
    return 'absent'
}

function Get-MpvBuild([string]$Exe){
    $info=(Get-Item -LiteralPath $Exe).VersionInfo
    if($info.ProductName -ne 'mpv' -or !(Test-X64Image $Exe)){return}
    # ProductVersion may contain git metadata or a local build path. Only
    # expose numeric components. FileVersion can describe the client ABI.
    $label=([string]$info.ProductVersion).Trim()
    $version='unknown'
    if($label -match '^(?:mpv\s+)?v?([0-9]{1,5}(?:\.[0-9]{1,5}){1,3})(?=$|[-+\s(])'){
        $version=$Matches[1]
    }elseif($info.OriginalFilename -ne 'mpv.exe' -and $info.InternalName -notin 'mpv','mpv.exe'){
        return
    }
    [pscustomobject]@{Version=$version;Baseline=($label -match '^v?0\.42\.0$')}
}
function Get-MpvVersion([string]$Exe){return (Get-MpvBuild $Exe).Version}
function Test-MpvPlayer([string]$Exe){return [bool](Get-MpvVersion $Exe)}

# Resolve the global section only. Ambiguous settings require manual review.
function Read-MpvConfiguration([string]$Path,[bool]$Studio){
    $text=''
    if([IO.File]::Exists($Path)){
        $bytes=[IO.File]::ReadAllBytes($Path)
        $text=[Text.UTF8Encoding]::new($false,$true).GetString($bytes)
        if($text.Contains([char]0)){throw 'invalid configuration'}
    }
    $bom=if($text.Length -and $text[0] -eq [char]0xfeff){[string][char]0xfeff}else{''}
    $text=$text.Substring($bom.Length)
    $overrides=$text -match '(?im)^[ \t]*(?:include|profile)[ \t]*='
    $split=[regex]::Match($text,'(?m)^[ \t]*\[')
    $tail=''
    if($split.Success){$tail=$text.Substring($split.Index);$text=$text.Substring(0,$split.Index)}
    $keys=[ordered]@{'load-scripts'='yes'}
    if($Studio){foreach($key in $mpvRendererOptions.Keys){$keys[$key]=$mpvRendererOptions[$key]}}
    if($tail -match ('(?im)^[ \t]*(?:no-)?(' + ($keys.Keys -join '|') + ')(?=[ \t=\r\n#]|$)')){$overrides=$true}
    $newline=if(($text+$tail).Contains("`r`n")){"`r`n"}else{"`n"}
    $scriptChange=$false
    $rendererChange=$false
    foreach($key in $keys.Keys){
        $pattern='(?im)^[ \t]*'+$key+'[ \t]*=[ \t]*([^#\r\n]*?)[ \t]*(?:#[^\r\n]*)?(?=\r?$)'
        if($key -eq 'load-scripts'){$pattern='(?im)^[ \t]*(?:(?:no-)?load-scripts)(?:[ \t]*=[ \t]*([^#\r\n]*?))?[ \t]*(?:#[^\r\n]*)?(?=\r?$)'}
        $matchesForKey=[regex]::Matches($text,$pattern)
        if($matchesForKey.Count -gt 1){throw 'duplicate option'}
        $value=$keys[$key]
        if(!$matchesForKey.Count){
            if($key -eq 'load-scripts'){continue}
            if($text -and !$text.EndsWith("`n")){$text+=$newline}
            $text+="$key=$value$newline"
        }else{
            $m=$matchesForKey[0]
            if($m.Value.TrimStart() -match '^no-load-scripts'){
                if($m.Groups[1].Success){throw 'ambiguous option'}
                $replacement=$m.Value -replace '^([ \t]*)no-load-scripts','$1load-scripts=yes'
                $text=$text.Remove($m.Index,$m.Length).Insert($m.Index,$replacement)
            }else{
                $g=$m.Groups[1]
                if(!$g.Success -or $g.Value.Trim().Trim('"',"'") -ceq $value){continue}
                $text=$text.Remove($g.Index,$g.Length).Insert($g.Index,$value)
            }
        }
        if($key -eq 'load-scripts'){$scriptChange=$true}else{$rendererChange=$true}
    }
    [pscustomobject]@{Text=$bom+$text+$tail;Scripts=$scriptChange;Renderer=$rendererChange;Overrides=$overrides}
}

function Invoke-MpvConnectionCheck([string]$App,[string]$Exe,[string]$Product){
    $p=[Diagnostics.Process]::new()
    try{
        $p.StartInfo.FileName=Join-Path $App 'PotTrace.exe'
        $p.StartInfo.WorkingDirectory=$App
        $p.StartInfo.Arguments='--check-mpv "'+$Exe+'" '+$Product
        $p.StartInfo.UseShellExecute=$false
        $p.StartInfo.CreateNoWindow=$true
        $p.StartInfo.EnvironmentVariables['DOTNET_DISABLE_GUI_ERRORS']='1'
        if(!$p.Start()){return 20}
        if(!$p.WaitForExit(18000)){$p.Kill();return 20}
        return $p.ExitCode
    }finally{$p.Dispose()}
}

function Assert-MpvReady($Result,[bool]$Studio,[switch]$Configuring){
    foreach($check in $Result.Checks){
        if($Configuring -and $check.Id -eq 'Scripts'){continue}
        if($check.Status -eq 'Fail' -and ($Studio -or $check.Scope -eq 'Core')){
            throw "[$($check.Id)] $($check.Message) $($check.Advice)"
        }
    }
}

function Get-MpvCompatibility([string]$Player,$Bundle,[string]$AssetDirectory,[switch]$SourceOnly,[switch]$ExpectInstalled){
    $ErrorActionPreference='Stop'
    $checks=[Collections.Generic.List[object]]::new()
    $fixes=[ordered]@{}
    $version='unknown'
    $mode='Source'
    $pkg='unknown'
    $plan=$null
    $identity=$null
    $config=$null
    $canUndo=$false
    $canFix=$false
    $studio=$false
    $switching=$false
    $backup=$null
    $fingerprint=''
    Test-SetupSystem
    $step='Package'
    $advice=Get-SetupText '请重新解压完整安装包。'
    try{
        if(!$Bundle){throw 'broken package'}
        $manifest=$Bundle.Manifest
        $studio=$Bundle.Studio
        $pkg="$($manifest.Product) $($manifest.Edition) $($manifest.Version)"
        Add-Check Package Core Pass (Get-SetupText '安装包文件校验通过。')
        $step='Path'
        $advice=Get-MpvText '选择可信的本地 mpv 目录，避免链接和网络路径。' 'Select a trusted local mpv folder without links or network paths.'
        $Player=[IO.Path]::GetFullPath($Player).TrimEnd('\')
        if($Player -notmatch '^[A-Za-z]:\\' -or $Player.Substring(2).Contains(':')){throw 'invalid path'}
        $exe="$Player\mpv.exe"
        $app="$Player\app"
        $plugin='portable_config/scripts/PotTrace.dll'
        $conf='portable_config/mpv.conf'
        $marker="$app\mpv-managed.json"
        foreach($path in $Player,$exe,$app,$marker,"$app\mpv.id","$app\installation.json","$Player\$plugin","$Player\$conf","$Player\Data"){
            Assert-NoRedirect $path
        }
        if(!$ExpectInstalled){
            $step='Recovery'
            $advice=Get-SetupText '发现未完成的维护操作。请保留现场与恢复文件，核对上次操作后重试。'
            Assert-SetupIdle $Player mpv
        }
        $installed=[IO.File]::Exists($marker) -or [IO.File]::Exists("$app\mpv.id") -or [IO.File]::Exists("$app\installation.json") -or [IO.File]::Exists("$Player\$plugin")
        $step='Version'
        $advice=Get-MpvText '请使用支持 C 插件的 mpv x64 完整版。' 'Use a full x64 mpv build with C plugin support.'
        $detected=Get-MpvBuild $exe
        if(!$detected){throw 'unsupported player'}
        $version=$detected.Version
        if($detected.Baseline){Add-Check Version Core Pass "mpv $version x64"}
        else{
            $message=if($version -eq 'unknown'){Get-MpvText 'mpv x64 · 版本未知' 'mpv x64 · Unknown version'}else{"mpv $version x64"}
            Add-Check Version Core Warn $message (Get-SetupText '此构建未完成实播验收。安装后请验证本地影片统计和画面。')
        }
        $state=$null
        $readyForProbe=$true
        $root=$Bundle.Base
        if($installed -or $ExpectInstalled){
            $mode='Portable'
            $root=$Player
            $step='Record'
            $advice=Get-MpvText '仅维护本安装器创建的副本。请备份 Data，使用原版 mpv 安装到新目录。' 'Only managed copies can be serviced. Back up Data and install a new copy from the original mpv.'
            if($SourceOnly){throw 'use original source'}
            $state=Read-MpvState $Player
            $plan=Get-InstallVersionPlan $manifest.Version $state
            Add-Check PotTraceVersion Core $plan.Status $plan.Message $plan.Advice
            $step='Build'
            $advice=Get-MpvText '请使用与当前安装匹配的安装包。' 'Use a package matching the current installation.'
            $null=Get-MpvMaintenanceSelection $Bundle $state
            $step='Record'
            $identity=[IO.File]::ReadAllText("$app\mpv.id")
            $registration=Get-Content -LiteralPath $marker -Raw -Encoding UTF8|ConvertFrom-Json
            if($identity -cnotmatch '^[a-f0-9]{32}\z' -or $registration.Id -cne $identity -or
               $registration.PlayerHash -ne (Get-FileHash -LiteralPath $exe).Hash -or
               ![IO.Directory]::Exists("$Player\Data")){throw 'unowned'}
            if($registration.Record -and (Get-MpvFileHash "$app\installation.json") -ne $registration.Record){throw 'Record changed'}
            $switching=$plan.Action -ne 'Same' -or ($state.Product -eq 'Studio' -and !$Bundle.Studio) -or $state.Edition -ne $manifest.Edition
            if($switching){
                if($ExpectInstalled -or $plan.Action -in 'Unknown','Invalid'){throw 'unexpected installed version'}
                $root=$Bundle.Base
                Add-Check Candidate Core Info (Get-MpvText '正在验证目标包。修复当前文件需使用匹配安装包。' 'Checking the candidate build. Repairs require a matching installer.')
            }else{
                $Bundle=Select-MpvBundle $Bundle $state.Components
                $manifest=$Bundle.Manifest
                $studio=$Bundle.Studio
            }
            Add-Check Record Core Pass (Get-MpvText '便携副本、独立通道和数据目录已确认。' 'Portable copy, private channel and data folder verified.')
            $busy=@(Get-Process -Name mpv,PotTrace,PotTrace.BeautyPreview,PotTrace.FaceHost -ErrorAction SilentlyContinue|
                Where-Object {
                    $processPath=$_.Path
                    $processPath -and $processPath.StartsWith($Player+'\',[StringComparison]::OrdinalIgnoreCase)
                })
            if($busy){Add-Check Closed Core Warn (Get-MpvText '修复前请退出此副本、托盘与面板。' 'Exit this player, tray and panel before repair.')}
            $step='Files'
            $advice=Get-MpvText '检查权限、链接及只读属性。' 'Check permissions, redirected paths and read-only attributes.'
            if(!$switching){
                foreach($key in $Bundle.Hashes.Keys){
                    if($key -in $conf,'README.md','app/installation.json'){continue}
                    $actual=Get-MpvFileHash "$Player\$key"
                    if($actual -eq $Bundle.Hashes[$key]){continue}
                    if($key -eq 'ReShade.ini' -and $actual -ne 'absent'){
                        if(!([IO.File]::ReadAllLines("$Player\$key") -ccontains 'Owner=PotTraceStudio')){
                            Add-Check Conflict Studio Fail 'ReShade.ini' (Get-MpvText '缺少归属标记，请手动核对第三方图形配置。' 'Missing ownership marker. Review third-party graphics settings manually.')
                        }
                        continue
                    }
                    $fixes[$key]=$actual
                }
                if($fixes.Contains($plugin)){
                    Add-Check Plugin Core Fail (Get-MpvText 'C 插件缺失或已损坏。' 'C plugin missing or damaged.') (Get-MpvText '使用匹配包修复。' 'Repair with the matching package.')
                    $readyForProbe=$false
                }
                $coreBroken=@($fixes.Keys|Where-Object {$_ -ne $plugin -and (Get-MpvComponent $_) -eq 'Core'})
                $imageBroken=@($fixes.Keys|Where-Object {$_ -ne $plugin -and $_ -notin $coreBroken})
                if($coreBroken){
                    Add-Check Files Core Fail (Get-MpvText '统计组件缺失或校验异常。' 'Tracking files are missing or damaged.') (Get-MpvText '请修复后重新检测。' 'Repair and check again.')
                    $readyForProbe=$false
                }
                if($imageBroken){
                    $advice=if(@($imageBroken|Where-Object {!$Bundle.Files.ContainsKey($_)}).Count){
                        Get-MpvText 'Lite 修复需要本地资源目录。' 'Supply local resources for Lite repairs.'
                    }else{Get-MpvText '请修复后重新检测。' 'Repair and check again.'}
                    Add-Check Assets Studio Fail (Get-MpvText '图形组件或模型缺失或已损坏。' 'Graphics files or models missing or damaged.') $advice
                }
                if(!$fixes.Count){Add-Check Files Core Pass (Get-MpvText '已安装文件校验通过。' 'Installed file hashes verified.')}
            }
            $step='Profile'
            $advice=Get-MpvText '检查 mpv.conf 的编码和重复选项，保留个人配置。' 'Review encoding and duplicate options in mpv.conf. Keep your personal settings.'
            $fingerprint=Get-MpvFileHash "$Player\$conf"
            $config=Read-MpvConfiguration "$Player\$conf" $studio
            if($config.Overrides){
                Add-Check Overrides Core Warn (Get-MpvText '配置文件包含外部引用或预设覆盖。' 'Includes or profile overrides detected.') (Get-MpvText '仅检查和修复全局选项，请另行核对预设和启动参数。' 'Only global options are checked and repaired. Review profiles and launch arguments separately.')
            }
            if($config.Scripts -or $config.Renderer){$fixes[$conf]=$fingerprint}
            if($config.Scripts){Add-Check Scripts Core Fail 'load-scripts' (Get-MpvText '启用脚本自动加载。' 'Enable automatic script loading.')}
            else{Add-Check Scripts Core Pass 'load-scripts=yes'}
            if($studio){
                if($config.Renderer){Add-Check Renderer Studio Warn 'portable_config\mpv.conf' (Get-MpvText '可先安装。使用前选择一键环境配置，或设置 gpu-next、D3D11 和 8 位 SDR 后重启。' 'Install now. Before using Studio, apply environment settings or configure gpu-next, D3D11 and 8-bit SDR, then restart.')}
                else{Add-Check Renderer Studio Pass 'gpu-next · D3D11 · 8-bit SDR'}
                foreach($name in 'dxgi.dll','d3d11.dll','ReShade64.dll'){
                    if([IO.File]::Exists("$Player\$name")){
                        Add-Check Conflict Studio Fail (Get-MpvText '检测到其他图形代理。' 'Another graphics proxy is present.') (Get-MpvText '请手动核对第三方组件。' 'Review third-party files manually.')
                        $readyForProbe=$false
                    }
                }
            }
        }else{
            if(!$SourceOnly -and [IO.File]::Exists("$Player\Data\pottrace-owner.json")){
                $step='Record'
                $advice=Get-MpvText '无法核实原副本，请保留数据并检查安装登记。' 'Check the retained copy and keep its data.'
                $state=(Get-RetainedMpv $Player).State
                Assert-HistoryCompatibility "$Player\Data" "$root\app"
            }
            $plan=Get-InstallVersionPlan $manifest.Version $state
            Add-Check PotTraceVersion Core $plan.Status $plan.Message $plan.Advice
            Assert-ForwardVersion $manifest.Version $state
            if(!$SourceOnly -and (Test-Path -LiteralPath "$Player\PotTrace-mpv-$($manifest.Product)")){
                Add-Check Destination Core Warn (Get-MpvText '默认目标已存在。' 'Default destination already exists.') (Get-MpvText '选择空目录或检测便携副本。' 'Use a new destination or check the portable copy.')
            }
        }


        if($studio){
            $gpu=Test-SetupGraphics $true
            if($installed){Test-LiveGraphics $exe $true}
            if(!$installed -and $Bundle.Lite -and !$SourceOnly){
                $step='Assets'
                $advice=Get-MpvText '请选择已校验的 ReShade 6.9.0 Addon 和模型目录。' 'Select a verified ReShade 6.9.0 Addon and model folder.'
                if(!$AssetDirectory){Add-Check Assets Studio Warn (Get-MpvText '外部资源未选择。' 'External assets not selected.') $advice}
                else{
                    if([IO.File]::Exists("$AssetDirectory\ReShade64.dll")){Assert-Digest "$AssetDirectory\ReShade64.dll" $graphicsDigest}
                    else{Assert-Digest "$AssetDirectory\ReShade_Setup_6.9.0_Addon.exe" $graphicsSetupDigest}
                    $missing=$false
                    foreach($name in $modelFiles){
                        if(!$Bundle.Hashes.ContainsKey("app/models/$name")){continue}
                        if([IO.File]::Exists("$AssetDirectory\$name")){Assert-Digest "$AssetDirectory\$name" $Bundle.Hashes["app/models/$name"]}
                        else{$missing=$true}
                    }
                    if($missing){Add-Check Assets Studio Warn (Get-MpvText '模型不全，可在安装时确认下载。' 'Missing models can be downloaded with consent at setup.')}
                    else{Add-Check Assets Studio Pass (Get-MpvText '外部资源校验通过。' 'External assets verified.')}
                }
            }
        }
        if($readyForProbe){
            $step='Runtime'
            $runtime=Get-DesktopRuntimeCheck "$root\app" $manifest.Edition
            $checks.Add($runtime)
        }
        if($readyForProbe -and $runtime.Status -eq 'Pass'){
            $step='Connection'
            $advice=Get-MpvText '请检查 C 插件支持和安全软件拦截。' 'Check C plugin support and security software restrictions.'
            $code=Invoke-MpvConnectionCheck "$root\app" $exe $manifest.Product
            if($code -eq 21){$advice=Get-MpvText '统计通道未应答，请检查进程通信权限。' 'No response from the host. Check process communication permissions.'}
            if($code -notin 0,22){throw 'connection'}
            Add-Check Connection Core Pass (Get-MpvText 'C 插件已加载，统计通道已应答。' 'The C plugin loaded and the tracking host acknowledged the test event.')
            if($code -eq 22){Add-Check Output Studio Warn 'gpu-next / D3D11' (Get-MpvText '当前 mpv 缺少所需输出，请使用完整版。' 'Required outputs unavailable. Use the full mpv build.')}
            elseif($studio){Add-Check Output Studio Pass 'gpu-next / D3D11'}
        }elseif($readyForProbe){
            Add-Check Connection Core Info (Get-MpvText '运行时检测未通过，已跳过连接测试。' 'Connection test skipped because the runtime check failed.')
        }else{
            Add-Check Connection Core Info (Get-MpvText '文件校验未通过，跳过启动测试。' 'Startup test skipped until file checks pass.')
        }
        if($installed -and !$switching){
            $step='Backup'
            $advice=Get-MpvText '备份或修复后的文件已变化，禁止覆盖。' 'Backup or repaired files changed. Automatic overwrite is blocked.'
            $backup=Read-MpvBackup $Player $Bundle $identity
            if($backup){
                $compatible=Test-MpvUndoCompatibility $Player $backup
                $canUndo=!$busy -and !$backup.Changed -and $compatible
                if($backup.Changed){
                    Add-Check Backup Core Warn (Get-MpvText '上次修复后文件有改动。' 'Files changed after the last repair.') $advice
                }elseif(!$compatible){
                    Add-Check Backup Core Info (Get-MpvText '无法确认撤销后核心组件的兼容性，已保留此次修复。' 'Undo is unavailable because compatibility of the previous core files cannot be verified.')
                }else{Add-Check Backup Core Info (Get-MpvText '可撤销上一次文件修复。' 'You can undo the last repair.')}
            }
            $canFix=!$busy -and !$backup.Changed -and $fixes.Count -gt 0 -and !@($checks|Where-Object {$_.Status -eq 'Fail' -and $_.Id -notin 'Files','Plugin','Assets','Renderer','Scripts'}).Count
        }
    }catch{
        $scope=if($step -eq 'Assets'){'Studio'}else{'Core'}
        Add-Check $step $scope Fail (Get-MpvText '此项检查未通过。' 'This check failed.') $advice
    }
    $failed=@($checks|Where-Object Status -eq 'Fail')
    $signature=($fixes.Keys|Sort-Object|ForEach-Object {"$_=$($fixes[$_])"}) -join '|'
    [pscustomobject]@{
        InstalledVersion=$plan.InstalledVersion;VersionAction=$plan.Action;Package=$pkg;Version=$version;TargetVersion=$Bundle.Manifest.Version
        Backend=$mode;Checks=$checks.ToArray();CoreReady=(!@($failed|Where-Object Scope -eq 'Core').Count)
        StudioInstallable=($studio -and !$failed.Count)
        StudioReady=($studio -and !$failed.Count -and !($checks|Where-Object {$_.Id -in 'Output','Renderer' -and $_.Status -eq 'Warn'}));CanFix=$canFix;CanUndo=$canUndo
        Token=(Get-SetupToken "$Player|$identity|$pkg|$signature|$fingerprint|$($backup.Hash)")
        Fixes=$fixes;Config=$config;Backup=$backup;Identity=$identity
    }
}
