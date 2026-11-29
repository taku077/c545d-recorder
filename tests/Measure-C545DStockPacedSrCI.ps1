#Requires -Version 5.1
<#
 CI-only stock matched robust resource/sync comparison for exact mirrored Record.ps1 and two finite
 localhost RTSP inputs. Does NOT touch a user's PC, camera, settings,
 installed GStreamer, active recording, or credentials.
 Source retains exact 3600s splitmux and original codec/clock/stop policy.
 This intentionally tests natural finite-RTSP source termination, NOT GUI
 Ctrl+C stop. Full EOS/reconnect/Win10 remains a separate gate.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$SdkRoot,
  [Parameter(Mandatory=$true)][string]$CandidateDll,
  [Parameter(Mandatory=$true)][string]$CandidateGlib,
  [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ExpectedGioSha256,
  [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ExpectedGlibSha256,
  [Parameter(Mandatory=$true)][ValidateSet(0,1)][int]$Robust,
  [Parameter(Mandatory=$true)][string]$ReferenceManifest,
  [switch]$CiSyncMarkers
)
$ErrorActionPreference='Stop'
$CiSyncMarkers=$true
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
$recordProcess=$null;$recordChild=$null;$moduleVerified=0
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
  $robustExpected=if($Robust){$expected.Replace($needle,$replacement)}else{$expected}
  $privateRecorder=Join-Path $stage 'Record.ps1'
  [IO.File]::WriteAllText($privateRecorder,$robustExpected,[Text.UTF8Encoding]::new($true))
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  $tokens=$null;$parseErrors=$null
  [void][Management.Automation.Language.Parser]::ParseFile($privateRecorder,[ref]$tokens,[ref]$parseErrors)
  if(@($parseErrors).Count){throw 'ROBUST_MIRROR_SYNTAX'}
  Write-Output "C545D_DUAL_ROBUST_MIRROR,robust=$Robust,exact_expected=1,only_mux_args=1,real_tapo=0"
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
  $sourceDefine=if($CiSyncMarkers){'/DC545D_CI_RTSP_SYNC'}else{'/DC545D_CI_RTSP_IDENTITY'}
  $args=@('/nologo','/W4','/MD','/O2','/TC',$sourceDefine,
    ('/I'+(Join-Path $inc 'gstreamer-1.0')),
    ('/I'+(Join-Path $inc 'glib-2.0')),
    ('/I'+(Join-Path $lib 'glib-2.0\include')),
    'tests/c545d_ci_paced_rtp_trace_server.c',('/Fe:'+$exe),
    '/link',('/LIBPATH:'+$lib),
    'gstrtspserver-1.0.lib','gstrtp-1.0.lib','gstvideo-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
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
  # Prepare the observer before launching the measured child.
        if(!('C545DCompareIO' -as [type])){
          Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class C545DCompareIO {
  [StructLayout(LayoutKind.Sequential)]
  public struct Counters { public ulong ReadOps, WriteOps, OtherOps, ReadBytes, WriteBytes, OtherBytes; }
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool GetProcessIoCounters(IntPtr handle, out Counters counts);
}
'@
        }
  $phase='RECORDER_LIVE'
  # The watchdog ONLY writes the existing GUI-style stop marker. It does
  # not send CTRL+C, kill a recording, or pretend to have tested GUI EOS.
  # If the finite RTSP source does not complete, the workflow timeout
  # eventually fails this disposable CI probe, not the user's recorder.
  $stopJob=Start-Job -ArgumentList $stage,$stop,$svrOut -ScriptBlock {
    param([string]$ownedStage,[string]$stopPath,[string]$serverStdout)
    if([IO.File]::ReadAllText((Join-Path $ownedStage '.c545d-ci-owned')) -cne
       'CI_MIRROR_ONLY_NOT_FOR_EXECUTION'){return 'ownership=0'}
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $bothMountedAt=-1
    while($watch.Elapsed.TotalSeconds -lt 95){
      $media=''
      if(Test-Path -LiteralPath $serverStdout){
        try {
          $fd=[IO.File]::Open($serverStdout,[IO.FileMode]::Open,
                 [IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
          try {
            $reader=[IO.StreamReader]::new($fd)
            $media=$reader.ReadToEnd()
          } finally {$fd.Dispose()}
        } catch [IO.IOException] {}
      }
      $wide=$media.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
      $tele=$media.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
      if($wide -and $tele -and $bothMountedAt -lt 0){
        $bothMountedAt=$watch.Elapsed.TotalSeconds
      }
      # Six seconds AFTER both actual RTSP sessions are constructed, record
      # the existing stop marker. This happens before the finite 22s source
      # stops, and is independent of MP4 buffering/delayed file writes.
      if($bothMountedAt -ge 0 -and
         ($watch.Elapsed.TotalSeconds-$bothMountedAt) -gt 6){
        [IO.File]::WriteAllText($stopPath,'CI_TWO_LOCAL_RTSP_MOUNTS_ACTIVE')
        return 'marker=1,two_mounts=1,real_camera=0'
      }
      if($watch.Elapsed.TotalSeconds -gt 55 -and $bothMountedAt -lt 0){
        [IO.File]::WriteAllText($stopPath,'CI_MOUNTS_NOT_READY_STOP_RECONNECT')
        return 'marker=1,two_mounts=0,real_camera=0'
      }
      Start-Sleep -Milliseconds 250
    }
    [IO.File]::WriteAllText($stopPath,'CI_MOUNT_WAIT_TIMEOUT')
    return 'marker=1,timed_out=1'
  }
  $traceDir=Join-Path $stage 'av-trace-plugins'
  New-Item -ItemType Directory -Path $traceDir | Out-Null
  $traceDll=Join-Path $traceDir 'gstc545dsynctrace.dll'
  $traceArgs=@('/nologo','/W4','/MD','/O2','/TC','/LD',
      ('/I'+(Join-Path $inc 'gstreamer-1.0')),('/I'+(Join-Path $inc 'glib-2.0')),('/I'+(Join-Path $lib 'glib-2.0\include')),
      'tests/c545d_sync_sr_trace_ci.c',('/Fo'+(Join-Path $traceDir 'av-trace.obj')),('/Fe:'+$traceDll),
      '/link',('/LIBPATH:'+$lib),'gstrtp-1.0.lib','gstvideo-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
  $compile=@(& cl.exe @traceArgs 2>&1)
  if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $traceDll)){throw 'SYNC_TRACE_BUILD'}
  $recorder=Join-Path $stage 'Record.ps1'
  $privateErr=Join-Path $stage 'record.stderr'
  $privateOut=Join-Path $stage 'record.stdout'
  # Stock same-SDK three-arm test proved clearing the inherited PS7 module
  # path before Start-Process fixes WinPS5.1 prelaunch. Scope the change to
  # this child launch only; keep the original mirrored Record.ps1 intact.
  $savedModulePath=[Environment]::GetEnvironmentVariable('PSModulePath','Process')
  try {
    [Environment]::SetEnvironmentVariable('PSModulePath',$null,'Process')
    $env:GST_PLUGIN_PATH_1_0=$traceDir
    $env:GST_TRACERS='c545dsynctrace'
  $recordProcess=Start-Process -FilePath $ps -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',('"' + $recorder + '"'),'-StopFile',('"' + $stop + '"')) -WorkingDirectory $stage -RedirectStandardOutput $privateOut -RedirectStandardError $privateErr -PassThru
  } finally {
    [Environment]::SetEnvironmentVariable('PSModulePath',$savedModulePath,'Process')
    $env:GST_PLUGIN_PATH_1_0=''
    Remove-Item Env:GST_TRACERS -ErrorAction SilentlyContinue
  }
  Write-Output 'C545D_DEMAND_RECORDER_MODULE_PATH,child_reset=1,parent_restored=1,source_unchanged=1'
  $expectedExe=Join-Path $bin 'gst-launch-1.0.exe'
  $timer=[Diagnostics.Stopwatch]::StartNew()
  $polls=0;$childSeen=0;$exeSeen=0;$graphSeen=0;$mountsSeen=0;$mountReadOk=0;$mountReadIo=0
  while(!$recordProcess.HasExited -and $timer.Elapsed.TotalSeconds -lt 85){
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
    if($recordCandidates.Count -eq 1){
      if($recordCandidates[0].CommandLine -notmatch '\bavdec_h264\b' -or
         $recordCandidates[0].CommandLine -notmatch '\bavenc_aac\b' -or
         $recordCandidates[0].CommandLine -notmatch '\bmax-size-time=3600000000000\b'){throw 'Recording graph qualification mismatch'}
      $hasRobust=$recordCandidates[0].CommandLine -match '\buse-robust-muxing=true\b'
      if([int]$hasRobust -ne $Robust){throw 'DUAL_ROBUST_ARGV'}
      if($Robust -and ($recordCandidates[0].CommandLine -notmatch 'reserved-max-duration=3600000000000' -or $recordCandidates[0].CommandLine -notmatch 'reserved-moov-update-period=1000000000')){throw 'DUAL_ROBUST_ARGV'}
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
      if($readyText.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0') -and
         $readyText.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')){
        $mountsSeen=1
        $verified=@(Assert-C545DDemandLoadedModulesCI -Child $recordChild -ExpectedExecutable $expectedExe -ExpectedBin $bin -GioSha256 $candidateSha -GlibSha256 $coreSha)
        if($verified.Count -ne 1 -or !$verified[0].StartsWith('C545D_DEMAND_LOADED_MODULES_PASS,')){throw 'Loaded module gate missing'}
        $moduleVerified=1
        Write-Output $verified[0]
        # External read-only census of the exact verified native child.
        $rowsResource=[Collections.Generic.List[object]]::new()
        $clock=[Diagnostics.Stopwatch]::StartNew()
        while(!$recordChild.HasExited -and $clock.Elapsed.TotalSeconds -lt 30){
          try{
            $recordChild.Refresh()
            $io=[C545DCompareIO+Counters]::new()
            if(![C545DCompareIO]::GetProcessIoCounters($recordChild.Handle,[ref]$io)){throw 'DUAL_RESOURCE_IO'}
            $r=[pscustomobject]@{ms=[long]$clock.ElapsedMilliseconds;cpu=[long]$recordChild.TotalProcessorTime.Ticks;private=[long]$recordChild.PrivateMemorySize64;ws=[long]$recordChild.WorkingSet64;handles=[long]$recordChild.HandleCount;write_bytes=[long]$io.WriteBytes;write_ops=[long]$io.WriteOps;read_bytes=[long]$io.ReadBytes;read_ops=[long]$io.ReadOps}
            if($recordChild.HasExited){break}
            $rowsResource.Add($r)
          }catch{
            if($recordChild.HasExited){break}
            throw
          }
          Start-Sleep -Milliseconds 1000
        }
        if(!$recordChild.HasExited -or $rowsResource.Count -lt 10 -or $rowsResource.Count -gt 31){throw 'DUAL_RESOURCE_COVERAGE'}
        for($i=0;$i -lt $rowsResource.Count;$i++){
          $r=$rowsResource[$i]
          if($r.private -le 0 -or $r.ws -le 0 -or $r.handles -le 0){throw 'DUAL_RESOURCE_RANGE'}
          if($i -gt 0){
            $prev=$rowsResource[$i-1]
            foreach($k in @('ms','cpu','write_bytes','write_ops','read_bytes','read_ops')){
              if($r.$k -lt $prev.$k){throw 'DUAL_RESOURCE_MONOTONIC'}
            }
          }
          Write-Output "C545D_DUAL_RESOURCE_POINT,robust=$Robust,index=$i,ms=$($r.ms),cpu100ns=$($r.cpu),private=$($r.private),ws=$($r.ws),handles=$($r.handles),write_bytes=$($r.write_bytes),write_ops=$($r.write_ops),read_bytes=$($r.read_bytes),read_ops=$($r.read_ops)"
        }
        $first=$rowsResource[0];$last=$rowsResource[$rowsResource.Count-1]
        $duration=$last.ms-$first.ms
        if($duration -lt 9000){throw 'DUAL_RESOURCE_COVERAGE'}
        $peak=($rowsResource|Measure-Object -Property private -Maximum).Maximum
        $peakHandles=($rowsResource|Measure-Object -Property handles -Maximum).Maximum
        Write-Output "C545D_DUAL_RESOURCE_SUMMARY,robust=$Robust,points=$($rowsResource.Count),elapsed_ms=$duration,cpu100ns=$($last.cpu-$first.cpu),private_delta=$($last.private-$first.private),private_peak=$([long]$peak),handles_delta=$($last.handles-$first.handles),handles_peak=$([long]$peakHandles),write_bytes=$($last.write_bytes-$first.write_bytes),write_ops=$($last.write_ops-$first.write_ops),read_bytes=$($last.read_bytes-$first.read_bytes),read_ops=$($last.read_ops-$first.read_ops)"
        break
      }
      $recordChild.Dispose();$recordChild=$null
    }
    Start-Sleep -Milliseconds 100
  }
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
  $phase='SR_TRACE'
  $srRows=@(& python tests/check_c545d_rtsp_sr_trace_ci.py $stage $svrOut $privateOut 2>&1)
  $srRc=$LASTEXITCODE
  $srRows|Where-Object {$_ -cmatch '^C545D_SR_(COVERAGE,track=[01],wire=\d+,callbacks=\d+,matched_reports=\d+,invalid=\d+,complete=[01]|MAPPING,track=[01],index=\d+,base_ns=\d+,base_delta_ns=-?\d+,mapping_delta_ns=-?\d+,applied_offset_ns=-?\d+|DIAGNOSTIC,complete=[01],media_qualification_implied=0,release_HOLD=1|DIAGNOSTIC_FAIL)$'}|Write-Output
  $srRows|Where-Object {$_ -cmatch '^C545D_SR_(OTHER,track=[01],rtp_info=\d+,inband=\d+,unknown=\d+|PACKET_HISTORY,track=[01],joined=\d+,input_min_ns=-?\d+,input_max_ns=-?\d+,residual_min_ns=-?\d+,residual_max_ns=-?\d+|WIRE_DELTA,track=[01],index=\d+,sr_rtp_delta=-?\d+,sr_ntp_delta_ns=-?\d+,sender_mapping_delta_ns=-?\d+)$'}|Write-Output
  Write-Output "C545D_SR_STATUS,complete=$([int]($srRc -eq 0))"
  $phase='AV_TRACE'
  $vr=@(& python tests/check_c545d_recorder_sync_trace_ci.py $stage $privateOut 2>&1)
  $vrc=$LASTEXITCODE
  $vr|Where-Object {$_ -cmatch '^C545D_SYNC_STAGE_(GROUP,stage=(rate_in|rate_out|mix_in|mix_out),group=\d+,frames=\d+,markers=\d+|MARKER,stage=(rate_in|rate_out|mix_in|mix_out),group=\d+,channel=[01],index=[012],running_ns=\d+,pts_ns=\d+,previous_ns=\d+|MAP,group=\d+,side=[012]|CAPTURE,points=7,marker_tracks=8,mapping_unique=[01],qualification_not_implied=1|FAIL)$'}|Write-Output
  $ar=@(& python tests/check_c545d_audio_sync_trace_ci.py $stage $privateOut 2>&1)
  $arc=$LASTEXITCODE
  $ar|Where-Object {$_ -cmatch '^C545D_AUDIO_STAGE_(GROUP,stage=(pcma_out|resample_in|resample_out|aac_in),buffers=\d+,rate=(8000|48000),markers=3|MARKER,stage=(pcma_out|resample_in|resample_out|aac_in),index=[012],running_ns=\d+|CAPTURE,stages=4,markers=12,qualification_not_implied=1|FAIL)$'}|Write-Output
  $traceQualified=[int]($vrc -eq 0 -and $arc -eq 0 -and $vr -ccontains 'C545D_SYNC_STAGE_CAPTURE,points=7,marker_tracks=8,mapping_unique=1,qualification_not_implied=1' -and $ar -ccontains 'C545D_AUDIO_STAGE_CAPTURE,stages=4,markers=12,qualification_not_implied=1')
  Write-Output "C545D_AV_TRACE_STATUS,robust=$Robust,qualified=$traceQualified"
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
  if($moduleVerified -ne 1){throw 'Recording child not qualified'}
  # The demand flag is inherited from the controller, not observed inside
  # the child. Zero route scans is a separate behavioral gate.
  $routeCount=[regex]::Matches($text+[Environment]::NewLine+[IO.File]::ReadAllText($privateErr),'C545D_ROUTE_SCAN,').Count
  if($routeCount -ne 0){throw 'Unexpected AppInfo route scans'}
  if($text -notmatch '(?m)^Decoder: avdec_h264\s*$' -or
     $text -notmatch '(?m)^Audio: stream1 only, AAC mono 48kHz 192kbps target via avenc_aac \(FFmpeg/libav\) \[synthetic MP4 check PASS\]\s*$'){throw 'Negotiated codec mismatch'}
  Write-Output 'C545D_DUAL_ROBUST_ENV,stock_hashes=2,requested_defer=0,route_scans=0,loaded_dual=1,avdec=1,avenc_aac=1,hour_config=1'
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
  $lastMp4Bytes=if($filesCount -gt 0){[long]$outFiles[0].Length}else{0}
  $srvStream=''
  if(Test-Path -LiteralPath $svrOut){
    $readFd=[IO.File]::Open($svrOut,[IO.FileMode]::Open,
                 [IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try {
      $streamReader=[IO.StreamReader]::new($readFd)
      $srvStream=$streamReader.ReadToEnd()
    } finally {$readFd.Dispose()}
  }
  $delayMode=$env:C545D_PACED_DELAY_MODE
  if($delayMode -cnotmatch '^[01]('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
  $teleRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
  Write-Output "C545D_RECORDER_LIVE_RTSP_STAGE,launch=$launchObserved,launch_count=$launches,returned=$returnObserved,source_stop_marker=$([int]$safeStop),stop_at_gst_return=$markerAtReturn,wide_rtsp_requested=$wideRequested,tele_rtsp_requested=$teleRequested,policy_stop=$policyStop,policy_reconnect=$reconnectAction,gst_exit=$nativeRc,eos_message=$eosObserved,mp4_count=$filesCount,first_mp4_bytes=$lastMp4Bytes,rtsp_error=$actualRtspError,record_exit_nonzero=$([int]($recordExit -ne 0)),real_camera=0"
  if($recordExit -ne 0 -or $launchObserved -ne 1 -or
     $launches -ne 1 -or -not $safeStop -or $markerAtReturn -ne 1 -or
     $wideRequested -ne 1 -or $teleRequested -ne 1 -or $policyStop -ne 1 -or
     $filesCount -ne 1 -or $actualRtspError -ne 0 -or $nativeRc -ne 0 -or $eosObserved -ne 1 -or $reconnectAction -ne 0){
    throw 'RECORDER_LIVE_GATE_NOT_PASSED'
  }
  $phase='MP4_VERIFY'
  foreach($key in $prior.Keys){if($key -match '^C545D_'){Remove-Item "Env:$key" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_REGISTRY=Join-Path $stage 'verify-registry.bin'
  $f=$outFiles[0]
  if($f.Length -lt 30000){throw 'MP4_TOO_SMALL'}
  $uri=([Uri]$f.FullName).AbsoluteUri
  $info=(& (Join-Path $sdkBin 'gst-discoverer-1.0.exe') -v $uri 2>&1 | Out-String)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DISCOVER_FAILED'}
  foreach($term in @('(?i)h\.?264|video/x-h264','(?i)aac|audio/mpeg',
      '(?i)width:\s*2560','(?i)height:\s*720',
      '(?i)(frame rate|framerate):\s*15/1',
      '(?i)(sample rate|rate):\s*48000',
      '(?i)channels:\s*1\b')){
    if($info -notmatch $term){throw 'LIVE_MP4_CAPS_INVALID'}
  }
  $dec=@('-q','filesrc',("location="+$f.FullName.Replace('\','/')),
      '!','qtdemux','name=d',
      'd.video_0','!','queue','!','h264parse','!','avdec_h264',
      '!','fakesink','sync=false',
      'd.audio_0','!','queue','!','aacparse','!','avdec_aac',
      '!','fakesink','sync=false')
  $decodeOutput=@(& (Join-Path $sdkBin 'gst-launch-1.0.exe') @dec 2>&1)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DECODE_FAILED'}
  $diag=@(& python tests/check_c545d_tcp_fragment_diagnostic_ci.py $sdkBin $stage $f.FullName 1 2>&1)
  $diagRc=$LASTEXITCODE
  $diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_(BOXES,role=1,layout_complete=[01],ftyp=\d+,moov=\d+,mdat=\d+,moof=\d+|CAPS,role=1,discover_status=[012],h264=[01],aac=[01],width=[01],height=[01],fps=[01],rate=[01],mono=[01]|DECODE,role=1,track=(video|audio),status=[012],aligned=[01],units=\d+|DIAGNOSTIC_COMPLETE,qualification_not_implied=1|DIAGNOSTIC_FAIL)$'}|Write-Output
  $v=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=video,status=0,aligned=1,units=\d+$'})
  $a=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=audio,status=0,aligned=1,units=\d+$'})
  if($diagRc -ne 0 -or $v.Count -ne 1 -or $a.Count -ne 1 -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_BOXES,role=1,layout_complete=1,ftyp=1,moov=1,mdat=1,moof=0' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_CAPS,role=1,discover_status=0,h264=1,aac=1,width=1,height=1,fps=1,rate=1,mono=1' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_DIAGNOSTIC_COMPLETE,qualification_not_implied=1'){throw 'DUAL_MEDIA_DIAGNOSTIC'}
  $video=[long]($v[0].Split('=')[-1]);$samples=[long]($a[0].Split('=')[-1])
  if($video -lt 320 -or $video -gt 350 -or $samples -lt 1020000 -or $samples -gt 1100000){throw 'DUAL_MEDIA_COVERAGE'}
  Write-Output "C545D_DUAL_ROBUST_MEDIA,robust=$Robust,frames=$video,samples=$samples,bytes=$($f.Length)"
  $mp4Decoded=1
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
  $topRows=@(& $topology $uri 2>&1)
  $topRc=$LASTEXITCODE
  if($topRc -ne 0 -or $topRows -cnotcontains 'C545D_MEDIA_TOPOLOGY,video=1,audio=1,other=0,qualified=1' -or
     @($topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1$'}).Count -ne 1){throw 'LIVE_MP4_TOPOLOGY_FAILED'}
  $topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY(,video=1,audio=1,other=0,qualified=1|_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1)$'}|Write-Output
  if($CiSyncMarkers){
    $phase='MP4_SYNC_VERIFY'
    # Different epochs: compare signed pairwise offsets and elapsed intervals.
    if($srvStream -match 'C545D_SYNC_SOURCE_(ERROR|ATTACH_FAIL)' -or
       [regex]::Matches($srvStream,'C545D_SYNC_SOURCE_EPOCH,tracks=3').Count -ne 1){throw 'SYNC_SOURCE_COVERAGE'}
    $sourceRows=@([regex]::Matches($srvStream,'(?m)^C545D_SYNC_SOURCE_MARKER,track=([012]),index=([012]),offset_ns=(\d+)\r?$'))
    if($sourceRows.Count -ne 9){throw 'SYNC_SOURCE_COVERAGE'}
    $fr=@(& python tests/check_c545d_frame_identity_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $frc=$LASTEXITCODE
    $fr|Where-Object {$_ -cmatch '^C545D_FRAME_(MATCH,track=[01],marker=[012],source_id=\d+,receiver_id=\d+,missing_first=[01],source_interval_ns=-?\d+,receiver_interval_ns=-?\d+,same_id_interval_error_ns=-?\d+|COVERAGE,track=[01],source=\d+,receiver=\d+,matched=\d+,invalid=\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL)$'}|Write-Output
    if($frc -ne 0 -or $fr -cnotcontains 'C545D_FRAME_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_FRAME_TRACE_COVERAGE'}
    $rr=@(& python tests/check_c545d_jitter_stage_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $rrc=$LASTEXITCODE
    $rr|Where-Object {$_ -cmatch '^C545D_RTP_(COVERAGE,track=[01],pay=\d+,jitter_in=\d+,jitter_out=\d+,depay_in=\d+,source_joined=\d+,receiver_joined=\d+|MEDIA_COVERAGE,track=[01],stage=(depay_out|decoder_in|decoder_out),matched=\d+,unique=[01]|MARKER,track=[01],index=[012],source_id=\d+,rtp_interval_ns=-?\d+,source_interval_ns=-?\d+,jitter_interval_ns=-?\d+,depay_interval_ns=-?\d+,decoded_interval_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL,reason=[a-z_]+)$'}|Write-Output
    $rr|Where-Object {$_ -cmatch '^C545D_JITTER_(MARKER,track=[01],index=[012],mode=\d+,input_valid=[01],input_field=(dts|pts),input_interval_error_ns=-?\d+,offset_ns=-?\d+,offset_delta_ns=-?\d+,output_interval_error_ns=-?\d+,residual_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1)$'}|Write-Output
    if($rrc -ne 0 -or $rr -cnotcontains 'C545D_RTP_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1' -or $rr -cnotcontains 'C545D_JITTER_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_RTP_TRACE_COVERAGE'}
    $source=@{};$target=@(2000000000L,5000000000L,9000000000L)
    foreach($row in $sourceRows){
      $track=[int]$row.Groups[1].Value;$idx=[int]$row.Groups[2].Value
      $key="$track,$idx";$t=[long]$row.Groups[3].Value
      if($source.ContainsKey($key) -or $t -lt $target[$idx] -or $t-$target[$idx] -gt 80000000){throw 'SYNC_SOURCE_COVERAGE'}
      $source[$key]=$t
      Write-Output "C545D_AV_SOURCE_ABSOLUTE,robust=$Robust,track=$track,index=$idx,offset_ns=$t"
    }
    $decoder=Join-Path $stage 'sync-marker.exe'
    $syncArgs=@('/nologo','/W4','/MD','/O2','/TC','/DC545D_SYNC_MAX_SECONDS=30',
      ('/I'+(Join-Path $inc 'gstreamer-1.0')),
      ('/I'+(Join-Path $inc 'glib-2.0')),
      ('/I'+(Join-Path $lib 'glib-2.0\include')),
      'tests/c545d_sync_marker_decode_ci.c',('/Fo'+(Join-Path $stage 'sync-marker.obj')),('/Fe:'+$decoder),
      '/link',('/LIBPATH:'+$lib),'gstapp-1.0.lib','gstrtp-1.0.lib','gstvideo-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
    $syncCompile=@(& cl.exe @syncArgs 2>&1)
    if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $decoder)){throw 'SYNC_DECODER_COMPILE'}
    $decodedRows=@(& $decoder $f.FullName 2>&1)
    $decodeRc=$LASTEXITCODE
    $safeRows=@($decodedRows|Where-Object {$_ -cmatch '^C545D_SYNC_(MARKER,index=[012],left_ns=\d+,right_ns=\d+,audio_ns=\d+|EXTRACT_FAIL)$'})
    $safeRows|Write-Output
    if($decodeRc -ne 0 -or $safeRows.Count -ne 3 -or $decodedRows.Count -ne 3){throw 'SYNC_DECODE_COVERAGE'}
    $output=@{}
    foreach($row in $safeRows){
      if($row -cnotmatch '^C545D_SYNC_MARKER,index=([012]),left_ns=(\d+),right_ns=(\d+),audio_ns=(\d+)$'){throw 'SYNC_DECODE_COVERAGE'}
      $idx=[int]$Matches[1]
      for($track=0;$track -lt 3;$track++){
        $key="$track,$idx"
        if($output.ContainsKey($key)){throw 'SYNC_DECODE_COVERAGE'}
        $output[$key]=[long]$Matches[$track+2]
      }
    }
    $maxSource=0L;$maxOutput=0L;$maxAdded=0L;$maxElapsed=0L
    for($idx=0;$idx -lt 3;$idx++){
      for($a=0;$a -lt 3;$a++){
        $ka="$a,$idx";$k0="$a,0"
        $elapsedError=($output[$ka]-$output[$k0])-($source[$ka]-$source[$k0])
        $maxElapsed=[Math]::Max($maxElapsed,[Math]::Abs([long]$elapsedError))
        for($b=$a+1;$b -lt 3;$b++){
          $kb="$b,$idx"
          $before=$source[$kb]-$source[$ka]
          $after=$output[$kb]-$output[$ka]
          $added=$after-$before
          $maxSource=[Math]::Max($maxSource,[Math]::Abs([long]$before))
          $maxOutput=[Math]::Max($maxOutput,[Math]::Abs([long]$after))
          $maxAdded=[Math]::Max($maxAdded,[Math]::Abs([long]$added))
          Write-Output "C545D_RTSP_SYNC_PAIR,index=$idx,a=$a,b=$b,source_ns=$before,recorded_ns=$after,added_ns=$added"
        }
      }
    }
    # Preliminary synthetic CI criteria only, not a production SLA.
    Write-Output "C545D_RTSP_SYNC_SUMMARY,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
    $syncQualified=[int]($maxSource -le 80000000 -and $maxOutput -le 100000000 -and $maxAdded -le 100000000 -and $maxElapsed -le 100000000)
    Write-Output "C545D_DUAL_ROBUST_SYNC,robust=$Robust,qualified=$syncQualified,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
  }else{
    # CI-only distinct source colors/tones; stock decoder verifies candidate output.
    $idRows=@(& python tests/check_c545d_recorded_source_identity_ci.py (Join-Path $sdkBin 'gst-launch-1.0.exe') $stage $f.FullName 2>&1)
    $idRc=$LASTEXITCODE
    $idRows|Where-Object {$_ -cmatch '^C545D_RTSP_SOURCE_IDENTITY(,left=[01],right=[01],audio=[01],sync_proven=0|_PASS,synthetic=1,real_tapo=0,release_HOLD=1|_FAIL)$'}|Write-Output
    if($idRc -ne 0 -or $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY,left=1,right=1,audio=1,sync_proven=0' -or
       $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY_PASS,synthetic=1,real_tapo=0,release_HOLD=1'){throw 'LIVE_MP4_SOURCE_IDENTITY_FAILED'}
  
  }
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  foreach($src in $snapshot.Keys){
    if((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash -cne $snapshot[$src]){
      throw 'ORIGINAL_BYTES_CHANGED'
    }
  }
  if($traceQualified -ne 1){throw 'SYNC_TRACE_COVERAGE'}
  $phase='PASS'
} catch {
  $known=@('NOT_DISPOSABLE_WINDOWS_CI','UNSAFE_CI_TEMP','REFERENCE_NOT_PINNED',
    'OFFICIAL_SDK_CHANGED','CANDIDATE_CHANGED','SOURCE_MIRROR_REFUSED',
    'OUTPUT_MIRROR_REFUSED','RECORDER_MIRROR_NOT_EXACT','STAGED_EXE_CHANGED',
    'STAGED_GIO_CHANGED','DUMMY_SECRET_SETUP_FAILED','FINITE_RTSP_COMPILE_FAILED',
    'FINITE_RTSP_NOT_READY','RECORDER_LIVE_GATE_NOT_PASSED','MP4_TOO_SMALL',
    'LIVE_MP4_DISCOVER_FAILED','LIVE_MP4_CAPS_INVALID','LIVE_MP4_DECODE_FAILED','LIVE_MP4_TOPOLOGY_COMPILE_FAILED','LIVE_MP4_TOPOLOGY_FAILED','LIVE_MP4_SOURCE_IDENTITY_FAILED','SYNC_SOURCE_COVERAGE','SYNC_DECODER_COMPILE','SYNC_DECODE_COVERAGE','SYNC_PROVISIONAL_THRESHOLD','SYNC_TRACE_BUILD','SYNC_TRACE_COVERAGE','SYNC_FRAME_TRACE_COVERAGE','SYNC_RTP_TRACE_COVERAGE',
    'ORIGINAL_BYTES_CHANGED','EARLY_STOP_MARKER','Recording graph qualification mismatch','Negotiated codec mismatch','Recorder log bound','Unexpected AppInfo route scans','Recording child not qualified','Recorder exit timeout','STAGED_GLIB_CHANGED')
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
Write-Output "C545D_AV_DIAGNOSTIC_CAPTURE_PASS,robust=$Robust,sync_qualified=$syncQualified,trace=1,stock=1,real_tapo=0,release_HOLD=1"
){throw 'PACED_DELAY_MODE'}
  $delays=@([regex]::Matches($srvStream,'(?m)^C545D_PACED_DELAY,mode=([01]),index=(\d+),elapsed_us=(\d+)\r?('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
  $teleRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
  Write-Output "C545D_RECORDER_LIVE_RTSP_STAGE,launch=$launchObserved,launch_count=$launches,returned=$returnObserved,source_stop_marker=$([int]$safeStop),stop_at_gst_return=$markerAtReturn,wide_rtsp_requested=$wideRequested,tele_rtsp_requested=$teleRequested,policy_stop=$policyStop,policy_reconnect=$reconnectAction,gst_exit=$nativeRc,eos_message=$eosObserved,mp4_count=$filesCount,first_mp4_bytes=$lastMp4Bytes,rtsp_error=$actualRtspError,record_exit_nonzero=$([int]($recordExit -ne 0)),real_camera=0"
  if($recordExit -ne 0 -or $launchObserved -ne 1 -or
     $launches -ne 1 -or -not $safeStop -or $markerAtReturn -ne 1 -or
     $wideRequested -ne 1 -or $teleRequested -ne 1 -or $policyStop -ne 1 -or
     $filesCount -ne 1 -or $actualRtspError -ne 0 -or $nativeRc -ne 0 -or $eosObserved -ne 1 -or $reconnectAction -ne 0){
    throw 'RECORDER_LIVE_GATE_NOT_PASSED'
  }
  $phase='MP4_VERIFY'
  foreach($key in $prior.Keys){if($key -match '^C545D_'){Remove-Item "Env:$key" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_REGISTRY=Join-Path $stage 'verify-registry.bin'
  $f=$outFiles[0]
  if($f.Length -lt 30000){throw 'MP4_TOO_SMALL'}
  $uri=([Uri]$f.FullName).AbsoluteUri
  $info=(& (Join-Path $sdkBin 'gst-discoverer-1.0.exe') -v $uri 2>&1 | Out-String)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DISCOVER_FAILED'}
  foreach($term in @('(?i)h\.?264|video/x-h264','(?i)aac|audio/mpeg',
      '(?i)width:\s*2560','(?i)height:\s*720',
      '(?i)(frame rate|framerate):\s*15/1',
      '(?i)(sample rate|rate):\s*48000',
      '(?i)channels:\s*1\b')){
    if($info -notmatch $term){throw 'LIVE_MP4_CAPS_INVALID'}
  }
  $dec=@('-q','filesrc',("location="+$f.FullName.Replace('\','/')),
      '!','qtdemux','name=d',
      'd.video_0','!','queue','!','h264parse','!','avdec_h264',
      '!','fakesink','sync=false',
      'd.audio_0','!','queue','!','aacparse','!','avdec_aac',
      '!','fakesink','sync=false')
  $decodeOutput=@(& (Join-Path $sdkBin 'gst-launch-1.0.exe') @dec 2>&1)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DECODE_FAILED'}
  $diag=@(& python tests/check_c545d_tcp_fragment_diagnostic_ci.py $sdkBin $stage $f.FullName 1 2>&1)
  $diagRc=$LASTEXITCODE
  $diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_(BOXES,role=1,layout_complete=[01],ftyp=\d+,moov=\d+,mdat=\d+,moof=\d+|CAPS,role=1,discover_status=[012],h264=[01],aac=[01],width=[01],height=[01],fps=[01],rate=[01],mono=[01]|DECODE,role=1,track=(video|audio),status=[012],aligned=[01],units=\d+|DIAGNOSTIC_COMPLETE,qualification_not_implied=1|DIAGNOSTIC_FAIL)$'}|Write-Output
  $v=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=video,status=0,aligned=1,units=\d+$'})
  $a=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=audio,status=0,aligned=1,units=\d+$'})
  if($diagRc -ne 0 -or $v.Count -ne 1 -or $a.Count -ne 1 -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_BOXES,role=1,layout_complete=1,ftyp=1,moov=1,mdat=1,moof=0' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_CAPS,role=1,discover_status=0,h264=1,aac=1,width=1,height=1,fps=1,rate=1,mono=1' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_DIAGNOSTIC_COMPLETE,qualification_not_implied=1'){throw 'DUAL_MEDIA_DIAGNOSTIC'}
  $video=[long]($v[0].Split('=')[-1]);$samples=[long]($a[0].Split('=')[-1])
  if($video -lt 320 -or $video -gt 350 -or $samples -lt 1020000 -or $samples -gt 1100000){throw 'DUAL_MEDIA_COVERAGE'}
  Write-Output "C545D_DUAL_ROBUST_MEDIA,robust=$Robust,frames=$video,samples=$samples,bytes=$($f.Length)"
  $mp4Decoded=1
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
  $topRows=@(& $topology $uri 2>&1)
  $topRc=$LASTEXITCODE
  if($topRc -ne 0 -or $topRows -cnotcontains 'C545D_MEDIA_TOPOLOGY,video=1,audio=1,other=0,qualified=1' -or
     @($topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1$'}).Count -ne 1){throw 'LIVE_MP4_TOPOLOGY_FAILED'}
  $topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY(,video=1,audio=1,other=0,qualified=1|_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1)$'}|Write-Output
  if($CiSyncMarkers){
    $phase='MP4_SYNC_VERIFY'
    # Different epochs: compare signed pairwise offsets and elapsed intervals.
    if($srvStream -match 'C545D_SYNC_SOURCE_(ERROR|ATTACH_FAIL)' -or
       [regex]::Matches($srvStream,'C545D_SYNC_SOURCE_EPOCH,tracks=3').Count -ne 1){throw 'SYNC_SOURCE_COVERAGE'}
    $sourceRows=@([regex]::Matches($srvStream,'(?m)^C545D_SYNC_SOURCE_MARKER,track=([012]),index=([012]),offset_ns=(\d+)\r?$'))
    if($sourceRows.Count -ne 9){throw 'SYNC_SOURCE_COVERAGE'}
    $fr=@(& python tests/check_c545d_frame_identity_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $frc=$LASTEXITCODE
    $fr|Where-Object {$_ -cmatch '^C545D_FRAME_(MATCH,track=[01],marker=[012],source_id=\d+,receiver_id=\d+,missing_first=[01],source_interval_ns=-?\d+,receiver_interval_ns=-?\d+,same_id_interval_error_ns=-?\d+|COVERAGE,track=[01],source=\d+,receiver=\d+,matched=\d+,invalid=\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL)$'}|Write-Output
    if($frc -ne 0 -or $fr -cnotcontains 'C545D_FRAME_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_FRAME_TRACE_COVERAGE'}
    $rr=@(& python tests/check_c545d_jitter_stage_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $rrc=$LASTEXITCODE
    $rr|Where-Object {$_ -cmatch '^C545D_RTP_(COVERAGE,track=[01],pay=\d+,jitter_in=\d+,jitter_out=\d+,depay_in=\d+,source_joined=\d+,receiver_joined=\d+|MEDIA_COVERAGE,track=[01],stage=(depay_out|decoder_in|decoder_out),matched=\d+,unique=[01]|MARKER,track=[01],index=[012],source_id=\d+,rtp_interval_ns=-?\d+,source_interval_ns=-?\d+,jitter_interval_ns=-?\d+,depay_interval_ns=-?\d+,decoded_interval_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL,reason=[a-z_]+)$'}|Write-Output
    $rr|Where-Object {$_ -cmatch '^C545D_JITTER_(MARKER,track=[01],index=[012],mode=\d+,input_valid=[01],input_field=(dts|pts),input_interval_error_ns=-?\d+,offset_ns=-?\d+,offset_delta_ns=-?\d+,output_interval_error_ns=-?\d+,residual_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1)$'}|Write-Output
    if($rrc -ne 0 -or $rr -cnotcontains 'C545D_RTP_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1' -or $rr -cnotcontains 'C545D_JITTER_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_RTP_TRACE_COVERAGE'}
    $source=@{};$target=@(2000000000L,5000000000L,9000000000L)
    foreach($row in $sourceRows){
      $track=[int]$row.Groups[1].Value;$idx=[int]$row.Groups[2].Value
      $key="$track,$idx";$t=[long]$row.Groups[3].Value
      if($source.ContainsKey($key) -or $t -lt $target[$idx] -or $t-$target[$idx] -gt 80000000){throw 'SYNC_SOURCE_COVERAGE'}
      $source[$key]=$t
      Write-Output "C545D_AV_SOURCE_ABSOLUTE,robust=$Robust,track=$track,index=$idx,offset_ns=$t"
    }
    $decoder=Join-Path $stage 'sync-marker.exe'
    $syncArgs=@('/nologo','/W4','/MD','/O2','/TC','/DC545D_SYNC_MAX_SECONDS=30',
      ('/I'+(Join-Path $inc 'gstreamer-1.0')),
      ('/I'+(Join-Path $inc 'glib-2.0')),
      ('/I'+(Join-Path $lib 'glib-2.0\include')),
      'tests/c545d_sync_marker_decode_ci.c',('/Fo'+(Join-Path $stage 'sync-marker.obj')),('/Fe:'+$decoder),
      '/link',('/LIBPATH:'+$lib),'gstapp-1.0.lib','gstrtp-1.0.lib','gstvideo-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
    $syncCompile=@(& cl.exe @syncArgs 2>&1)
    if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $decoder)){throw 'SYNC_DECODER_COMPILE'}
    $decodedRows=@(& $decoder $f.FullName 2>&1)
    $decodeRc=$LASTEXITCODE
    $safeRows=@($decodedRows|Where-Object {$_ -cmatch '^C545D_SYNC_(MARKER,index=[012],left_ns=\d+,right_ns=\d+,audio_ns=\d+|EXTRACT_FAIL)$'})
    $safeRows|Write-Output
    if($decodeRc -ne 0 -or $safeRows.Count -ne 3 -or $decodedRows.Count -ne 3){throw 'SYNC_DECODE_COVERAGE'}
    $output=@{}
    foreach($row in $safeRows){
      if($row -cnotmatch '^C545D_SYNC_MARKER,index=([012]),left_ns=(\d+),right_ns=(\d+),audio_ns=(\d+)$'){throw 'SYNC_DECODE_COVERAGE'}
      $idx=[int]$Matches[1]
      for($track=0;$track -lt 3;$track++){
        $key="$track,$idx"
        if($output.ContainsKey($key)){throw 'SYNC_DECODE_COVERAGE'}
        $output[$key]=[long]$Matches[$track+2]
      }
    }
    $maxSource=0L;$maxOutput=0L;$maxAdded=0L;$maxElapsed=0L
    for($idx=0;$idx -lt 3;$idx++){
      for($a=0;$a -lt 3;$a++){
        $ka="$a,$idx";$k0="$a,0"
        $elapsedError=($output[$ka]-$output[$k0])-($source[$ka]-$source[$k0])
        $maxElapsed=[Math]::Max($maxElapsed,[Math]::Abs([long]$elapsedError))
        for($b=$a+1;$b -lt 3;$b++){
          $kb="$b,$idx"
          $before=$source[$kb]-$source[$ka]
          $after=$output[$kb]-$output[$ka]
          $added=$after-$before
          $maxSource=[Math]::Max($maxSource,[Math]::Abs([long]$before))
          $maxOutput=[Math]::Max($maxOutput,[Math]::Abs([long]$after))
          $maxAdded=[Math]::Max($maxAdded,[Math]::Abs([long]$added))
          Write-Output "C545D_RTSP_SYNC_PAIR,index=$idx,a=$a,b=$b,source_ns=$before,recorded_ns=$after,added_ns=$added"
        }
      }
    }
    # Preliminary synthetic CI criteria only, not a production SLA.
    Write-Output "C545D_RTSP_SYNC_SUMMARY,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
    $syncQualified=[int]($maxSource -le 80000000 -and $maxOutput -le 100000000 -and $maxAdded -le 100000000 -and $maxElapsed -le 100000000)
    Write-Output "C545D_DUAL_ROBUST_SYNC,robust=$Robust,qualified=$syncQualified,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
  }else{
    # CI-only distinct source colors/tones; stock decoder verifies candidate output.
    $idRows=@(& python tests/check_c545d_recorded_source_identity_ci.py (Join-Path $sdkBin 'gst-launch-1.0.exe') $stage $f.FullName 2>&1)
    $idRc=$LASTEXITCODE
    $idRows|Where-Object {$_ -cmatch '^C545D_RTSP_SOURCE_IDENTITY(,left=[01],right=[01],audio=[01],sync_proven=0|_PASS,synthetic=1,real_tapo=0,release_HOLD=1|_FAIL)$'}|Write-Output
    if($idRc -ne 0 -or $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY,left=1,right=1,audio=1,sync_proven=0' -or
       $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY_PASS,synthetic=1,real_tapo=0,release_HOLD=1'){throw 'LIVE_MP4_SOURCE_IDENTITY_FAILED'}
  
  }
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  foreach($src in $snapshot.Keys){
    if((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash -cne $snapshot[$src]){
      throw 'ORIGINAL_BYTES_CHANGED'
    }
  }
  if($traceQualified -ne 1){throw 'SYNC_TRACE_COVERAGE'}
  $phase='PASS'
} catch {
  $known=@('NOT_DISPOSABLE_WINDOWS_CI','UNSAFE_CI_TEMP','REFERENCE_NOT_PINNED',
    'OFFICIAL_SDK_CHANGED','CANDIDATE_CHANGED','SOURCE_MIRROR_REFUSED',
    'OUTPUT_MIRROR_REFUSED','RECORDER_MIRROR_NOT_EXACT','STAGED_EXE_CHANGED',
    'STAGED_GIO_CHANGED','DUMMY_SECRET_SETUP_FAILED','FINITE_RTSP_COMPILE_FAILED',
    'FINITE_RTSP_NOT_READY','RECORDER_LIVE_GATE_NOT_PASSED','MP4_TOO_SMALL',
    'LIVE_MP4_DISCOVER_FAILED','LIVE_MP4_CAPS_INVALID','LIVE_MP4_DECODE_FAILED','LIVE_MP4_TOPOLOGY_COMPILE_FAILED','LIVE_MP4_TOPOLOGY_FAILED','LIVE_MP4_SOURCE_IDENTITY_FAILED','SYNC_SOURCE_COVERAGE','SYNC_DECODER_COMPILE','SYNC_DECODE_COVERAGE','SYNC_PROVISIONAL_THRESHOLD','SYNC_TRACE_BUILD','SYNC_TRACE_COVERAGE','SYNC_FRAME_TRACE_COVERAGE','SYNC_RTP_TRACE_COVERAGE',
    'ORIGINAL_BYTES_CHANGED','EARLY_STOP_MARKER','Recording graph qualification mismatch','Negotiated codec mismatch','Recorder log bound','Unexpected AppInfo route scans','Recording child not qualified','Recorder exit timeout','STAGED_GLIB_CHANGED')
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
Write-Output "C545D_AV_DIAGNOSTIC_CAPTURE_PASS,robust=$Robust,sync_qualified=$syncQualified,trace=1,stock=1,real_tapo=0,release_HOLD=1"
))
  if($delays.Count -lt 20 -or $delays.Count -gt 60){throw 'PACED_DELAY_COVERAGE'}
  $elapsed=[Collections.Generic.List[long]]::new()
  for($k=0;$k -lt $delays.Count;$k++){
    $d=$delays[$k]
    if($d.Groups[1].Value -cne $delayMode -or [int]$d.Groups[2].Value -ne 4*$k){throw 'PACED_DELAY_COVERAGE'}
    $v=[long]$d.Groups[3].Value
    if(($delayMode -eq '1' -and ($v -lt 35000 -or $v -gt 250000)) -or ($delayMode -eq '0' -and $v -gt 250000)){throw 'PACED_DELAY_COVERAGE'}
    $elapsed.Add($v)
  }
  $stat=$elapsed|Measure-Object -Minimum -Maximum -Sum
  Write-Output "C545D_PACED_DELAY_SUMMARY,mode=$delayMode,count=$($elapsed.Count),min_us=$([long]$stat.Minimum),max_us=$([long]$stat.Maximum),total_us=$([long]$stat.Sum)"
  $wideRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream1,real_camera=0')
  $teleRequested=[int]$srvStream.Contains('C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=stream6,real_camera=0')
  Write-Output "C545D_RECORDER_LIVE_RTSP_STAGE,launch=$launchObserved,launch_count=$launches,returned=$returnObserved,source_stop_marker=$([int]$safeStop),stop_at_gst_return=$markerAtReturn,wide_rtsp_requested=$wideRequested,tele_rtsp_requested=$teleRequested,policy_stop=$policyStop,policy_reconnect=$reconnectAction,gst_exit=$nativeRc,eos_message=$eosObserved,mp4_count=$filesCount,first_mp4_bytes=$lastMp4Bytes,rtsp_error=$actualRtspError,record_exit_nonzero=$([int]($recordExit -ne 0)),real_camera=0"
  if($recordExit -ne 0 -or $launchObserved -ne 1 -or
     $launches -ne 1 -or -not $safeStop -or $markerAtReturn -ne 1 -or
     $wideRequested -ne 1 -or $teleRequested -ne 1 -or $policyStop -ne 1 -or
     $filesCount -ne 1 -or $actualRtspError -ne 0 -or $nativeRc -ne 0 -or $eosObserved -ne 1 -or $reconnectAction -ne 0){
    throw 'RECORDER_LIVE_GATE_NOT_PASSED'
  }
  $phase='MP4_VERIFY'
  foreach($key in $prior.Keys){if($key -match '^C545D_'){Remove-Item "Env:$key" -ErrorAction SilentlyContinue}}
  $env:PATH="$sdkBin;$($prior['PATH'])"
  $env:GST_REGISTRY=Join-Path $stage 'verify-registry.bin'
  $f=$outFiles[0]
  if($f.Length -lt 30000){throw 'MP4_TOO_SMALL'}
  $uri=([Uri]$f.FullName).AbsoluteUri
  $info=(& (Join-Path $sdkBin 'gst-discoverer-1.0.exe') -v $uri 2>&1 | Out-String)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DISCOVER_FAILED'}
  foreach($term in @('(?i)h\.?264|video/x-h264','(?i)aac|audio/mpeg',
      '(?i)width:\s*2560','(?i)height:\s*720',
      '(?i)(frame rate|framerate):\s*15/1',
      '(?i)(sample rate|rate):\s*48000',
      '(?i)channels:\s*1\b')){
    if($info -notmatch $term){throw 'LIVE_MP4_CAPS_INVALID'}
  }
  $dec=@('-q','filesrc',("location="+$f.FullName.Replace('\','/')),
      '!','qtdemux','name=d',
      'd.video_0','!','queue','!','h264parse','!','avdec_h264',
      '!','fakesink','sync=false',
      'd.audio_0','!','queue','!','aacparse','!','avdec_aac',
      '!','fakesink','sync=false')
  $decodeOutput=@(& (Join-Path $sdkBin 'gst-launch-1.0.exe') @dec 2>&1)
  if($LASTEXITCODE -ne 0){throw 'LIVE_MP4_DECODE_FAILED'}
  $diag=@(& python tests/check_c545d_tcp_fragment_diagnostic_ci.py $sdkBin $stage $f.FullName 1 2>&1)
  $diagRc=$LASTEXITCODE
  $diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_(BOXES,role=1,layout_complete=[01],ftyp=\d+,moov=\d+,mdat=\d+,moof=\d+|CAPS,role=1,discover_status=[012],h264=[01],aac=[01],width=[01],height=[01],fps=[01],rate=[01],mono=[01]|DECODE,role=1,track=(video|audio),status=[012],aligned=[01],units=\d+|DIAGNOSTIC_COMPLETE,qualification_not_implied=1|DIAGNOSTIC_FAIL)$'}|Write-Output
  $v=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=video,status=0,aligned=1,units=\d+$'})
  $a=@($diag|Where-Object {$_ -cmatch '^C545D_TCP_FRAGMENT_DECODE,role=1,track=audio,status=0,aligned=1,units=\d+$'})
  if($diagRc -ne 0 -or $v.Count -ne 1 -or $a.Count -ne 1 -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_BOXES,role=1,layout_complete=1,ftyp=1,moov=1,mdat=1,moof=0' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_CAPS,role=1,discover_status=0,h264=1,aac=1,width=1,height=1,fps=1,rate=1,mono=1' -or $diag -cnotcontains 'C545D_TCP_FRAGMENT_DIAGNOSTIC_COMPLETE,qualification_not_implied=1'){throw 'DUAL_MEDIA_DIAGNOSTIC'}
  $video=[long]($v[0].Split('=')[-1]);$samples=[long]($a[0].Split('=')[-1])
  if($video -lt 320 -or $video -gt 350 -or $samples -lt 1020000 -or $samples -gt 1100000){throw 'DUAL_MEDIA_COVERAGE'}
  Write-Output "C545D_DUAL_ROBUST_MEDIA,robust=$Robust,frames=$video,samples=$samples,bytes=$($f.Length)"
  $mp4Decoded=1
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
  $topRows=@(& $topology $uri 2>&1)
  $topRc=$LASTEXITCODE
  if($topRc -ne 0 -or $topRows -cnotcontains 'C545D_MEDIA_TOPOLOGY,video=1,audio=1,other=0,qualified=1' -or
     @($topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1$'}).Count -ne 1){throw 'LIVE_MP4_TOPOLOGY_FAILED'}
  $topRows|Where-Object {$_ -cmatch '^C545D_MEDIA_TOPOLOGY(,video=1,audio=1,other=0,qualified=1|_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=[1-9]\d*,seekable=1)$'}|Write-Output
  if($CiSyncMarkers){
    $phase='MP4_SYNC_VERIFY'
    # Different epochs: compare signed pairwise offsets and elapsed intervals.
    if($srvStream -match 'C545D_SYNC_SOURCE_(ERROR|ATTACH_FAIL)' -or
       [regex]::Matches($srvStream,'C545D_SYNC_SOURCE_EPOCH,tracks=3').Count -ne 1){throw 'SYNC_SOURCE_COVERAGE'}
    $sourceRows=@([regex]::Matches($srvStream,'(?m)^C545D_SYNC_SOURCE_MARKER,track=([012]),index=([012]),offset_ns=(\d+)\r?$'))
    if($sourceRows.Count -ne 9){throw 'SYNC_SOURCE_COVERAGE'}
    $fr=@(& python tests/check_c545d_frame_identity_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $frc=$LASTEXITCODE
    $fr|Where-Object {$_ -cmatch '^C545D_FRAME_(MATCH,track=[01],marker=[012],source_id=\d+,receiver_id=\d+,missing_first=[01],source_interval_ns=-?\d+,receiver_interval_ns=-?\d+,same_id_interval_error_ns=-?\d+|COVERAGE,track=[01],source=\d+,receiver=\d+,matched=\d+,invalid=\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL)$'}|Write-Output
    if($frc -ne 0 -or $fr -cnotcontains 'C545D_FRAME_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_FRAME_TRACE_COVERAGE'}
    $rr=@(& python tests/check_c545d_jitter_stage_trace_ci.py $stage $svrOut $privateOut 2>&1)
    $rrc=$LASTEXITCODE
    $rr|Where-Object {$_ -cmatch '^C545D_RTP_(COVERAGE,track=[01],pay=\d+,jitter_in=\d+,jitter_out=\d+,depay_in=\d+,source_joined=\d+,receiver_joined=\d+|MEDIA_COVERAGE,track=[01],stage=(depay_out|decoder_in|decoder_out),matched=\d+,unique=[01]|MARKER,track=[01],index=[012],source_id=\d+,rtp_interval_ns=-?\d+,source_interval_ns=-?\d+,jitter_interval_ns=-?\d+,depay_interval_ns=-?\d+,decoded_interval_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1|TRACE_FAIL,reason=[a-z_]+)$'}|Write-Output
    $rr|Where-Object {$_ -cmatch '^C545D_JITTER_(MARKER,track=[01],index=[012],mode=\d+,input_valid=[01],input_field=(dts|pts),input_interval_error_ns=-?\d+,offset_ns=-?\d+,offset_delta_ns=-?\d+,output_interval_error_ns=-?\d+,residual_ns=-?\d+|TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1)$'}|Write-Output
    if($rrc -ne 0 -or $rr -cnotcontains 'C545D_RTP_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1' -or $rr -cnotcontains 'C545D_JITTER_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1'){throw 'SYNC_RTP_TRACE_COVERAGE'}
    $source=@{};$target=@(2000000000L,5000000000L,9000000000L)
    foreach($row in $sourceRows){
      $track=[int]$row.Groups[1].Value;$idx=[int]$row.Groups[2].Value
      $key="$track,$idx";$t=[long]$row.Groups[3].Value
      if($source.ContainsKey($key) -or $t -lt $target[$idx] -or $t-$target[$idx] -gt 80000000){throw 'SYNC_SOURCE_COVERAGE'}
      $source[$key]=$t
      Write-Output "C545D_AV_SOURCE_ABSOLUTE,robust=$Robust,track=$track,index=$idx,offset_ns=$t"
    }
    $decoder=Join-Path $stage 'sync-marker.exe'
    $syncArgs=@('/nologo','/W4','/MD','/O2','/TC','/DC545D_SYNC_MAX_SECONDS=30',
      ('/I'+(Join-Path $inc 'gstreamer-1.0')),
      ('/I'+(Join-Path $inc 'glib-2.0')),
      ('/I'+(Join-Path $lib 'glib-2.0\include')),
      'tests/c545d_sync_marker_decode_ci.c',('/Fo'+(Join-Path $stage 'sync-marker.obj')),('/Fe:'+$decoder),
      '/link',('/LIBPATH:'+$lib),'gstapp-1.0.lib','gstrtp-1.0.lib','gstvideo-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
    $syncCompile=@(& cl.exe @syncArgs 2>&1)
    if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $decoder)){throw 'SYNC_DECODER_COMPILE'}
    $decodedRows=@(& $decoder $f.FullName 2>&1)
    $decodeRc=$LASTEXITCODE
    $safeRows=@($decodedRows|Where-Object {$_ -cmatch '^C545D_SYNC_(MARKER,index=[012],left_ns=\d+,right_ns=\d+,audio_ns=\d+|EXTRACT_FAIL)$'})
    $safeRows|Write-Output
    if($decodeRc -ne 0 -or $safeRows.Count -ne 3 -or $decodedRows.Count -ne 3){throw 'SYNC_DECODE_COVERAGE'}
    $output=@{}
    foreach($row in $safeRows){
      if($row -cnotmatch '^C545D_SYNC_MARKER,index=([012]),left_ns=(\d+),right_ns=(\d+),audio_ns=(\d+)$'){throw 'SYNC_DECODE_COVERAGE'}
      $idx=[int]$Matches[1]
      for($track=0;$track -lt 3;$track++){
        $key="$track,$idx"
        if($output.ContainsKey($key)){throw 'SYNC_DECODE_COVERAGE'}
        $output[$key]=[long]$Matches[$track+2]
      }
    }
    $maxSource=0L;$maxOutput=0L;$maxAdded=0L;$maxElapsed=0L
    for($idx=0;$idx -lt 3;$idx++){
      for($a=0;$a -lt 3;$a++){
        $ka="$a,$idx";$k0="$a,0"
        $elapsedError=($output[$ka]-$output[$k0])-($source[$ka]-$source[$k0])
        $maxElapsed=[Math]::Max($maxElapsed,[Math]::Abs([long]$elapsedError))
        for($b=$a+1;$b -lt 3;$b++){
          $kb="$b,$idx"
          $before=$source[$kb]-$source[$ka]
          $after=$output[$kb]-$output[$ka]
          $added=$after-$before
          $maxSource=[Math]::Max($maxSource,[Math]::Abs([long]$before))
          $maxOutput=[Math]::Max($maxOutput,[Math]::Abs([long]$after))
          $maxAdded=[Math]::Max($maxAdded,[Math]::Abs([long]$added))
          Write-Output "C545D_RTSP_SYNC_PAIR,index=$idx,a=$a,b=$b,source_ns=$before,recorded_ns=$after,added_ns=$added"
        }
      }
    }
    # Preliminary synthetic CI criteria only, not a production SLA.
    Write-Output "C545D_RTSP_SYNC_SUMMARY,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
    $syncQualified=[int]($maxSource -le 80000000 -and $maxOutput -le 100000000 -and $maxAdded -le 100000000 -and $maxElapsed -le 100000000)
    Write-Output "C545D_DUAL_ROBUST_SYNC,robust=$Robust,qualified=$syncQualified,source_max_ns=$maxSource,recorded_max_ns=$maxOutput,added_max_ns=$maxAdded,elapsed_error_max_ns=$maxElapsed,markers=9"
  }else{
    # CI-only distinct source colors/tones; stock decoder verifies candidate output.
    $idRows=@(& python tests/check_c545d_recorded_source_identity_ci.py (Join-Path $sdkBin 'gst-launch-1.0.exe') $stage $f.FullName 2>&1)
    $idRc=$LASTEXITCODE
    $idRows|Where-Object {$_ -cmatch '^C545D_RTSP_SOURCE_IDENTITY(,left=[01],right=[01],audio=[01],sync_proven=0|_PASS,synthetic=1,real_tapo=0,release_HOLD=1|_FAIL)$'}|Write-Output
    if($idRc -ne 0 -or $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY,left=1,right=1,audio=1,sync_proven=0' -or
       $idRows -cnotcontains 'C545D_RTSP_SOURCE_IDENTITY_PASS,synthetic=1,real_tapo=0,release_HOLD=1'){throw 'LIVE_MP4_SOURCE_IDENTITY_FAILED'}
  
  }
  if([IO.File]::ReadAllText($privateRecorder) -cne $robustExpected){throw 'ROBUST_MIRROR_VERIFY'}
  foreach($src in $snapshot.Keys){
    if((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash -cne $snapshot[$src]){
      throw 'ORIGINAL_BYTES_CHANGED'
    }
  }
  if($traceQualified -ne 1){throw 'SYNC_TRACE_COVERAGE'}
  $phase='PASS'
} catch {
  $known=@('NOT_DISPOSABLE_WINDOWS_CI','UNSAFE_CI_TEMP','REFERENCE_NOT_PINNED',
    'OFFICIAL_SDK_CHANGED','CANDIDATE_CHANGED','SOURCE_MIRROR_REFUSED',
    'OUTPUT_MIRROR_REFUSED','RECORDER_MIRROR_NOT_EXACT','STAGED_EXE_CHANGED',
    'STAGED_GIO_CHANGED','DUMMY_SECRET_SETUP_FAILED','FINITE_RTSP_COMPILE_FAILED',
    'FINITE_RTSP_NOT_READY','RECORDER_LIVE_GATE_NOT_PASSED','MP4_TOO_SMALL',
    'LIVE_MP4_DISCOVER_FAILED','LIVE_MP4_CAPS_INVALID','LIVE_MP4_DECODE_FAILED','LIVE_MP4_TOPOLOGY_COMPILE_FAILED','LIVE_MP4_TOPOLOGY_FAILED','LIVE_MP4_SOURCE_IDENTITY_FAILED','SYNC_SOURCE_COVERAGE','SYNC_DECODER_COMPILE','SYNC_DECODE_COVERAGE','SYNC_PROVISIONAL_THRESHOLD','SYNC_TRACE_BUILD','SYNC_TRACE_COVERAGE','SYNC_FRAME_TRACE_COVERAGE','SYNC_RTP_TRACE_COVERAGE',
    'ORIGINAL_BYTES_CHANGED','EARLY_STOP_MARKER','Recording graph qualification mismatch','Negotiated codec mismatch','Recorder log bound','Unexpected AppInfo route scans','Recording child not qualified','Recorder exit timeout','STAGED_GLIB_CHANGED')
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
Write-Output "C545D_AV_DIAGNOSTIC_CAPTURE_PASS,robust=$Robust,sync_qualified=$syncQualified,trace=1,stock=1,real_tapo=0,release_HOLD=1"
