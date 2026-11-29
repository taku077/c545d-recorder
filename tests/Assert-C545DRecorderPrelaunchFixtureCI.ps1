# CI-only reproduction of original Record.ps1's post-codec/prelaunch section.
# No GStreamer, no network, no real camera, no process launch from the graph.
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'CI only'}
$source=(Resolve-Path Record.ps1).Path
$settings=(Resolve-Path CommonSettings.ps1).Path
$root=Join-Path $env:RUNNER_TEMP ('c545d-ci-production-mirror-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root|Out-Null
try{
  [IO.File]::WriteAllText((Join-Path $root '.c545d-ci-owned'),'CI_MIRROR_ONLY_NOT_FOR_EXECUTION')
  [IO.File]::WriteAllText((Join-Path $root 'CommonSettings.ps1'),[IO.File]::ReadAllText($settings))
  $ps=Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
  $mirror=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tools/New-C545DPrivateOutputSettingsMirrorCI.ps1 -StageRoot $root -OriginalSettingsSource $settings)
  if($LASTEXITCODE -ne 0 -or @($mirror|Where-Object {$_ -match '^C545D_PRIVATE_OUTPUT_MIRROR,patched=1,'}).Count -ne 1){throw 'Mirror setup'}
  $text=[IO.File]::ReadAllText($source)
  $tokens=$null;$errors=$null
  $ast=[Management.Automation.Language.Parser]::ParseInput($text,[ref]$tokens,[ref]$errors)
  if(@($errors).Count){throw 'Source syntax'}
  $funcs=@($ast.FindAll({param($a)
    $a -is [Management.Automation.Language.FunctionDefinitionAst] -and $a.Name -ceq 'Gst-Value'
  },$true))
  if($funcs.Count -ne 1){throw 'Gst-Value coverage'}
  $begin='$script:timeDriftGuard = $env:C545D_TIME_DRIFT_GUARD'
  $end='$attempt = 0'
  if([regex]::Matches($text,[regex]::Escape($begin)).Count -ne 1 -or [regex]::Matches($text,[regex]::Escape($end)).Count -ne 1){throw 'Source bounds'}
  $start=$text.IndexOf($begin,[StringComparison]::Ordinal)
  $finish=$text.IndexOf($end,$start,[StringComparison]::Ordinal)
  if($finish -le $start){throw 'Source order'}
  $body=$text.Substring($start,$finish-$start)
  $originalLine=1+([regex]::Matches($text.Substring(0,$start),"\n").Count)
  # The extracted section must end before any recording invocation.
  if($body.Contains('& $gst') -or $body.Contains('Start-Process') -or $body.Contains('while ($true)')){throw 'Unexpected execution in extracted section'}
  $prefix=@'
param([int]$Case,[int]$OriginalLine)
$ErrorActionPreference='Stop'
$env:LOCALAPPDATA=Join-Path $PSScriptRoot 'ci-localappdata'
Remove-Item Env:C545D_TIME_DRIFT_GUARD -ErrorAction SilentlyContinue
$config=Join-Path $env:LOCALAPPDATA 'C545D_GStreamer'
New-Item -ItemType Directory -Path $config -Force|Out-Null
@{camera_ip='127.0.0.1';camera_user='CI_SYNTHETIC_NO_AUTH';output_folder='C:\INVALID_NOT_USED'} |
  ConvertTo-Json -Compress|Set-Content -LiteralPath (Join-Path $config 'settings.json') -Encoding UTF8
ConvertFrom-SecureString (ConvertTo-SecureString 'CI_DUMMY_NOT_REAL' -AsPlainText -Force) |
  Set-Content -LiteralPath (Join-Path $config 'camera_password.dpapi') -Encoding ASCII
$decoder=@('avdec_h264')
$audioEncoder=@('avenc_aac','bitrate=192000','aac-coder=twoloop')
$audioCaps='audio/x-raw,format=F32LE,layout=interleaved,channels=1,rate=48000'
$script:useDtsGuard=[bool]($Case -band 1)
$script:useH264InputGuard=[bool]($Case -band 2)
$script:useAudioTimestampGuard=[bool]($Case -band 4)
$script:useSeiAuFilter=$false
'@
  $prefix+=[Environment]::NewLine+$funcs[0].Extent.Text+[Environment]::NewLine+"try {"+[Environment]::NewLine
  $bodyLine=1+[regex]::Matches($prefix,"\n").Count
  $suffix=@'
if($recordRoot -cne (Join-Path $PSScriptRoot 'private-output') -or
   $cameraIP -cne '127.0.0.1' -or $cameraPass -cne 'CI_DUMMY_NOT_REAL' -or
   $muxLocationIndex -lt 0 -or $pipeline.Count -lt 50){throw 'Prelaunch contract'}
Write-Output "C545D_PRELAUNCH_CASE,case=$Case,settings=1,dpapi=1,graph=1,private_output=1,recording=0"
} catch {
  $line=[int]$_.InvocationInfo.ScriptLineNumber
  $mapped=if($line -ge $BodyLine -and $line -lt ($BodyLine+$BodyLength)){$OriginalLine+$line-$BodyLine}else{0}
  Write-Output "C545D_PRELAUNCH_FAIL,case=$Case,original_line=$mapped"
  exit 3
}
exit 0
'@
  $bodyLength=[regex]::Matches($body,"\n").Count
  $prefix=$prefix.Replace('param([int]$Case,[int]$OriginalLine)','param([int]$Case,[int]$OriginalLine,[int]$BodyLine,[int]$BodyLength)')
  $probe=Join-Path $root 'prelaunch.ps1'
  [IO.File]::WriteAllText($probe,$prefix+$body+$suffix,[Text.UTF8Encoding]::new($true))
  $passed=0
  for($i=0;$i -lt 8;$i++){
    $rows=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $probe -Case $i -OriginalLine $originalLine -BodyLine $bodyLine -BodyLength $bodyLength 2>&1)
    $rc=$LASTEXITCODE
    $safe=@($rows|Where-Object {$_ -is [string] -and $_ -cmatch '^C545D_PRELAUNCH_(CASE,case=[0-7],settings=1,dpapi=1,graph=1,private_output=1,recording=0|FAIL,case=[0-7],original_line=\d+)$'})
    $safe|Write-Output
    if($rc -ne 0 -or $safe -cnotcontains "C545D_PRELAUNCH_CASE,case=$i,settings=1,dpapi=1,graph=1,private_output=1,recording=0"){throw 'Original prelaunch section failed'}
    $passed++
  }
  if($passed -ne 8){throw 'Coverage'}
  Write-Output 'C545D_PRELAUNCH_FIXTURE_PASS,cases=8,original_section=1,winps=1,native_build=0,recording=0,release_HOLD=1'
}finally{
  if([IO.File]::ReadAllText((Join-Path $root '.c545d-ci-owned')) -ceq 'CI_MIRROR_ONLY_NOT_FOR_EXECUTION'){
    Remove-Item -LiteralPath $root -Recurse -Force
  }
}
