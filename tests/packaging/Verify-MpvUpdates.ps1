# Explicit opt-in live check. Isolated update window, no player or user settings.
param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$folder=(Resolve-Path -LiteralPath "$Package\payload\app").Path
$info=Get-Content -LiteralPath "$folder\installation.json" -Encoding UTF8 -Raw|ConvertFrom-Json
$test=Start-Process -FilePath "$folder\PotTrace.exe" -WorkingDirectory $folder -ArgumentList @('--mpv-updates',$info.Version,$info.Product,$info.Edition,'en-US') -PassThru -WindowStyle Hidden
try{
    $filter=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty,$test.Id)
    for($i=0;$i -lt 150;$i++){
        if($test.HasExited){throw "Update window exited early $($test.ExitCode)"}
        $window=[Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children,$filter)
        if($window){
            $labels=@{}
            foreach($node in $window.FindAll([Windows.Automation.TreeScope]::Descendants,[Windows.Automation.Condition]::TrueCondition)){
                if($node.Current.AutomationId){$labels[$node.Current.AutomationId]=$node.Current.Name}
            }
            if($labels.Current -like "*$($info.Version)*" -and $labels.Published -like 'v*'){
                "PASS $($labels.Current) · $($labels.Headline) · $($labels.Published)"
                return
            }
        }
        Start-Sleep -Milliseconds 150
    }
    throw "Release feed check failed $($labels.Headline) $($labels.Details)"
}finally{
    if(!$test.HasExited){
        if($window){$window.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()}
        if(!$test.WaitForExit(3000)){$test.Kill()}
    }
}
