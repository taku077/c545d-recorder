#Requires -Version 5.1
<#
 CI-only dual-candidate integration smoke for exact mirrored Record.ps1 and two finite
 localhost RTSP inputs. Does NOT touch a user's PC, camera, settings,
 installed GStreamer, active recording, or credentials.
 Source retains exact 3600s splitmux and original codec/clock/stop policy.
 This tests abrupt termination of the owned loopback TCP RTSP server,
 restart, actual recorder reconnect and both MP4s. Not silent network loss,
 GUI Ctrl+C or real Win10 camera behavior.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$SdkRoot,
  [Parameter(Mandatory=$true)][string]$CandidateDll,
  [Parameter(Mandatory=$true)][string]$CandidateGlib,
  [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ExpectedGioSha256,
  [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ExpectedGlibSha256,
  [Parameter(Mandatory=$true)][string]$ReferenceManifest
)
$ErrorActionPreference='Stop'
$pin=@{
  'gio-2.0-0.dll'='A875107C180FB248236D1E96E14F362F117124DF2FEE1237FA2142B7B363941B'
  'glib-2.0-0.dll'='CAF29CFC1467E3A3E5E91F0F649BD7A501107D9B3C32A2866B08E2ECFA209E3E'
  'gobject-2.0-0.dll'='811DAB4B420E520D91AC3FE5202975CC90CAF2C53EF2F8F0FCE8F8588A735C7A'
  'gmodule-2.0-0.dll'='86BE81A7011EC07E1992CE7A742AD881A80AE38583BBCFFBF973498D4748DAC5'
  'intl-8.dll'='2EF6A23F712FD7B9BF72B2FEF1A1FD5CDE27BA88F7D164E9E6DE18936C1F51B0'
  'z-1.dll'='B84851F9084247F466C076EE993BD5A92F3462466C4877B5C4ECC4125743A060'
}
$candidateSha=$ExpectedGioSha256.ToUpperInvariant()
$coreSha=$ExpectedGlibSha256.ToUpperInvariant()
$recordProcess=$null;$recordChild=$null;$firstChild=$null;$firstFile=$null;$firstHash=$null;$firstExitTime=$null;$firstExitCode=$null;$moduleVerified=0;$faultAt=$null;$faultInjected=0;$serverRestarted=0;$firstMediaOk=0;$secondMediaOk=0
. (Join-Path $PSScriptRoot 'Assert-C545DDemandLoadedModulesCI.ps1')
$stage=$null;$server=$null;$stopJob=$null;$owned=$false
$phase='PREP';$serverReady=$false;$recordExit=259;$filesCount=0
$launchObserved=0;$policyStop=0;$eosObserved=0;$mp4Decoded=0
$metric=@{};$snapshot=@{};$prior=@{}
try {
  if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or
     $env:RUNNER_ENVIRONMENT -cne 'github-hosted' -or -not [Environment]::Is64BitProcess -or
     -not $env:RUNNER_TEMP){throw 'NOT_DISPOSABLE_WINDOWS_CI'}
  $temp=[IO.Path]::GetFullPath($env:RUNNER_TEMP).TrimEnd('\')
  $tempObj=Get-Item -LiteralPath $temp -Force
  if(-not $tempObj.PSIsContainer -or
     ($tempObj.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){throw 'UNSAFE_CI_TEMP'}
  $sdkBin=Join-Path $SdkRoot 'bin'
  $sdkRef=Get-Content -LiteralPath $ReferenceManifest -Raw | ConvertFrom-Json
  if($sdkRef.schema -ne 1 -or $sdkRef.install_approved -ne $false -or
     $sdkRef.sdk -cne 'gstreamer-1.0-msvc-x86_64-1.28.8' -or
     @($sdkRef.dll_sha256.PSObject.Properties.Name).Count -ne 6){
    throw 'REFERENCE_NOT_PINNED'
  }
  foreach($key in $pin.Keys){
    if(([string]$sdkRef.dll_sha256.PSObject.Properties[$key].Value).ToUpperInvariant() -cne $pin[$key] -or
       (Get-FileHash -LiteralPath (Join-Path $sdkBin $key) -Algorithm SHA256).Hash -cne $pin[$key]){
      throw 'OFFICIAL_SDK_CHANGED'
    }
  }
  if((Get-FileHash -LiteralPath $CandidateDll -Algorithm SHA256).Hash -cne $candidateSha -or
     (Get-FileHash -LiteralPath $CandidateGlib -Algorithm SHA256).Hash -cne $coreSha -or
     $candidateSha -cne $pin['gio-2.0-0.dll'] -or $coreSha -cne $pin['glib-2.0-0.dll']){
    throw 'CANDIDATE_CHANGED'
  }
  $source=(Resolve-Path -LiteralPath 'Record.ps1').Path
  $settings=(Resolve-Path -LiteralPath 'CommonSettings.ps1').Path
  foreach($src in @($source,$settings,$CandidateDll,$CandidateGlib)){
    $snapshot[$src]=(Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash
  }
  $stage=Join-Path $temp ('c545d-ci-production-mirror-'+[guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory -Path $stage -ErrorAction Stop | Out-Null
  [IO.File]::WriteAllText((Join-Path $stage '.c545d-ci-owned'),'CI_MIRROR_ONLY_NOT_FOR_EXECUTION')
  $owned=$true
  $bin=Join-Path $stage 'bin'
  New-Item -ItemType Directory -Path $bin | Out-Null
  foreach($exe in @('gst-launch-1.0.exe','gst-inspect-1.0.exe','gst-discoverer-1.0.exe')){
    Copy-Item -LiteralPath (Join-Path $sdkBin $exe) -Destination (Join-Path $bin $exe)
    if((Get-FileHash -LiteralPath (Join-Path $bin $exe) -Algorithm SHA256).Hash -cne
       (Get-FileHash -LiteralPath (Join-Path $sdkBin $exe) -Algorithm SHA256).Hash){
      throw 'STAGED_EXE_CHANGED'
    }
  }
  Copy-Item -LiteralPath $CandidateDll -Destination (Join-Path $bin 'gio-2.0-0.dll')
  if((Get-FileHash -LiteralPath (Join-Path $bin 'gio-2.0-0.dll') -Algorithm SHA256).Hash -cne $candidateSha){
    throw 'STAGED_GIO_CHANGED'
  }
  Copy-Item -LiteralPath $CandidateGlib -Destination (Join-Path $bin 'glib-2.0-0.dll')
  if((Get-FileHash -LiteralPath (Join-Path $bin 'glib-2.0-0.dll')).Hash -cne $coreSha){throw 'STAGED_GLIB_CHANGED'}
  $ps=Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
  $rows=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools/New-C545DDemandDualProductionMirrorCI.ps1' -RecordSource $source -SettingsSource $settings -StageRoot $stage -ExpectedGioSha256 $candidateSha -ExpectedGlibSha256 $coreSha)
  if($LASTEXITCODE -ne 0 -or $rows.Count -ne 1 -or
     $rows[0] -cne 'C545D_DEMAND_DUAL_MIRROR,rendered=1,exact_one_statement=1,source_syntax=1,dual_candidate_pinned=1,host_executed=0,rtsp_contacted=0,install_approved=0,live_tapo_authorized=0,reason=CI_ONLY_MIRROR_PASS'){
    throw 'SOURCE_MIRROR_REFUSED'
  }
  $rows=@(& $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools/New-C545DPrivateOutputSettingsMirrorCI.ps1' -StageRoot $stage -OriginalSettingsSource $settings)
  if($LASTEXITCODE -ne 0 -or $rows.Count -ne 1 -or
     $rows[0] -cne 'C545D_PRIVATE_OUTPUT_MIRROR,patched=1,single_assignment=1,source_syntax=1,private_only=1,host_executed=0,rtsp_contacted=0,install_approved=0,live_tapo_authorized=0,reason=CI_PRIVATE_OUTPUT_MIRROR_PASS'){
    throw 'OUTPUT_MIRROR_REFUSED'
  }
  $expected=[IO.File]::ReadAllText($source).Replace('$bin = Find-GstBin',
      ('$bin = [IO.Path]::GetFullPath('''+$bin.Replace("'","''")+''')'))
  if([IO.File]::ReadAllText((Join-Path $stage 'Record.ps1')) -cne $expected){
    throw 'RECORDER_MIRROR_NOT_EXACT'
  }
  # After exact mirror verification, change only the private mux arguments.
  # Never change the repository source or the frozen monitored release.
  $phase='ROBUST_MIRROR'
  $needle="'async-finalize=false','send-keyframe-requests=true'"
  $replacement=$needle+",'use-robust-muxing=true',('muxer='+(Gst-Value 'mp4mux reserved-max-duration=3600000000000 reserved-moov-update-period=1000000000'))"
  if([regex]::Matches($expected,[regex]::Escape($needle)).Count -ne 1){throw 'ROBUST_MIRROR_ANCHOR'}
  $robustExpected=$expected.Replace($needle,$replacement)
  $privateRecorder=Join-Path $stage 'Record.ps1'
  [IO.File]::WriteAllText($privateRecorder,$robustExpected,[Text.UTF8Encoding]::new($true))
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  $tokens=$null;$parseErrors=$null
  [void][Management.Automation.Language.Parser]::ParseFile($privateRecorder,[ref]$tokens,[ref]$parseErrors)
  if(@($parseErrors).Count){throw 'ROBUST_MIRROR_SYNTAX'}
  Write-Output 'C545D_ROBUST_TCP_MIRROR,only_mux_args=1,async_finalize=0,update_ns=1000000000,reserve_ns=3600000000000,real_tapo=0'
  $phase='ENV'
  $keys=@('PATH','LOCALAPPDATA','GST_PLUGIN_SCANNER','GST_REGISTRY','GST_TRACERS','GST_DEBUG',
      'GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH','GST_PLUGIN_SYSTEM_PATH_1_0',
      'C545D_CI_DEFER_APPINFO','C545D_DIAG_UWP_CACHE_DISPLAYNAME','C545D_DIAG_UWP_CACHE_EVENT_BRIDGE',
      'C545D_DIAG_UWP_C_BRIDGE_DLL','C545D_DIAG_UWP_NATIVE_PATH','C545D_VIDEO_DECODER')
  $keys+=@(Get-ChildItem Env:|Where-Object {$_.Name -match '^C545D_'}|ForEach-Object Name)
  foreach($key in ($keys|Sort-Object -Unique)){
    $prior[$key]=[Environment]::GetEnvironmentVariable($key,'Process')
  }
  foreach($key in $prior.Keys){if($key -match '^C545D_' -or $key -in @('GST_TRACERS','GST_DEBUG')){Remove-Item "Env:$key" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_PLUGIN_SCANNER=Join-Path $SdkRoot 'libexec\gstreamer-1.0\gst-plugin-scanner.exe'
  $env:GST_REGISTRY=Join-Path $stage 'registry.bin'
  $env:GST_PLUGIN_PATH=''
  $env:GST_PLUGIN_PATH_1_0=''
  $env:GST_PLUGIN_SYSTEM_PATH=''
  $env:GST_PLUGIN_SYSTEM_PATH_1_0=Join-Path $SdkRoot 'lib\gstreamer-1.0'
  $localData=Join-Path $stage 'ci-localappdata'
  $config=Join-Path $localData 'C545D_GStreamer'
  New-Item -ItemType Directory -Path $config -Force | Out-Null
  @{
    camera_ip='127.0.0.1'
    camera_user='CI_SYNTHETIC_NO_AUTH'
    output_folder='C:\INVALID_NOT_USED'
  } | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $config 'settings.json') -Encoding UTF8
  $dummyScript=Join-Path $stage 'create-fake-secret.ps1'
  [IO.File]::WriteAllText($dummyScript,(
    'param([string]$Path)'+[Environment]::NewLine+
    '$ErrorActionPreference=''Stop'''+[Environment]::NewLine+
    '$fake=ConvertTo-SecureString ''CI_DUMMY_NOT_REAL'' -AsPlainText -Force'+[Environment]::NewLine+
    'ConvertFrom-SecureString $fake | Set-Content -LiteralPath $Path -Encoding ASCII'
  ))
  $dummyFile=Join-Path $config 'camera_password.dpapi'
  & $ps -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $dummyScript -Path $dummyFile
  if($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $dummyFile)){
    throw 'DUMMY_SECRET_SETUP_FAILED'
  }
  $cipher=([IO.File]::ReadAllText($dummyFile)).Trim()
  if($cipher -cnotmatch '^[0-9a-fA-F]+$' -or $cipher.Length % 2 -ne 0){throw 'DUMMY_SECRET_FORMAT'}
  $cipher=$null
  $env:LOCALAPPDATA=$localData
  $stop=Join-Path $stage 'ci-live.stop'
  if(Test-Path -LiteralPath $stop){throw 'EARLY_STOP_MARKER'}
  $phase='COMPILER'
  $lib=Join-Path $SdkRoot 'lib'
  $inc=Join-Path $SdkRoot 'include'
  $exe=Join-Path $stage 'c545d_finite_rtsp_server.exe'
  $args=@('/nologo','/W4','/MD','/O2','/TC','/DC545D_CI_RTSP_IDENTITY',
    ('/I'+(Join-Path $inc 'gstreamer-1.0')),
    ('/I'+(Join-Path $inc 'glib-2.0')),
    ('/I'+(Join-Path $lib 'glib-2.0\include')),
    'tests/c545d_ci_finite_rtsp_server.c',('/Fe:'+$exe),
    '/link',('/LIBPATH:'+$lib),
    'gstrtspserver-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
  $compileOutput=@(& cl.exe @args 2>&1)
  if($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $exe)){
    throw 'FINITE_RTSP_COMPILE_FAILED'
  }
  $phase='RTSP_BIND'
  $svrOut=Join-Path $stage 'server.stdout'
  $svrErr=Join-Path $stage 'server.stderr'
  $server=Start-Process -FilePath $exe -ArgumentList 'server' -PassThru -WorkingDirectory $temp -RedirectStandardOutput $svrOut -RedirectStandardError $svrErr
  $ready='C545D_FINITE_RTSP_SERVER,ready=1,loopback_only=1,port=554,streams=2,video_frames_per_stream=330,pcma_buffers_per_stream=550,real_camera=0'
  for($i=0;$i -lt 160;$i++){
    Start-Sleep -Milliseconds 100
    if($server.HasExited){break}
    if(Test-Path -LiteralPath $svrOut){
      try {
        $fd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
        try {
          $rdr=[IO.StreamReader]::new($fd)
          $serverReady=$rdr.ReadToEnd().Contains($ready)
        } finally {$fd.Dispose()}
      } catch [IO.IOException] {}
    }
    if($serverReady){break}
  }
  if(-not $serverReady){throw 'FINITE_RTSP_NOT_READY'}
  $env:PATH="$bin;$sdkBin;$($prior['PATH'])"
  $env:GST_REGISTRY=Join-Path $stage 'client-registry.bin'
  $env:C545D_VIDEO_DECODER='avdec'
  $phase='RECORDER_LIVE'
  # No stop marker until the second distinct native child is verified.
  # Terminate only our own synthetic server before its natural 22s EOF.
  $recorder=Join-Path $stage 'Record.ps1'
  $privateErr=Join-Path $stage 'record.stderr'
  $privateOut=Join-Path $stage 'record.stdout'
  # Stock same-SDK three-arm test proved clearing the inherited PS7 module
  # path before Start-Process fixes WinPS5.1 prelaunch. Scope the change to
  # this child launch only; keep the original mirrored Record.ps1 intact.
  $savedModulePath=[Environment]::GetEnvironmentVariable('PSModulePath','Process')
  try {
    [Environment]::SetEnvironmentVariable('PSModulePath',$null,'Process')
  $recordProcess=Start-Process -FilePath $ps -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',('"' + $recorder + '"'),'-StopFile',('"' + $stop + '"')) -WorkingDirectory $stage -RedirectStandardOutput $privateOut -RedirectStandardError $privateErr -PassThru
  } finally {
    [Environment]::SetEnvironmentVariable('PSModulePath',$savedModulePath,'Process')
  }
  Write-Output 'C545D_DEMAND_RECORDER_MODULE_PATH,child_reset=1,parent_restored=1,source_unchanged=1'
  $expectedExe=Join-Path $bin 'gst-launch-1.0.exe'
  $timer=[Diagnostics.Stopwatch]::StartNew()
  $polls=0;$childSeen=0;$exeSeen=0;$graphSeen=0;$mountsSeen=0;$mountReadOk=0;$mountReadIo=0
  while(!$recordProcess.HasExited -and $timer.Elapsed.TotalSeconds -lt 115){
    if($firstChild -and !$faultInjected -and $timer.ElapsedMilliseconds -ge $faultAt){
      if($firstChild.HasExited -or $server.HasExited -or
         ([DateTime]::Now-$firstChild.StartTime).TotalSeconds -ge 18 -or
         $server.Path -ine $exe){throw 'TCP_FAULT_WINDOW_INVALID'}
      # Only the Process object returned by our own Start-Process is killed.
      $server.Kill()
      if(!$server.WaitForExit(5000)){throw 'TCP_SERVER_STOP_TIMEOUT'}
      $server.Dispose();$server=$null
      $faultInjected=1
      Write-Output 'C545D_TCP_FAULT_INJECTED,owned_server=1,recorder_alive=1,stop_marker=0'
      Start-Sleep -Milliseconds 2000
      $svrOut=Join-Path $stage 'server-restarted.stdout'
      $svrErr=Join-Path $stage 'server-restarted.stderr'
      $saved=@{}
      foreach($k in @('PATH','GST_REGISTRY','C545D_CI_DEFER_APPINFO','C545D_DIAG_UWP_CACHE_DISPLAYNAME','C545D_DIAG_UWP_CACHE_EVENT_BRIDGE','C545D_DIAG_UWP_C_BRIDGE_DLL','C545D_DIAG_UWP_NATIVE_PATH','C545D_VIDEO_DECODER')){
        $saved[$k]=[Environment]::GetEnvironmentVariable($k,'Process')
      }
      try {
        foreach($k in $saved.Keys){if($k -match '^C545D_'){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}}
        $env:PATH="$sdkBin;$($prior['PATH'])"
        $env:GST_REGISTRY=Join-Path $stage 'server-restart-registry.bin'
        $server=Start-Process -FilePath $exe -ArgumentList 'server' -PassThru -WorkingDirectory $temp -RedirectStandardOutput $svrOut -RedirectStandardError $svrErr
      } finally {
        foreach($k in $saved.Keys){[Environment]::SetEnvironmentVariable($k,$saved[$k],'Process')}
      }
      for($i=0;$i -lt 100;$i++){
        if($server.HasExited){break}
        try{
          $fd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
          try{$rd=[IO.StreamReader]::new($fd);if($rd.ReadToEnd().Contains($ready)){$serverRestarted=1;break}}finally{$fd.Dispose()}
        }catch [IO.IOException]{}
        Start-Sleep -Milliseconds 100
      }
      if(!$serverRestarted){throw 'TCP_SERVER_RESTART_FAILED'}
      Write-Output 'C545D_TCP_SERVER_RESTART_PASS,loopback=1'
    }
    if(Test-Path -LiteralPath $stop){throw 'EARLY_STOP_MARKER'}
    if($firstChild -and $firstChild.HasExited -and !$firstHash){
      # Keep the Process-owned native handle open until Dispose in finally.
      # Snapshot exact exit time/code immediately after observing termination.
      try {
        $firstExitTime=$firstChild.ExitTime
        $firstExitCode=$firstChild.ExitCode
      } catch {throw 'RECONNECT_EXIT_TIME_UNAVAILABLE'}
      if(!$faultInjected){throw 'TCP_FAULT_WINDOW_INVALID'}
      Write-Output "C545D_TCP_FIRST_EXIT,exit_code=$firstExitCode"
      $firstFiles=@(Get-ChildItem -LiteralPath (Join-Path $stage 'private-output') -Filter '*.mp4' -File)
      if($firstFiles.Count -gt 1){throw 'RECONNECT_FIRST_MP4'}
      if($firstFiles.Count -eq 1){
        $firstFile=$firstFiles[0].FullName
        $firstHash=(Get-FileHash -LiteralPath $firstFile -Algorithm SHA256).Hash
        Write-Output "C545D_TCP_FIRST_FILE,present=1,bytes=$($firstFiles[0].Length)"
      }else{
        $firstHash='MISSING'
        Write-Output 'C545D_TCP_FIRST_FILE,present=0,bytes=0'
      }
    }
    # Direct children only; the actual pipeline includes splitmuxsink and
    # both stream inputs. Never emit command lines (even synthetic ones).
    $polls++
    $children=@(Get-CimInstance -ClassName Win32_Process -Filter "ParentProcessId=$($recordProcess.Id)" |
      Where-Object {$_.Name -ieq 'gst-launch-1.0.exe'})
    if($children.Count){$childSeen=1}
    $exact=@($children|Where-Object {$_.ExecutablePath -ieq $expectedExe -and $_.CreationDate -ge $recordProcess.StartTime})
    if($exact.Count){$exeSeen=1}
    $recordCandidates=@($exact|Where-Object {$_.CommandLine -match '\bsplitmuxsink\b' -and
        $_.CommandLine -match '/stream1\b' -and $_.CommandLine -match '/stream6\b'})
    if($recordCandidates.Count){$graphSeen=1}
    if($recordCandidates.Count -gt 1){throw 'Ambiguous recording child'}
    if($recordCandidates.Count -eq 1 -and $firstChild -and [int]$recordCandidates[0].ProcessId -eq $firstChild.Id){
      Start-Sleep -Milliseconds 200
      continue
    }
    if($recordCandidates.Count -eq 1){
      if($recordCandidates[0].CommandLine -notmatch '\bavdec_h264\b' -or
         $recordCandidates[0].CommandLine -notmatch '\bavenc_aac\b' -or
         $recordCandidates[0].CommandLine -notmatch '\bmax-size-time=3600000000000\b'){throw 'Recording graph qualification mismatch'}
      $recordChild=[Diagnostics.Process]::GetProcessById([int]$recordCandidates[0].ProcessId)
      if([math]::Abs(($recordChild.StartTime-$recordCandidates[0].CreationDate).TotalSeconds) -gt 1){throw 'Recording child creation mismatch'}
      # RTSP media creation demonstrates this is the live recording stage.
      $readyText=''
       # Redirected server stdout is still held open by the writer. Match
       # the already working watchdog's shared-read contract.
       try {
         $liveFd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
         try {
           $liveReader=[IO.StreamReader]::new($liveFd)
           $readyText=$liveReader.ReadToEnd()
           $mountReadOk++
         } finally {$liveFd.Dispose()}
       } catch [IO.IOException] {$mountReadIo++}
      $requiredMounts=1 # Each server generation has a distinct stdout file.
      $wideCount=[regex]::Matches($readyText,'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0').Count
      $teleCount=[regex]::Matches($readyText,'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0').Count
      if($wideCount -eq $requiredMounts -and $teleCount -eq $requiredMounts){
        $mountsSeen=1
        $verified=@(Assert-C545DDemandLoadedModulesCI -Child $recordChild -ExpectedExecutable $expectedExe -ExpectedBin $bin -GioSha256 $candidateSha -GlibSha256 $coreSha)
        if($verified.Count -ne 1 -or !$verified[0].StartsWith('C545D_DEMAND_LOADED_MODULES_PASS,')){throw 'Loaded module gate missing'}
        $moduleVerified++
        Write-Output $verified[0]
        if(!$firstChild){
          # GetProcessById does not necessarily retain a native process
          # handle. Acquire it while alive; Process owns it until disposal.
          if($recordChild.HasExited){throw 'RECONNECT_FIRST_HANDLE'}
          try {
            $held=$recordChild.SafeHandle
            if($held.IsInvalid -or $held.IsClosed){throw 'Invalid handle'}
          } catch {throw 'RECONNECT_FIRST_HANDLE'}
          $firstChild=$recordChild;$recordChild=$null
          # Later fault phase: preserve the existing 5s source-identity gate.
          # The prior 6s phase recovered 43 frames / 147456 audio samples,
          # below that gate. Keep the owned-process <18s guard unchanged.
          $faultAt=$timer.ElapsedMilliseconds+10000
          Write-Output 'C545D_ROBUST_TCP_FAULT_SCHEDULE,after_verified_ms=10000,min_identity_seconds=5'
          Write-Output 'C545D_RECONNECT_FIRST_CHILD_PASS,loaded_dual=1,stop_marker=0'
          continue
        }
        if(!$firstChild.HasExited -or !$firstHash){throw 'RECONNECT_FIRST_MP4'}
        if($null -eq $firstExitTime -or $null -eq $firstExitCode -or !$serverRestarted){throw 'RECONNECT_EXIT_TIME_UNAVAILABLE'}
        $backoffMs=[long]($recordChild.StartTime-$firstExitTime).TotalMilliseconds
        if($backoffMs -lt 19000 -or $backoffMs -gt 35000){throw 'RECONNECT_BACKOFF'}
        if($recordChild.HasExited -or (Test-Path -LiteralPath $stop)){throw 'RECONNECT_SECOND_CHILD'}
        Write-Output "C545D_RECONNECT_SECOND_CHILD_PASS,loaded_dual=1,distinct_child=1,wide_mounts=$wideCount,tele_mounts=$teleCount,backoff_ms=$backoffMs"
        [IO.File]::WriteAllText($stop,'CI_SECOND_MOUNTS_VERIFIED_STOP')
        break
      }
      $recordChild.Dispose();$recordChild=$null
    }
    Start-Sleep -Milliseconds 100
  }
  if($moduleVerified -ne 2){throw 'RECONNECT_SECOND_CHILD'}
  if(!$recordProcess.WaitForExit(120000)){throw 'Recorder exit timeout'}
  $recordExit=$recordProcess.ExitCode
  foreach($log in @($privateOut,$privateErr)){
    if((Get-Item -LiteralPath $log).Length -gt 4000000){throw 'Recorder log bound'}
  }
  $text=[IO.File]::ReadAllText($privateOut)
  # Emit only numeric stage/known-category flags; never raw stdout/stderr,
  # process command lines, paths, settings, or RTSP credentials.
  $errText=[IO.File]::ReadAllText($privateErr)
  $combined=$text+[Environment]::NewLine+$errText
  $runtime=[int]$text.Contains('GStreamer runtime:')
  $decoder=[int]$text.Contains('Decoder:')
  $audio=[int]$text.Contains('AAC mono 48kHz 192kbps target via')
  $launch=[int]$text.Contains('GStreamer launching (EOS enabled); attempt=')
  $missing=[int]($combined -match 'Missing GStreamer elements:')
  $decoderFail=[int]($combined -match 'No H\.264 decoder passed|Decoder smoke test (error|timed out)')
  $audioFail=[int]($combined -match 'No high-quality AAC encoder passed')
  $settingsFail=[int]($combined -match 'First-time setup:|chosen recording folder is unavailable|Read-Host|NonInteractive mode')
  $passwordFail=[int]$combined.Contains('Cannot decrypt saved password')
  $commandFail=[int]($combined -match 'CommandNotFoundException|CouldNotAutoloadMatchingModule')
  Write-Output "C545D_DEMAND_RECORDER_PRELAUNCH_ERROR_FLAGS,password=$passwordFail,command=$commandFail"
  $loaderFail=[int]($combined -match '0xc0000135|0xc000007b|0xc0000139|Entry Point Not Found|specified module could not be found')
  $fd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
  try{
    $reader=[IO.StreamReader]::new($fd)
    $srvText=$reader.ReadToEnd()
  }finally{$fd.Dispose()}
  $wide=[int]$srvText.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
  $tele=[int]$srvText.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
  Write-Output "C545D_DEMAND_RECORDER_STARTUP,exit=$recordExit,polls=$polls,runtime=$runtime,decoder=$decoder,audio=$audio,launch=$launch,child=$childSeen,exe=$exeSeen,graph=$graphSeen,mounts_observed=$mountsSeen,wide=$wide,tele=$tele,modules=$moduleVerified,missing_elements=$missing,decoder_fail=$decoderFail,audio_fail=$audioFail,settings_fail=$settingsFail,loader_fail=$loaderFail"
  Write-Output "C545D_DEMAND_RECORDER_MOUNT_READ,ok=$mountReadOk,io=$mountReadIo,observed=$mountsSeen"
  if($moduleVerified -ne 2){throw 'Recording child not qualified'}
  # The demand flag is inherited from the controller, not observed inside
  # the child. Zero route scans is a separate behavioral gate.
  $routeCount=[regex]::Matches($text+[Environment]::NewLine+[IO.File]::ReadAllText($privateErr),'C545D_ROUTE_SCAN,').Count
  if($routeCount -ne 0){throw 'Unexpected AppInfo route scans'}
  if($text -notmatch '(?m)^Decoder: avdec_h264\s*$' -or
     $text -notmatch '(?m)^Audio: stream1 only, AAC mono 48kHz 192kbps target via avenc_aac \(FFmpeg/libav\) \[synthetic MP4 check PASS\]\s*$'){throw 'Negotiated codec mismatch'}
  Write-Output 'C545D_STOCK_TCP_ENV,stock_hashes=2,requested_defer=0,route_scans=0,avdec=1,avenc_aac=1,hour_config=1'
  $launchObserved=[int]$text.Contains('GStreamer launching (EOS enabled); attempt=1')
  $policyStop=[int]$text.Contains('Recorder exit policy: stop')
  $eosObserved=[int]$text.Contains('Recording stopped by GUI; GStreamer EOS completed.')
  $actualRtspError=[int]([IO.File]::ReadAllText($privateErr) -match 'Could not connect to server|404 Not Found|Unauthorized')
  $outFiles=@(Get-ChildItem -LiteralPath (Join-Path $stage 'private-output') -Filter '*.mp4' -File -ErrorAction SilentlyContinue)
  $filesCount=$outFiles.Count
  $safeStop=Test-Path -LiteralPath $stop
  $returnObserved=[int]$text.Contains('GStreamer returned; exitCode=')
  $launches=[regex]::Matches($text,'GStreamer launching \(EOS enabled\); attempt=').Count
  $lastExit=[regex]::Matches($text,'GStreamer returned; exitCode=(-?[0-9]+); stopMarker=(True|False)')
  $nativeRc=if($lastExit.Count -gt 0){[int]$lastExit[$lastExit.Count-1].Groups[1].Value}else{999}
  $markerAtReturn=[int]($lastExit.Count -gt 0 -and $lastExit[$lastExit.Count-1].Groups[2].Value -ceq 'True')
  $reconnectAction=[int]$text.Contains('Recorder exit policy: reconnect')
  $lastMp4Bytes=if($filesCount -gt 0){[long](($outFiles|Measure-Object Length -Sum).Sum)}else{0}
  $reconnectCount=[regex]::Matches($text,'Recorder exit policy: reconnect').Count
  $stopCount=[regex]::Matches($text,'Recorder exit policy: stop').Count
  $firstReturn=[int]($lastExit.Count -eq 2 -and [int]$lastExit[0].Groups[1].Value -eq $firstExitCode -and $lastExit[0].Groups[2].Value -ceq 'False')
  $hashPreserved=[int]($firstHash -ne 'MISSING' -and $firstFile -and (Test-Path -LiteralPath $firstFile -PathType Leaf) -and (Get-FileHash -LiteralPath $firstFile -Algorithm SHA256).Hash -ceq $firstHash)
  Write-Output "C545D_RECONNECT_POLICY,first_return_without_stop=$firstReturn,reconnect_count=$reconnectCount,stop_count=$stopCount,first_hash_preserved=$hashPreserved,files=$filesCount"
  $srvStream=''
  if(Test-Path -LiteralPath $svrOut){
    $readFd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,
                 [IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try {
      $streamReader=[IO.StreamReader]::new($readFd)
      $srvStream=$streamReader.ReadToEnd()
    } finally {$readFd.Dispose()}
  }
  $wideRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
  $teleRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
  Write-Output "C545D_RECORDER_LIVE_RTSP_STAGE,launch=$launchObserved,launch_count=$launches,returned=$returnObserved,source_stop_marker=$([int]$safeStop),stop_at_gst_return=$markerAtReturn,wide_rtsp_requested=$wideRequested,tele_rtsp_requested=$teleRequested,policy_stop=$policyStop,policy_reconnect=$reconnectAction,gst_exit=$nativeRc,eos_message=$eosObserved,mp4_count=$filesCount,first_mp4_bytes=$lastMp4Bytes,rtsp_error=$actualRtspError,record_exit_nonzero=$([int]($recordExit -ne 0)),real_camera=0"
  if($recordExit -ne 0 -or $launchObserved -ne 1 -or
     $launches -ne 2 -or -not $safeStop -or $markerAtReturn -ne 1 -or
     $wideRequested -ne 1 -or $teleRequested -ne 1 -or $policyStop -ne 1 -or
     $filesCount -ne $(if($firstHash -eq 'MISSING'){1}else{2}) -or !$faultInjected -or !$serverRestarted -or $nativeRc -ne 0 -or $eosObserved -ne 1 -or $reconnectAction -ne 1 -or
     $reconnectCount -ne 1 -or $stopCount -ne 1 -or $firstReturn -ne 1){
    throw 'RECORDER_LIVE_GATE_NOT_PASSED'
  }
  $phase='MP4_VERIFY'
  foreach($key in $prior.Keys){if($key -match '^C545D_'){Remove-Item "Env:$key" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_REGISTRY=Join-Path $stage 'verify-registry.bin'
  # Independent structured topology check; keep existing discovery and full decode.
  $topology=Join-Path $stage 'media-topology.exe'
  $topArgs=@('/nologo','/W4','/MD','/O2','/TC',
    ('/I'+(Join-Path $inc 'gstreamer-1.0')),
    ('/I'+(Join-Path $inc 'glib-2.0')),
    ('/I'+(Join-Path $lib 'glib-2.0\include')),
    'tests/c545d_media_topology_ci.c',('/Fo'+(Join-Path $stage 'media-topology.obj')),('/Fe:'+$topology),
    '/link',('/LIBPATH:'+$lib),'gstpbutils-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
  $topCompile=@(& cl.exe @topArgs 2>&1)
  if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $topology)){throw 'LIVE_MP4_TOPOLOGY_COMPILE_FAILED'}
  $verifiedFiles=0
  $firstFailure=0;$secondFailure=0;$fragmentDiagnosticsOk=1;$firstVideo=0L;$firstAudio=0L;$firstMoov=0
  # Test recovered output first; classify the pre-cut fragment separately.
  foreach($f in @($outFiles|Sort-Object @{Expression={ [int]($_.FullName -ieq $firstFile) }})){
  $isFirst=($f.FullName -ieq $firstFile)
  $role=if($isFirst){1}else{2}
  # Qualified independent diagnostic before any short-circuiting strict gate.
  $diagRows=@(& python tests/check_c545d_tcp_fragment_diagnostic_ci.py $sdkBin $stage $f.FullName $role 2>&1)
  $diagRc=$LASTEXITCODE
  $diagRows|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_(BOXES,role=[12],layout_complete=[01],ftyp=\d+,moov=\d+,mdat=\d+,moof=\d+|CAPS,role=[12],discover_status=[012],h264=[01],aac=[01],width=[01],height=[01],fps=[01],rate=[01],mono=[01]|DECODE,role=[12],track=(video|audio),status=[012],aligned=[01],units=\d+|DIAGNOSTIC_COMPLETE,qualification_not_implied=1|DIAGNOSTIC_FAIL)$'}|Write-Output
  $diagComplete=[int]($diagRc -eq 0 -and @($diagRows|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_CAPS,'}).Count -eq 1 -and @($diagRows|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,'}).Count -eq 2 -and $diagRows -ccontains 'C545D_TCP_FRAGMENT_DIAGNOSTIC_COMPLETE,qualification_not_implied=1')
  Write-Output "C545D_TCP_FRAGMENT_DIAG_STATUS,role=$role,complete=$diagComplete"
  if(!$diagComplete){$fragmentDiagnosticsOk=0}
  if($isFirst){
    $box=@($diagRows|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_BOXES,role=1,layout_complete=1,ftyp=1,moov=1,mdat=1,moof=0$'})
    $firstMoov=[int]($box.Count -eq 1)
    foreach($row in $diagRows){
      if($row -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=(video|audio),status=0,aligned=1,units=(\d+)$'){
        if($Matches[1] -ceq 'video'){$firstVideo=[long]$Matches[2]}else{$firstAudio=[long]$Matches[2]}
      }
    }
  }
  $mediaStage=1
  try {
  if($f.Length -lt 30000){throw 'MP4_TOO_SMALL'}
  $mediaStage=2
  $uri=([Uri]$f.FullName).AbsoluteUri
  $info=(& (Join-Path $sdkBin 'gst-discoverer-1.0.exe') -v $uri 2>&1 | Out-String)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DISCOVER_FAILED'}
  $mediaStage=3
  foreach($term in @('(?i)h\.?264|video/x-h264','(?i)aac|audio/mpeg',
      '(?i)width:\s*2560','(?i)height:\s*720',
      '(?i)(frame rate|framerate):\s*15/1',
      '(?i)(sample rate|rate):\s*48000',
      '(?i)channels:\s*1\b')){
    if($info -notmatch $term){throw 'LIVE_MP4_CAPS_INVALID'}
  }
  $mediaStage=4
  $dec=@('-q','filesrc',("location="+$f.FullName.Replace('\','/')),
      '!','qtdemux','name=d',
      'd.video_0','!','queue','!','h264parse','!','avdec_h264',
      '!','fakesink','sync=false',
      'd.audio_0','!','queue','!','aacparse','!','avdec_aac',
      '!','fakesink','sync=false')
  $decodeOutput=@(& (Join-Path $sdkBin 'gst-launch-1.0.exe') @dec 2>&1)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DECODE_FAILED'}
  $mediaStage=5
  $topRows=@(& $topology $uri 2>&1)
  $topRc=$LASTEXITCODE
  if($topRc -ne 0 -or $topRows -cnotcontains 'C545D_MEDIA_TOPOLOGY,video=1,audio=1,other=0,qualified=1' -or
     @($topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1$'}).Count -ne 1){throw 'LIVE_MP4_TOPOLOGY_FAILED'}
  $topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY(,video=1,audio=1,other=0,qualified=1|_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1)$'}|Write-Output
  # CI-only distinct source colors/tones; stock decoder verifies candidate output.
  $mediaStage=6
  $idRows=@(& python tests/check_c545d_recorded_source_identity_ci.py (Join-Path $sdkBin 'gst-launch-1.0.exe') $stage $f.FullName 2>&1)
  $idRc=$LASTEXITCODE
  $idRows|Where-Object {$_ -cmatch '^C545D_RTSP_SOURCE_IDENTITY(,left=[01],right=[01],audio=[01],sync_proven=0|_PASS,synthetic=1,real_tapo=0,release_HOLD=1|_FAIL)$'}|Write-Output
  if($idRc -ne 0 -or $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY,left=1,right=1,audio=1,sync_proven=0' -or
     $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY_PASS,synthetic=1,real_tapo=0,release_HOLD=1'){throw 'LIVE_MP4_SOURCE_IDENTITY_FAILED'}
    $verifiedFiles++
    if($isFirst){$firstMediaOk=1}else{$secondMediaOk=1}
    Write-Output "C545D_TCP_MP4_CLASS,role=$role,stage=0,qualified=1,bytes=$($f.Length)"
  }catch{
    # Distinguish the test stage from the cause. A failed gate is not
    # by itself proof of container corruption or source content loss.
    $expected=@('MP4_TOO_SMALL','LIVE_MP4_DISCOVER_FAILED','LIVE_MP4_CAPS_INVALID','LIVE_MP4_DECODE_FAILED','LIVE_MP4_TOPOLOGY_FAILED','LIVE_MP4_SOURCE_IDENTITY_FAILED')
    $reason=[Array]::IndexOf($expected,$_.Exception.Message)+1
    if($reason -ne $mediaStage){$reason=7}
    if($isFirst){$firstFailure=$reason}else{$secondFailure=$reason}
    Write-Output "C545D_TCP_MP4_CLASS,role=$role,stage=$reason,qualified=0,bytes=$($f.Length)"
  }
  }
  if($firstHash -eq 'MISSING'){$firstFailure=8;Write-Output 'C545D_TCP_MP4_CLASS,role=1,stage=8,qualified=0,bytes=0'}
  Write-Output "C545D_TCP_RECOVERY_CAPTURE,first_media=$firstMediaOk,second_media=$secondMediaOk,first_hash_preserved=$hashPreserved,verified_files=$verifiedFiles,first_exit=$firstExitCode,first_failure=$firstFailure,second_failure=$secondFailure"
  # Strict experiment gate: both fragments, original hash, actual playable
  # first fragment with moov and positive bounded coverage. Not zero loss.
  Write-Output "C545D_ROBUST_TCP_RESULT,first_media=$firstMediaOk,second_media=$secondMediaOk,first_moov=$firstMoov,first_video=$firstVideo,first_audio=$firstAudio,hash_preserved=$hashPreserved"
  if(!$firstMediaOk -or !$secondMediaOk -or !$fragmentDiagnosticsOk -or !$hashPreserved -or !$firstMoov -or $firstVideo -lt 15 -or $firstAudio -lt 48000){throw 'TCP_RECOVERY_MEDIA_GATE'}
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  $mp4Decoded=[int]($verifiedFiles -eq 2)
  foreach($src in $snapshot.Keys){
    if((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash -cne $snapshot[$src]){
      throw 'ORIGINAL_BYTES_CHANGED'
    }
  }
  $phase='PASS'
} catch {
  $known=@('NOT_DISPOSABLE_WINDOWS_CI','UNSAFE_CI_TEMP','REFERENCE_NOT_PINNED',
    'OFFICIAL_SDK_CHANGED','CANDIDATE_CHANGED','SOURCE_MIRROR_REFUSED','ROBUST_MIRROR_ANCHOR','ROBUST_MIRROR_VERIFY','ROBUST_MIRROR_SYNTAX',
    'OUTPUT_MIRROR_REFUSED','RECORDER_MIRROR_NOT_EXACT','STAGED_EXE_CHANGED',
    'STAGED_GIO_CHANGED','DUMMY_SECRET_SETUP_FAILED','FINITE_RTSP_COMPILE_FAILED',
    'FINITE_RTSP_NOT_READY','RECORDER_LIVE_GATE_NOT_PASSED','MP4_TOO_SMALL',
    'LIVE_MP4_DISCOVER_FAILED','LIVE_MP4_CAPS_INVALID','LIVE_MP4_DECODE_FAILED','LIVE_MP4_TOPOLOGY_COMPILE_FAILED','LIVE_MP4_TOPOLOGY_FAILED','LIVE_MP4_SOURCE_IDENTITY_FAILED',
    'ORIGINAL_BYTES_CHANGED','EARLY_STOP_MARKER','Recording graph qualification mismatch','Negotiated codec mismatch','Recorder log bound','Unexpected AppInfo route scans','Recording child not qualified','Recorder exit timeout','STAGED_GLIB_CHANGED','RECONNECT_FIRST_MP4','RECONNECT_BACKOFF','RECONNECT_SECOND_CHILD','RECONNECT_MP4_COVERAGE','RECONNECT_FIRST_HANDLE','RECONNECT_EXIT_TIME_UNAVAILABLE','RECONNECT_FIRST_EXIT_NONZERO','TCP_FAULT_WINDOW_INVALID','TCP_SERVER_STOP_TIMEOUT','TCP_SERVER_RESTART_FAILED','TCP_RECOVERY_MEDIA_GATE')
  $reason=if($_.Exception.Message -in $known){$_.Exception.Message}else{'BLOCKED'}
  # Numeric source line and bounded exception class only; no raw error text.
  $errorLine=[int]$_.InvocationInfo.ScriptLineNumber
  $errorKind=0
  if($_.Exception -is [IO.IOException]){$errorKind=1}
  elseif($_.Exception -is [Management.Automation.RuntimeException]){$errorKind=2}
  elseif($_.Exception -is [ArgumentException]){$errorKind=3}
  elseif($_.Exception -is [InvalidOperationException]){$errorKind=4}
  Write-Output "C545D_DEMAND_RECORDER_FAILURE_DETAIL,line=$errorLine,kind=$errorKind"
  Write-Output "C545D_RECORDER_LIVE_RTSP_FAIL,phase=$phase,reason=$reason,real_camera=0,host_modified=0"
  throw 'SANITIZED_CI_LOOPBACK_RECORD_TEST_FAILED'
 } finally {
  if($recordChild){$recordChild.Dispose()}
  if($firstChild){$firstChild.Dispose()}
  if($recordProcess){
    if(!$recordProcess.HasExited){
      # Only request the existing stop policy; never force a success or
      # delete a stage still in use. Hosted runner timeout owns failure cleanup.
      [IO.File]::WriteAllText($stop,'CI_GATE_FAILED_STOP_RECONNECT')
      if(!$recordProcess.WaitForExit(30000)){$owned=$false}
    }
    $recordProcess.Dispose()
  }
  if($stopJob){
    try {
      if($stopJob.State -eq 'Running'){Stop-Job -Job $stopJob -ErrorAction SilentlyContinue}
      [void](Receive-Job -Job $stopJob -ErrorAction SilentlyContinue)
      Remove-Job -Job $stopJob -Force -ErrorAction SilentlyContinue
    } catch {}
  }
  if($server){
    if(-not $server.HasExited){try{$server.Kill();[void]$server.WaitForExit(5000)}catch{}}
    $server.Dispose()
  }
  foreach($key in $prior.Keys){
    [Environment]::SetEnvironmentVariable($key,$prior[$key],'Process')
  }
  if($owned -and $stage -and (Test-Path -LiteralPath $stage)){
    $dir=Get-Item -LiteralPath $stage -Force
    $links=@(Get-ChildItem -LiteralPath $stage -Recurse -Force -ErrorAction Stop |
      Where-Object {($_.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0})
    if(-not $dir.PSIsContainer -or
       ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -or
       $links.Count -ne 0 -or
       -not [string]::Equals([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($stage)).TrimEnd('\'),
                            $temp,[StringComparison]::OrdinalIgnoreCase) -or
       [IO.Path]::GetFileName($stage) -notmatch '^c545d-ci-production-mirror-[a-f0-9]{32}$' -or
       [IO.File]::ReadAllText((Join-Path $stage '.c545d-ci-owned')) -cne
       'CI_MIRROR_ONLY_NOT_FOR_EXECUTION'){
      throw 'OWNED_STAGE_CLEANUP_REFUSED'
    }
    Remove-Item -LiteralPath $stage -Force -Recurse -ErrorAction Stop
    if(Test-Path -LiteralPath $stage){throw 'STAGE_CLEANUP_INCOMPLETE'}
  }
}
if($phase -cne 'PASS' -or $mp4Decoded -ne 1 -or $eosObserved -ne 1){
  throw 'INFLIGHT_RTSP_EOS_NOT_QUALIFIED'
}
Write-Output 'C545D_STOCK_ROBUST_TCP_PASS,stock_hashes=2,server_terminated=1,reconnect=1,two_mp4_decoded=1,owned_rollback=1,release_HOLD=1'
