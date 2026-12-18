# Select the same subset for setup, diagnostics and file repair.
function Get-MpvSelection($Bundle,[string[]]$Components) {
    $order=@('Core','Beauty','Face','Body','Person')
    if(!$Components){if($Bundle.Studio){return $order};return 'Core'}
    $items=@($Components -split ',' | ForEach-Object {$_.Trim()})
    if(@($items | Where-Object {$_ -notin $order}).Count -or
        (!$Bundle.Studio -and @($items|Where-Object {$_ -ne 'Core'}).Count) -or
        ('Face' -in $items -and 'Beauty' -notin $items) -or
        (('Person' -in $items -or 'Body' -in $items) -and 'Face' -notin $items)){
        throw (Get-MpvText '组件组合无效。精准面部依赖基础美颜，美体和人物同步依赖精准面部。' 'Invalid selection. Face needs Beauty. Body and Person require Face.')
    }
    $order|Where-Object {$_ -eq 'Core' -or $_ -in $items}
}
function Get-MpvComponent([string]$Key){
    switch -Regex ($Key){
        '^app/models/pose_' {return 'Body'}
        '^app/models/.*\.onnx$|^app/models/(SFace|ORT)-LICENSE$' {return 'Person'}
        '^app/(models/|PotTrace\.FaceHost\.)' {return 'Face'}
        '^(app/(PotTrace\.BeautyPreview\.|ReShade|Assets\.json)|ReShade\.ini|PotTraceFace\.addon64|portable_config/mpv\.conf)' {return 'Beauty'}
        default {return 'Core'}
    }
}
function Select-MpvBundle($Bundle,[string[]]$Components) {
    $chosen=@(Get-MpvSelection $Bundle $Components)
    $files=@{}
    $hashes=@{}
    foreach($key in $Bundle.Hashes.Keys){
        if((Get-MpvComponent $key) -notin $chosen){continue}
        if($Bundle.Files.ContainsKey($key)){$files[$key]=$Bundle.Files[$key]}
        $hashes[$key]=$Bundle.Hashes[$key]
    }
    $studio='Beauty' -in $chosen
    $product=if($studio){'Studio'}else{'Standard'}
    $manifest=$Bundle.Manifest.PSObject.Copy()
    $manifest.Product=$product
    [pscustomobject]@{Manifest=$manifest;Files=$files;Hashes=$hashes;Base=$Bundle.Base;Lite=$Bundle.Lite
        Studio=$studio;Selection=$chosen;SourceProduct=$Bundle.Manifest.Product}
}
function Read-MpvState([string]$Player){
    $file="$Player\app\installation.json"
    Assert-NoRedirect $file
    $info=Get-Content -LiteralPath $file -Raw -Encoding UTF8|ConvertFrom-Json
    if($info.Product -cnotin 'Standard','Studio' -or $info.Edition -cnotin 'Lite','Full' -or
        !(($info.Version -cmatch '^\d+\.\d+\.\d+(-[a-zA-Z0-9.-]+)?\z'))){throw 'Invalid installation record'}
    $expected=@(Get-MpvSelection @{Studio=($info.Product -eq 'Studio')} $info.Components)
    if(($expected -join ',') -cne ($info.Components -join ',') -or (('Beauty' -in $expected) -ne ($info.Product -eq 'Studio'))){
        throw 'Invalid component record'
    }
    $info
}
