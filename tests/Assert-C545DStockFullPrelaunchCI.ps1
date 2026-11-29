# Hosted CI only: exercise real SDK codec probes and original prelaunch
# in a separate WinPS child using the same mirror and cross-process DPAPI
# setup as the failed dual-candidate integration. Never start RTSP or recording.
param([Parameter(Mandatory=$true)][string]$SdkRoot)
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'Hosted CI only'}
$root=Join-Path $env:RUNNER_TEMP ('c545d-ci-production-mirror-'+[guid]::NewGuid().ToString('N'))
$bin=Join-Path $root 'bin'
$source=(Resolve-Path Record.ps1).Path
$settings=(Resolve-Path CommonSettings.ps1).Path
$ref=Get-Content docs/CORE_GIO_SDK_1288_REFERENCE.json -Raw|ConvertFrom-Json
$sdkBin=Join-Path $SdkRoot 'bin'
foreach($item in $ref.dll_sha256.PSObject.Properties){
  if((Get-FileHash -LiteralPath (Join-Path $sdkBin $item.Name)).Hash -cne $item.Value){throw 'Stock SDK identity'}
}
$prior=@{}
$keys=@('PATH','PSModulePath','LOCALAPPDATA','GST_REGISTRY','GST_PLUGIN_SCANNER','GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH','GST_PLUGIN_SYSTEM_PATH_1_0','GST_TRACERS','GST_DEBUG','C545D_VIDEO_DECODER')
$keys+=@(Get-ChildItem Env:|Where-Object {$_.Name -match '^C545D_'}|ForEach-Object Name)
foreach($k in ($keys|Sort-Object -Unique)){$prior[$k]=[Environment]::GetEnvironmentVariable($k,'Process')}
New-Item -ItemType Directory -Path $bin|Out-Null
try{
  [IO.File]::WriteAllText((Join-Path $root '.c545d-ci-owned'),'CI_MIRROR_ONLY_NOT_FOR_EXECUTION')
  foreach($name in @('gst-launch-1.0.exe','gst-inspect-1.0.exe','gst-discoverer-1.0.exe','gio-2.0-0.dll','glib-2.0-0.dll')){
    Copy-Item -LiteralPath (Join-Path $sdkBin $name) -Destination (Join-Path $bin $name)
  }
  $ps=Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
  $rows=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tools/New-C545DDemandDualProductionMirrorCI.ps1 -RecordSource $source -SettingsSource $settings -StageRoot $root -ExpectedGioSha256 $ref.dll_sha256.'gio-2.0-0.dll' -ExpectedGlibSha256 $ref.dll_sha256.'glib-2.0-0.dll')
  if($LASTEXITCODE -ne 0 -or $rows.Count -ne 1 -or $rows[0] -notmatch '^C545D_DEMAND_DUAL_MIRROR,rendered=1,'){throw 'Stock mirror'}
  $rows=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tools/New-C545DPrivateOutputSettingsMirrorCI.ps1 -StageRoot $root -OriginalSettingsSource $settings)
  if($LASTEXITCODE -ne 0 -or $rows.Count -ne 1 -or $rows[0] -notmatch '^C545D_PRIVATE_OUTPUT_MIRROR,patched=1,'){throw 'Output mirror'}
  $mirror=Join-Path $root 'Record.ps1'
  $text=[IO.File]::ReadAllText($mirror)
  $anchor='$attempt = 0'
  if([regex]::Matches($text,[regex]::Escape($anchor)).Count -ne 1){throw 'Prelaunch anchor'}
  $cut=$text.IndexOf($anchor,[StringComparison]::Ordinal)
  $prefix=$text.Substring(0,$cut)
  # Retain original source line numbers: append trap on the existing
  # ErrorActionPreference line (no added newline before original source).
  $trapAnchor='$ErrorActionPreference = ''Stop'''
  if([regex]::Matches($prefix,[regex]::Escape($trapAnchor)).Count -ne 1){throw 'Trap anchor'}
  # Whitelist file identity; never export a path, message, FQID or stack.
  $trap=@'
; trap { $__ce=$_; $__cf=[IO.Path]::GetFileName([string]$__ce.InvocationInfo.ScriptName); $__cs=0; if($__cf -cin @('Prelaunch.ps1','PrelaunchImport.ps1')){$__cs=1}elseif($__cf -ceq 'CommonSettings.ps1'){$__cs=2}; Write-Output ('C545D_STOCK_PRELAUNCH_ERROR,line=' + [int]$__ce.InvocationInfo.ScriptLineNumber + ',source=' + $__cs + ',category=' + [int]$__ce.CategoryInfo.Category); exit 3 }
'@
  $trap=$trap.TrimEnd([char[]]"`r`n")
  $prefix=$prefix.Replace($trapAnchor,$trapAnchor+$trap)
  # Instrument only the CI mirror's existing password catch before its
  # generic rethrow. Write-Host avoids contaminating the SecureString return.
  # No change in catch policy, original settings source, or line count.
  $settingsMirror=Join-Path $root 'CommonSettings.ps1'
  $settingsText=[IO.File]::ReadAllText($settingsMirror)
  $catchAnchor="throw 'Cannot decrypt saved password. Use the same Windows user account, or run 01_SETTINGS.cmd.'"
  if([regex]::Matches($settingsText,[regex]::Escape($catchAnchor)).Count -ne 1){throw 'Password catch anchor'}
  $catchProbe=@'
$__ce=$_; $__crypto=0; $__format=0; $__arg=0; $__io=0; $__missing=0; $__load=0; $__ex=$__ce.Exception; while($null -ne $__ex){if($__ex -is [Security.Cryptography.CryptographicException]){$__crypto=1};if($__ex -is [FormatException]){$__format=1};if($__ex -is [ArgumentException]){$__arg=1};if($__ex -is [IO.IOException]){$__io=1};if($__ex -is [Management.Automation.CommandNotFoundException]){$__missing=1};if($__ex -is [IO.FileLoadException]){$__load=1};$__ex=$__ex.InnerException}; Write-Host ('C545D_STOCK_PASSWORD_ERROR,line=' + [int]$__ce.InvocationInfo.ScriptLineNumber + ',category=' + [int]$__ce.CategoryInfo.Category + ',crypto=' + $__crypto + ',format=' + $__format + ',argument=' + $__arg + ',io=' + $__io + ',missing=' + $__missing + ',load=' + $__load + ',convert=' + [int]($__ce.InvocationInfo.MyCommand.Name -ceq 'ConvertTo-SecureString') + ',read=' + [int]($__ce.InvocationInfo.MyCommand.Name -ceq 'Get-Content'));
'@
  $catchProbe=$catchProbe.TrimEnd([char[]]"`r`n")+' '
  $settingsDiagnostic=$settingsText.Replace($catchAnchor,$catchProbe+$catchAnchor)
  if($settingsDiagnostic.Replace($catchProbe+$catchAnchor,$catchAnchor) -cne $settingsText){throw 'Password catch roundtrip'}
  $st=$null;$se=$null
  [void][Management.Automation.Language.Parser]::ParseInput($settingsDiagnostic,[ref]$st,[ref]$se)
  if(@($se).Count){throw 'Password catch syntax'}
  [IO.File]::WriteAllText($settingsMirror,$settingsDiagnostic,[Text.UTF8Encoding]::new($true))
  if($prefix.Contains(' & $gst @gstArgs') -or $prefix.Contains('while ($true)')){throw 'Recording section not removed'}
  $tail=@'
if($cameraIP -cne '127.0.0.1' -or $cameraPass -cne 'CI_DUMMY_NOT_REAL' -or
   $recordRoot -cne (Join-Path $PSScriptRoot 'private-output') -or
   $muxLocationIndex -lt 0 -or (Test-C545DStopRequested)){throw 'Prelaunch gate'}
Write-Output "C545D_STOCK_PRELAUNCH_PASS,decoder=$([int]($decoderLabel -ceq 'avdec_h264')),audio=$([int]($audioChoice.Element -ceq 'avenc_aac')),dts=$([int]$script:useDtsGuard),h264=$([int]$script:useH264InputGuard),audio_ts=$([int]$script:useAudioTimestampGuard),settings=1,dpapi=1,graph=1,recording=0"
exit 0
'@
  $probe=Join-Path $root 'Prelaunch.ps1'
  $probeText=$prefix+[Environment]::NewLine+$tail
  $t=$null;$e=$null
  [void][Management.Automation.Language.Parser]::ParseInput($probeText,[ref]$t,[ref]$e)
  if(@($e).Count){throw 'Probe syntax'}
  [IO.File]::WriteAllText($probe,$probeText,[Text.UTF8Encoding]::new($true))
  foreach($k in $prior.Keys){if($k -match '^C545D_' -or $k -in @('GST_TRACERS','GST_DEBUG')){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_PLUGIN_SCANNER=Join-Path $SdkRoot 'libexec\gstreamer-1.0\gst-plugin-scanner.exe'
  $env:GST_PLUGIN_PATH='';$env:GST_PLUGIN_PATH_1_0='';$env:GST_PLUGIN_SYSTEM_PATH=''
  $env:GST_PLUGIN_SYSTEM_PATH_1_0=Join-Path $SdkRoot 'lib\gstreamer-1.0'
  $local=Join-Path $root 'ci-localappdata'
  $config=Join-Path $local 'C545D_GStreamer'
  New-Item -ItemType Directory -Path $config -Force|Out-Null
  @{camera_ip='127.0.0.1';camera_user='CI_SYNTHETIC_NO_AUTH';output_folder='C:\INVALID_NOT_USED'} |
    ConvertTo-Json -Compress|Set-Content -LiteralPath (Join-Path $config 'settings.json') -Encoding UTF8
  $dummy=Join-Path $root 'create-fake-secret.ps1'
  [IO.File]::WriteAllText($dummy,('param([string]$Path)'+[Environment]::NewLine+
    '$ErrorActionPreference=''Stop'''+[Environment]::NewLine+
    '$fake=ConvertTo-SecureString ''CI_DUMMY_NOT_REAL'' -AsPlainText -Force'+[Environment]::NewLine+
    'ConvertFrom-SecureString $fake | Set-Content -LiteralPath $Path -Encoding ASCII'))
  & $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $dummy -Path (Join-Path $config 'camera_password.dpapi')
  if($LASTEXITCODE -ne 0){throw 'Cross-process dummy DPAPI'}
  $cipher=([IO.File]::ReadAllText((Join-Path $config 'camera_password.dpapi'))).Trim()
  if($cipher -cnotmatch '^[0-9a-fA-F]+$' -or $cipher.Length % 2 -ne 0){throw 'Dummy ciphertext format'}
  $cipher=$null
  $env:LOCALAPPDATA=$local
  $env:PATH="$bin;$sdkBin;$($prior['PATH'])"
  $env:C545D_VIDEO_DECODER='avdec'
  $results=@()
  # Same stock install and ciphertext, separate WinPS children and registries.
  # Arm 0 inherits parent module path; 1 clears it per Microsoft guidance;
  # 2 retains inherited path but explicitly imports the WinPS Security module.
  $arm2=Join-Path $root 'PrelaunchImport.ps1'
  $import='; Import-Module (Join-Path $PSHOME ''Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1'') -ErrorAction Stop'
  $explicit=$probeText.Replace($trapAnchor+$trap,$trapAnchor+$trap+$import)
  if($explicit -ceq $probeText){throw 'Import anchor'}
  $it=$null;$ie=$null
  [void][Management.Automation.Language.Parser]::ParseInput($explicit,[ref]$it,[ref]$ie)
  if(@($ie).Count){throw 'Import syntax'}
  [IO.File]::WriteAllText($arm2,$explicit,[Text.UTF8Encoding]::new($true))
  for($arm=0;$arm -lt 3;$arm++){
  [Environment]::SetEnvironmentVariable('PSModulePath',$prior['PSModulePath'],'Process')
  if($arm -eq 1){[Environment]::SetEnvironmentVariable('PSModulePath',$null,'Process')}
  $env:GST_REGISTRY=Join-Path $root "client-registry-$arm.bin"
  $selected=if($arm -eq 2){$arm2}else{$probe}
  $out=Join-Path $root "probe-$arm.stdout";$err=Join-Path $root "probe-$arm.stderr"
  Write-Output "C545D_STOCK_ARM_BEGIN,id=$arm"
  $stop=Join-Path $root 'ci-live.stop'
  $p=Start-Process -FilePath $ps -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',('"'+$selected+'"'),'-StopFile',('"'+$stop+'"')) -WorkingDirectory $root -RedirectStandardOutput $out -RedirectStandardError $err -PassThru
  try{
    if(!$p.WaitForExit(100000)){throw 'Prelaunch timeout'}
    $rc=$p.ExitCode
    foreach($file in @($out,$err)){if((Get-Item -LiteralPath $file).Length -gt 4000000){throw 'Log bound'}}
    $rows=@(Get-Content -LiteralPath $out)
    $safe=@($rows|Where-Object {$_ -cmatch '^C545D_STOCK_(PRELAUNCH_(PASS,decoder=[01],audio=[01],dts=[01],h264=[01],audio_ts=[01],settings=1,dpapi=1,graph=1,recording=0|ERROR,line=\d+,source=[012],category=\d+)|PASSWORD_ERROR,line=\d+,category=\d+,crypto=[01],format=[01],argument=[01],io=[01],missing=[01],load=[01],convert=[01],read=[01])$'})
    $safe|Write-Output
    $combined=[IO.File]::ReadAllText($out)+[Environment]::NewLine+[IO.File]::ReadAllText($err)
    Write-Output "C545D_STOCK_PRELAUNCH_STAGE,exit=$rc,decoder=$([int]$combined.Contains('Decoder:')),audio=$([int]$combined.Contains('AAC mono 48kHz 192kbps target via')),separator=$([int]$combined.Contains('GStreamer separator validation: PASS')),namer=$([int]$combined.Contains('File naming: GUI-managed')),dpapi_error=$([int]$combined.Contains('Cannot decrypt saved password')),stock=1"
    $pass=[int]($rc -eq 0 -and @($safe|Where-Object {$_ -match '^C545D_STOCK_PRELAUNCH_PASS,decoder=1,audio=1,'}).Count -eq 1)
    $results+=$pass
    Write-Output "C545D_STOCK_ARM_END,id=$arm,qualified=$pass"
  }finally{
    if(!$p.HasExited){$p.Kill();[void]$p.WaitForExit(5000)}
    $p.Dispose()
  }
  }
  if($results.Count -ne 3){throw 'Arm coverage'}
  Write-Output "C545D_STOCK_MODULE_MATRIX,inherited=$($results[0]),reset=$($results[1]),explicit_import=$($results[2]),recording=0"
  if($results[1] -ne 1 -and $results[2] -ne 1){throw 'Neither module isolation arm qualified'}
  Write-Output 'C545D_STOCK_MODULE_ISOLATION_PASS,real_codec_probes=1,cross_process_dpapi=1,stock_sdk=1,native_build=0,recording=0,release_HOLD=1'
}finally{
  foreach($k in $prior.Keys){[Environment]::SetEnvironmentVariable($k,$prior[$k],'Process')}
  if([IO.File]::ReadAllText((Join-Path $root '.c545d-ci-owned')) -ceq 'CI_MIRROR_ONLY_NOT_FOR_EXECUTION'){
    Remove-Item -LiteralPath $root -Recurse -Force
  }
}
