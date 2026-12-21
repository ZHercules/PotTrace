# Shared by setup and its child scripts. Only authored templates are translated.
if(!(Get-Variable -Name potTraceSetupLocale -ErrorAction SilentlyContinue)){
 $potTraceSetupLocale=@{Code='zh-CN';English=$null}
}
function Set-SetupLanguage([ValidateSet('zh-CN','en-US','auto')][string]$Code){
 if($Code -eq 'auto'){
  $Code=if([Globalization.CultureInfo]::CurrentUICulture.TwoLetterISOLanguageName -eq 'zh'){'zh-CN'}else{'en-US'}
 }
 if($Code -eq 'en-US' -and !$potTraceSetupLocale.English){
  $potTraceSetupLocale.English=[IO.File]::ReadAllText("$PSScriptRoot\Setup.en-US.json") | ConvertFrom-Json
 }
 $potTraceSetupLocale.Code=$Code
}
function Get-SetupText([string]$Key){
 $template=$Key
 if($potTraceSetupLocale.Pairs -is [hashtable]){
  $translation=$potTraceSetupLocale.English.PSObject.Properties[$Key]
  if($translation){
   $left=$Key;$right=$translation.Value
   if($args.Count){$left=$left -f $args;$right=$right -f $args}
   $potTraceSetupLocale.Pairs[$left]=$right
  }
 }
 if($potTraceSetupLocale.Code -eq 'en-US'){
  $translation=$potTraceSetupLocale.English.PSObject.Properties[$Key]
  if($translation){$template=$translation.Value}
 }
 if($args.Count){return ($template -f $args)}
 return $template
}
