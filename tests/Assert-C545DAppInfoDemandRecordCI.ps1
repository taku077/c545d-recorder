# CI-only 2x2 recording/churn experiment. Reuse qualified stock loopback server.
# Synthetic MP4 stays on disposable runner; no production script or camera access.
[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$SdkRoot,
  [Parameter(Mandatory=$true)][string]$OverlayDir,
  [Parameter(Mandatory=$true)][string]$WatchDll,
  [switch]$Residual,
  [switch]$Lifecycle,
  [switch]$Continuous,
  [switch]$Endurance,
  [switch]$HourBoundary
)
if($HourBoundary -and (!$Residual -or $Endurance -or $Continuous -or $Lifecycle)){throw 'HourBoundary requires Residual only'}
if($Endurance -and (!$Residual -or $Continuous -or $Lifecycle)){throw 'Endurance requires Residual only'}
if($Continuous -and (!$Residual -or $Lifecycle)){throw 'Continuous requires Residual without Lifecycle'}
if($Lifecycle -and !$Residual){throw 'Lifecycle requires Residual'}
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or
   $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'Disposable hosted Windows CI required'}
$sdk=(Resolve-Path -LiteralPath $SdkRoot).Path
$dir=(Resolve-Path -LiteralPath $OverlayDir).Path
$watch=(Resolve-Path -LiteralPath $WatchDll).Path
$bin=Join-Path $sdk 'bin'
$lib=Join-Path $sdk 'lib'
$inc=Join-Path $sdk 'include'
$gio=Join-Path $dir 'gio-2.0-0.dll'
$glib=Join-Path $dir 'glib-2.0-0.dll'
$tracked=@($gio,$glib,$watch)
$hashes=@($tracked|ForEach-Object {(Get-FileHash -LiteralPath $_).Hash})
$root=Join-Path $env:RUNNER_TEMP ('demand-rtsp-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root -ErrorAction Stop|Out-Null
if($HourBoundary){
  $drive=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($root))
  if($drive.AvailableFreeSpace -lt 10GB){throw 'Insufficient runner disk for hour recording'}
  Write-Host "C545D_HOUR_DISK,initial_free=$($drive.AvailableFreeSpace)"
}
$stock=Join-Path $root 'rtsp-stock-server.exe'
$clientExe=Join-Path $dir 'c545d-demand-record-client.exe'
if(Test-Path -LiteralPath $clientExe){throw 'Refuse existing client executable'}
$keys=@('PATH','GST_TRACERS','GST_DEBUG','C545D_CI_RECORD_RESIDUAL','C545D_CI_RECORD_CONTINUOUS','GST_REGISTRY','GST_PLUGIN_SCANNER','GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH','GST_PLUGIN_SYSTEM_PATH_1_0')
$keys+=@(Get-ChildItem Env:|Where-Object {$_.Name -match '^C545D_(DIAG_|CI_|EXPECTED_|CAPACITY_)'}|ForEach-Object Name)
$keys+=@('C545D_EXPECTED_GIO_DLL','C545D_EXPECTED_GLIB_DLL','C545D_CI_DEFER_APPINFO','C545D_DIAG_UWP_CACHE_DISPLAYNAME','C545D_DIAG_UWP_CACHE_EVENT_BRIDGE','C545D_DIAG_UWP_C_BRIDGE_DLL','C545D_DIAG_UWP_NATIVE_PATH')
$keys=@($keys|Sort-Object -Unique)
$saved=@{}
foreach($key in $keys){$saved[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
$server=$null;$child=$null;$arms=@();$failures=0
function Wait-Ready([Diagnostics.Process]$p,[string]$log){
  $clock=[Diagnostics.Stopwatch]::StartNew()
  while($clock.ElapsedMilliseconds -lt 20000 -and !$p.HasExited){
    if(Test-Path -LiteralPath $log){
      try{
        $stream=[IO.File]::Open($log,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
        try{
          if($stream.Length -gt 2000000){throw 'Server output bound'}
          $reader=[IO.StreamReader]::new($stream)
          try{$s=$reader.ReadToEnd()}finally{$reader.Dispose()}
          if(($s -split '\r?\n') -ccontains 'C545D_SYNTHETIC_RTSP_SERVER,ready=1,loopback_only=1,port=554,streams=2,real_camera=0'){return}
        }finally{$stream.Dispose()}
      }catch [System.IO.IOException]{}
    }
    Start-Sleep -Milliseconds 100
  }
  throw 'Stock loopback server not ready'
}
function Stop-Owned([Diagnostics.Process]$p){
  if($null -eq $p){return}
  try{if(!$p.HasExited){$p.Kill();if(!$p.WaitForExit(5000)){throw 'Owned child did not exit'}}}finally{$p.Dispose()}
}
try{
  $flags=@('/nologo','/W4','/MD','/O2','/TC',"/I$inc/gstreamer-1.0","/I$inc/glib-2.0","/I$lib/glib-2.0/include")
  $libs=@('/link',"/LIBPATH:$lib",'gstrtspserver-1.0.lib','gstreamer-1.0.lib','gobject-2.0.lib','glib-2.0.lib')
  & cl.exe @flags tests/c545d_synthetic_loopback_rtsp_ci.c "/Fo$root/server.obj" "/Fe:$stock" @libs
  if($LASTEXITCODE -ne 0){throw 'Stock server compile failed'}
  $clientSource='tests/c545d_appinfo_demand_record_ci.c'
  if($Lifecycle){$clientSource='tests/c545d_record_residual_lifecycle_ci.c'}
  & cl.exe @flags $clientSource "/Fo$root/client.obj" "/Fe:$clientExe" @libs psapi.lib advapi32.lib
  if($LASTEXITCODE -ne 0){throw 'Instrumented client compile failed'}
  $env:GST_PLUGIN_SCANNER=Join-Path $sdk 'libexec/gstreamer-1.0/gst-plugin-scanner.exe'
  foreach($k in @('GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH')){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}
  $env:GST_PLUGIN_SYSTEM_PATH_1_0=Join-Path $sdk 'lib/gstreamer-1.0'
  $schedule=@("0-control","0-churn","1-churn","1-control")
  if($Residual){$schedule=@("1-control-queue","1-control-trace")}
  if($Endurance -or $HourBoundary){$schedule=@("1-control-queue")}
  foreach($arm in $schedule){
    $parts=$arm.Split('-')
    $defer=[int]$parts[0];$mode=$parts[1]
    $diagnostic=''
    if($Residual){$diagnostic=$parts[2]}
    $work=Join-Path $root $arm
    New-Item -ItemType Directory -Path $work -ErrorAction Stop|Out-Null
    foreach($k in $keys){if($k -match '^C545D_'){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}}
    if($Residual){
      Remove-Item Env:GST_TRACERS,Env:GST_DEBUG -ErrorAction SilentlyContinue
    }
    $env:PATH="$bin;$($saved['PATH'])"
    $env:GST_REGISTRY=Join-Path $root "server-$arm.bin"
    $so=Join-Path $root "server-$arm.stdout"
    $se=Join-Path $root "server-$arm.stderr"
    $server=Start-Process -FilePath $stock -ArgumentList server -WorkingDirectory $env:RUNNER_TEMP -RedirectStandardOutput $so -RedirectStandardError $se -PassThru
    try{
      Wait-Ready $server $so
      $env:PATH="$dir;$bin;$($saved['PATH'])"
      $env:GST_REGISTRY=Join-Path $root "client-$arm.bin"
      $env:C545D_EXPECTED_GIO_DLL=$gio
      $env:C545D_EXPECTED_GLIB_DLL=$glib
      $env:C545D_DIAG_UWP_CACHE_DISPLAYNAME='1'
      $env:C545D_DIAG_UWP_CACHE_EVENT_BRIDGE='1'
      $env:C545D_DIAG_UWP_C_BRIDGE_DLL=$watch
      $env:C545D_DIAG_UWP_NATIVE_PATH='1'
      if($defer){$env:C545D_CI_DEFER_APPINFO='1'}
      if($Residual){
        $env:C545D_CI_RECORD_RESIDUAL=$diagnostic
        if($Continuous){$env:C545D_CI_RECORD_CONTINUOUS='1'}
        if($Endurance){$env:C545D_CI_RECORD_CONTINUOUS='2'}
        if($HourBoundary){$env:C545D_CI_RECORD_CONTINUOUS='3'}
        if($diagnostic -ceq 'trace'){$env:GST_TRACERS='leaks(log-leaks-on-deinit=false)'}
        Write-Host "C545D_RESIDUAL_ARM_BEGIN,mode=$diagnostic"
      }
      $co=Join-Path $root "client-$arm.stdout"
      $ce=Join-Path $root "client-$arm.stderr"
      Write-Host "C545D_DEFER_RECORD_BEGIN,defer=$defer,mode=$mode"
      $child=Start-Process -FilePath $clientExe -ArgumentList $mode -WorkingDirectory $work -RedirectStandardOutput $co -RedirectStandardError $ce -PassThru
      $timeout=85000
      if($Lifecycle){$timeout=255000}
      if($Continuous){$timeout=220000}
      if($Endurance){$timeout=650000}
      if($HourBoundary){$timeout=4560000}
      if(!$child.WaitForExit($timeout)){throw 'Recording client timeout'}
      $code=$child.ExitCode
      $rows=@()
      foreach($file in @($co,$ce)){
        if((Get-Item -LiteralPath $file).Length -gt 2000000){throw 'Client output bound'}
        $rows+=@(Get-Content -LiteralPath $file)
      }
      $batches=@()
      $armWork=$work
      if($Lifecycle){
        if($code -ne 0 -or @($rows|Where-Object {$_ -ceq 'C545D_LIFECYCLE_DONE,epochs=3,same_process=1'}).Count -ne 1){throw 'Lifecycle child incomplete'}
        $previous=-1
        for($epoch=1;$epoch -le 3;$epoch++){
          $start=[Array]::IndexOf($rows,"C545D_LIFECYCLE_BEGIN,epoch=$epoch")
          $end=[Array]::IndexOf($rows,"C545D_LIFECYCLE_END,epoch=$epoch,rc=0")
          if($start -le $previous -or $end -le $start -or @($rows|Where-Object {$_ -ceq "C545D_LIFECYCLE_BEGIN,epoch=$epoch"}).Count -ne 1){throw 'Lifecycle marker sequence'}
          $batches+=@{epoch=$epoch;rows=@($rows[($start+1)..($end-1)]);work=(Join-Path $armWork "epoch-$epoch")}
          $previous=$end
        }
        if(@($rows|Where-Object {$_.StartsWith('C545D_ROUTE_SCAN,')}).Count){throw 'Lifecycle parser activity'}
      }else{$batches+=@{epoch=1;rows=$rows;work=$armWork}}
      foreach($batch in $batches){
      $rows=$batch.rows;$work=$batch.work
      if($Lifecycle){Write-Host "C545D_LIFECYCLE_AUDIT_BEGIN,mode=$diagnostic,epoch=$($batch.epoch)"}
      $vmTotals=@($rows|Where-Object {$_.StartsWith('C545D_VM_TOTAL,')})
      $vmBins=@($rows|Where-Object {$_.StartsWith('C545D_VM_BIN,')})
      if($HourBoundary){
        if($vmTotals.Count -ne 11 -or $vmBins.Count -ne 66){throw 'VM coverage'}
        $commits=@()
        for($i=0;$i -le 10;$i++){
          $pattern="^C545D_VM_TOTAL,index=$i,regions=([1-9]\d*)"
          for($k=0;$k -lt 4;$k++){$pattern+=",commit$k=(\d+),reserve$k=(\d+)"}
          $m=[regex]::Match($vmTotals[$i],$pattern+'$')
          if(!$m.Success -or [long]$m.Groups[1].Value -gt 1000000){throw 'VM total sequence'}
          $commits+=@{private=[long]$m.Groups[2].Value;mapped=[long]$m.Groups[4].Value;image=[long]$m.Groups[6].Value;other=[long]$m.Groups[8].Value}
          Write-Host $vmTotals[$i]
          $sum=0L;$regions=0L
          for($k=0;$k -lt 6;$k++){
            $n=[regex]::Match($vmBins[6*$i+$k],"^C545D_VM_BIN,index=$i,bin=$k,bytes=(\d+),regions=(\d+)$")
            if(!$n.Success){throw 'VM bin sequence'}
            $sum+=[long]$n.Groups[1].Value;$regions+=[long]$n.Groups[2].Value
            Write-Host $vmBins[6*$i+$k]
          }
          if($sum -ne $commits[$i].private -or $regions -gt [long]$m.Groups[1].Value){throw 'VM bin arithmetic'}
        }
        foreach($kind in @('private','mapped','image','other')){
          Write-Host "C545D_VM_LATE,kind=$kind,delta=$($commits[8][$kind]-$commits[4][$kind])"
        }
        Write-Host 'C545D_VM_EVIDENCE,points=11,bins=66,owner_proven=0'
      }elseif($vmTotals.Count -or $vmBins.Count){throw 'Unexpected VM mode'}
      $hourConfig=@($rows|Where-Object {$_.StartsWith('C545D_HOUR_CONFIG,')})
      $hourFragments=@($rows|Where-Object {$_.StartsWith('C545D_HOUR_FRAGMENT,')})
      if($HourBoundary){
        if($hourConfig.Count -ne 1 -or $hourConfig[0] -cne 'C545D_HOUR_CONFIG,cycles=8,interval_ms=480000,split_ns=3600000000000,max_bytes=0' -or $hourFragments.Count -ne 2){throw 'Hour configuration/fragment evidence'}
        Write-Host $hourConfig[0]
        $hourTimes=@()
        for($i=0;$i -lt 2;$i++){
          $ordinal=$i+1
          $m=[regex]::Match($hourFragments[$i],"^C545D_HOUR_FRAGMENT,ordinal=$ordinal,id=(\d+),running_ns=(\d+),duration_ns=(\d+),offset_ns=(\d+),qpc=([1-9]\d*)$")
          if(!$m.Success){throw 'Hour fragment order'}
          $hourTimes+=@{id=[long]$m.Groups[1].Value;running=[long]$m.Groups[2].Value;duration=[long]$m.Groups[3].Value;offset=[long]$m.Groups[4].Value;qpc=[long]$m.Groups[5].Value}
          Write-Host $hourFragments[$i]
        }
        if($hourTimes[0].id -ne 0 -or $hourTimes[1].id -ne 1 -or $hourTimes[0].duration -lt 3595000000000 -or $hourTimes[0].duration -gt 3605000000000 -or $hourTimes[1].duration -lt 655000000000 -or $hourTimes[1].duration -gt 785000000000 -or $hourTimes[1].running -le $hourTimes[0].running -or $hourTimes[1].qpc -le $hourTimes[0].qpc){throw 'Hour boundary duration/order'}
        $boundaryGap=$hourTimes[1].offset-($hourTimes[0].offset+$hourTimes[0].duration)
        if([math]::Abs($boundaryGap) -gt 2000000000){throw 'Hour fragment offset discontinuity'}
        Write-Host "C545D_HOUR_BOUNDARY,offset_gap_ns=$boundaryGap"
      }elseif($hourConfig.Count -or $hourFragments.Count){throw 'Unexpected hour mode'}
      $enduranceConfig=@($rows|Where-Object {$_.StartsWith('C545D_ENDURANCE_CONFIG,')})
      if($Endurance){
        if($enduranceConfig.Count -ne 1 -or $enduranceConfig[0] -cne 'C545D_ENDURANCE_CONFIG,cycles=8,interval_ms=60000,split_ns=60000000000'){throw 'Endurance config gate'}
        Write-Host $enduranceConfig[0]
      }elseif($enduranceConfig.Count){throw 'Unexpected endurance mode'}
      $config=@($rows|Where-Object {$_.StartsWith('C545D_CONTINUOUS_CONFIG,')})
      if($Continuous){
        if($config.Count -ne 1 -or $config[0] -cne 'C545D_CONTINUOUS_CONFIG,cycles=8,interval_ms=15000,split_ns=20000000000'){throw 'Continuous config gate'}
        Write-Host $config[0]
      }elseif($config.Count){throw 'Unexpected continuous mode'}
      $safe=@($rows|Where-Object {$_ -match '^C545D_(DEFER_RECORD_|ROUTE_SCAN,)'})
      foreach($line in $safe){
        if($line -cmatch '^C545D_DEFER_RECORD_(STOP,stage=(send_begin|deadline|bus_eos|wait_after_false)|STOP,stage=send_return,accepted=[01]|BUS_ERROR,domain=[0-5],code=\d+,source=\d+,cycles=\d+)$'){Write-Host $line;continue}
        if($line -cnotmatch '^C545D_(DEFER_RECORD_(IDENTITY,gio=1,glib=1|WORK_BEGIN|RESOURCE,index=\d+,private=\d+,handles=\d+,cpu100ns=\d+,qpc=\d+,freq=\d+|DONE,cycles=\d+,closed=\d+,eos=[01],failed=[01],cleanup=1,rc=\d+)|ROUTE_SCAN,seen=\d+,original=\d+,success=\d+,fallback=\d+,match=\d+,mismatch=\d+,parse_ok=\d+,parse_fail=\d+,callbacks=\d+,result=[01])$'){throw 'Malformed recording evidence'}
        Write-Host $line
      }
      $done=@($safe|Where-Object {$_ -match '^C545D_DEFER_RECORD_DONE,cycles=8,closed=\d+,eos=1,failed=0,cleanup=1,rc=0$'})
      if($code -ne 0 -or $done.Count -ne 1 -or @($safe|Where-Object {$_ -ceq 'C545D_DEFER_RECORD_IDENTITY,gio=1,glib=1'}).Count -ne 1){throw 'Recording EOS/identity gate'}
      # Success needs real bus EOS, not merely a successful send or process exit.
      $stops=@($safe|Where-Object {$_.StartsWith('C545D_DEFER_RECORD_STOP,')})
      $successTrue=@('C545D_DEFER_RECORD_STOP,stage=send_begin','C545D_DEFER_RECORD_STOP,stage=send_return,accepted=1','C545D_DEFER_RECORD_STOP,stage=bus_eos')
      $successFalse=@('C545D_DEFER_RECORD_STOP,stage=send_begin','C545D_DEFER_RECORD_STOP,stage=send_return,accepted=0','C545D_DEFER_RECORD_STOP,stage=wait_after_false','C545D_DEFER_RECORD_STOP,stage=bus_eos')
      $actual=$stops -join '|'
      if(($actual -cne ($successTrue -join '|')) -and ($actual -cne ($successFalse -join '|'))){throw 'EOS marker sequence gate'}
      if(@($safe|Where-Object {$_.StartsWith('C545D_DEFER_RECORD_BUS_ERROR,')}).Count){throw 'Unexpected bus error'}
      $accepted=[int]($stops[1].EndsWith('accepted=1'))
      Write-Host "C545D_DEFER_RECORD_EOS_VERIFIED,defer=$defer,mode=$mode,accepted=$accepted,bus_eos=1"
      $points=@($safe|Where-Object {$_.StartsWith('C545D_DEFER_RECORD_RESOURCE,')})
      $pointCount=10
      if($Residual){$pointCount=11}
      if($points.Count -ne $pointCount){throw 'Resource coverage'}
      $metrics=@()
      for($i=0;$i -lt $pointCount;$i++){
        $m=[regex]::Match($points[$i],"^C545D_DEFER_RECORD_RESOURCE,index=$i,private=([1-9]\d*),handles=([1-9]\d*),cpu100ns=(\d+),qpc=([1-9]\d*),freq=([1-9]\d*)$")
        if(!$m.Success){throw 'Resource sequence'}
        $v=@{private=[long]$m.Groups[1].Value;handles=[long]$m.Groups[2].Value;cpu=[long]$m.Groups[3].Value;qpc=[long]$m.Groups[4].Value;freq=[long]$m.Groups[5].Value}
        if($i -gt 0 -and ($v.qpc -le $metrics[-1].qpc -or $v.cpu -lt $metrics[-1].cpu -or $v.freq -ne $metrics[0].freq)){throw 'Clock/cpu ordering'}
        $metrics+=$v
      }
      if($Residual){
        $diagRows=@($rows|Where-Object {$_.StartsWith('C545D_RESIDUAL_')})
        foreach($line in $diagRows){
          if($line -cnotmatch '^C545D_RESIDUAL_(BEGIN,mode=[12]|CALIBRATION,created=1,retained=1,removed=1|TEARDOWN,mode_complete=1|TYPE,name=[A-Za-z0-9_]{1,96},net=-?\d+|TYPE_TOTAL,rows=\d+,net=-?\d+|ACTIVITY,index=\d+,direction=[01],total=\d+(,t\d+=\d+){11}|QUEUE,index=\d+,id=[0-6],buffers=\d+,bytes=\d+,ns=\d+,max_buffers=\d+,max_bytes=\d+,max_ns=\d+|QUEUE_TOTAL,index=\d+,queues=7,buffers=\d+,bytes=\d+)$'){throw 'Residual marker syntax'}
          Write-Host $line
        }
        $diagMode=1
        if($diagnostic -ceq 'trace'){$diagMode=2}
        if(@($diagRows|Where-Object {$_ -ceq "C545D_RESIDUAL_BEGIN,mode=$diagMode"}).Count -ne 1 -or
           @($diagRows|Where-Object {$_ -ceq 'C545D_RESIDUAL_TEARDOWN,mode_complete=1'}).Count -ne 1){throw 'Residual lifecycle'}
        $queueRows=@($diagRows|Where-Object {$_.StartsWith('C545D_RESIDUAL_QUEUE,')})
        $queueTotals=@($diagRows|Where-Object {$_.StartsWith('C545D_RESIDUAL_QUEUE_TOTAL,')})
        if($queueRows.Count -ne 77 -or $queueTotals.Count -ne 11){throw 'Residual queue coverage'}
        $limits=@(@(12,0,0),@(300,8388608,2000000000),@(300,8388608,2000000000),@(8,0,0),@(8,0,0),@(400,4194304,3000000000),@(8,262144,250000000))
        for($i=0;$i -le 10;$i++){
          $sumB=0L;$sumN=0L
          for($j=0;$j -lt 7;$j++){
            $m=[regex]::Match($queueRows[$i*7+$j],"^C545D_RESIDUAL_QUEUE,index=$i,id=$j,buffers=(\d+),bytes=(\d+),ns=(\d+),max_buffers=(\d+),max_bytes=(\d+),max_ns=(\d+)$")
            if(!$m.Success){throw 'Residual queue sequence'}
            $n=[long]$m.Groups[1].Value;$b=[long]$m.Groups[2].Value
            for($k=0;$k -lt 3;$k++){if([long]$m.Groups[4+$k].Value -ne $limits[$j][$k]){throw 'Queue configuration changed'}}
            if($i -eq 10 -and ($n -ne 0 -or $b -ne 0)){throw 'Queue not empty after NULL'}
            $sumN+=$n;$sumB+=$b
          }
          if($queueTotals[$i] -cne "C545D_RESIDUAL_QUEUE_TOTAL,index=$i,queues=7,buffers=$sumN,bytes=$sumB"){throw 'Queue aggregate mismatch'}
        }
        $activity=@($diagRows|Where-Object {$_.StartsWith('C545D_RESIDUAL_ACTIVITY,')})
        $cal=@($diagRows|Where-Object {$_ -ceq 'C545D_RESIDUAL_CALIBRATION,created=1,retained=1,removed=1'})
        $typeRows=@($diagRows|Where-Object {$_.StartsWith('C545D_RESIDUAL_TYPE,')})
        $typeTotals=@($diagRows|Where-Object {$_.StartsWith('C545D_RESIDUAL_TYPE_TOTAL,')})
        if($diagMode -eq 1){
          if($activity.Count -ne 0 -or $cal.Count -ne 0 -or $typeRows.Count -ne 0 -or $typeTotals.Count -ne 0){throw 'Unexpected tracer in queue arm'}
        }else{
          $indices=@(100,101)+@(0..10)
          if($activity.Count -ne 26 -or $cal.Count -ne 1){throw 'Residual activity coverage'}
          $net=@(0L)*11
          for($i=0;$i -lt $indices.Count;$i++){
            for($direction=0;$direction -lt 2;$direction++){
              $index=$indices[$i]
              $pattern="^C545D_RESIDUAL_ACTIVITY,index=$index,direction=$direction,total=(\d+)"
              for($k=0;$k -lt 11;$k++){$pattern+=",t$k=(\d+)"}
              $m=[regex]::Match($activity[$i*2+$direction],$pattern+'$')
              if(!$m.Success){throw 'Activity sequence'}
              $sum=0L
              for($k=0;$k -lt 11;$k++){
                $n=[long]$m.Groups[$k+2].Value;$sum+=$n
                if($index -le 10){if($direction -eq 0){$net[$k]+=$n}else{$net[$k]-=$n}}
              }
              if($sum -ne [long]$m.Groups[1].Value){throw 'Activity aggregate mismatch'}
              if($index -eq 100 -or $index -eq 101){
                $expectedBuffer=[int](($index -eq 100 -and $direction -eq 0) -or ($index -eq 101 -and $direction -eq 1))
                if([long]$m.Groups[2].Value -ne $expectedBuffer){throw 'Fixture buffer count mismatch'}
              }
            }
            if($indices[$i] -le 10){
              Write-Host "C545D_RESIDUAL_NET,index=$($indices[$i]),counts=$($net -join ':')"
            }
          }
        }
        if($diagMode -eq 2){
          $seen=[System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
          $typeSum=0L
          if($typeRows.Count -gt 512 -or $typeTotals.Count -ne 1){throw 'Exact type coverage'}
          foreach($line in $typeRows){
            $m=[regex]::Match($line,'^C545D_RESIDUAL_TYPE,name=([A-Za-z0-9_]{1,96}),net=(-?\d+)$')
            if(!$m.Success -or !$seen.Add($m.Groups[1].Value) -or [long]$m.Groups[2].Value -eq 0){throw 'Exact type identity'}
            $typeSum+=[long]$m.Groups[2].Value
          }
          if($typeTotals[0] -cne "C545D_RESIDUAL_TYPE_TOTAL,rows=$($typeRows.Count),net=$typeSum" -or $typeSum -ne $net[10]){throw 'Exact type reconciliation'}
        }
        Write-Host "C545D_RESIDUAL_EVIDENCE,mode=$diagnostic,queue_points=11,activity_rows=$($activity.Count),teardown=1,private_after_null=$($metrics[10].private)"
        # Stock media verification processes must never inherit tracer settings.
        Remove-Item Env:GST_TRACERS,Env:GST_DEBUG -ErrorAction SilentlyContinue
      }
      $begin=[Array]::IndexOf($safe,'C545D_DEFER_RECORD_WORK_BEGIN')
      if($begin -lt 0){throw 'Work marker absent'}
      $scans=@($safe|Where-Object {$_.StartsWith('C545D_ROUTE_SCAN,')}).Count
      $workScans=@($safe[($begin+1)..($safe.Count-1)]|Where-Object {$_.StartsWith('C545D_ROUTE_SCAN,')}).Count
      $clips=@(Get-ChildItem -LiteralPath $work -Filter 'clip_*.mp4' -File|Sort-Object Name)
      $closed=[int]([regex]::Match($done[0],',closed=(\d+),').Groups[1].Value)
      $minClips=3;$maxDuration=9;$minSeconds=15;$maxSeconds=30;$decodeTimeout=30000
      if($Continuous){$minClips=6;$maxDuration=25;$minSeconds=125;$maxSeconds=155;$decodeTimeout=60000}
      if($Endurance){$minClips=8;$maxDuration=65;$minSeconds=520;$maxSeconds=580;$decodeTimeout=120000}
      if($HourBoundary){$minClips=2;$maxDuration=3605;$minSeconds=4260;$maxSeconds=4380;$decodeTimeout=1800000}
      if($clips.Count -lt $minClips -or $clips.Count -ne $closed -or $clips.Count -gt 12 -or ($HourBoundary -and $clips.Count -ne 2)){throw 'Fragment coverage'}
      $clipOrdinal=0
      # Media checks in separate stock SDK processes, excluded from record resource data.
      $env:PATH="$bin;$($saved['PATH'])"
      $env:GST_REGISTRY=Join-Path $root "audit-$arm.bin"
      $discover=Join-Path $bin 'gst-discoverer-1.0.exe'
      $gst=Join-Path $bin 'gst-launch-1.0.exe'
      $seconds=0.0
      foreach($clip in $clips){
        if($clip.Length -lt 4000){throw 'Small fragment'}
        $info=(& $discover -v ([Uri]$clip.FullName).AbsoluteUri 2>&1|Out-String)
        if($LASTEXITCODE -ne 0){throw 'Discoverer failed'}
        foreach($pattern in @('(?i)h\.?264|video/x-h264','(?i)aac|audio/mpeg','(?i)width:\s*2560','(?i)height:\s*720','(?i)(frame rate|framerate):\s*15/1','(?i)(sample rate|rate):\s*48000','(?i)channels:\s*1\b')){
          if($info -notmatch $pattern){throw 'Fragment caps mismatch'}
        }
        $d=[regex]::Match($info,'(?im)^\s*Duration:\s*(\d+):(\d+):(\d+)\.(\d+)')
        if(!$d.Success){throw 'Missing duration'}
        $duration=3600*[int]$d.Groups[1].Value+60*[int]$d.Groups[2].Value+[int]$d.Groups[3].Value+[double]::Parse('0.'+$d.Groups[4].Value,[Globalization.CultureInfo]::InvariantCulture)
        if($duration -lt 0.10 -or $duration -gt $maxDuration){throw 'Fragment duration out of range'}
        $clipOrdinal++
        if($HourBoundary){
          if($clipOrdinal -eq 1 -and ($duration -lt 3595 -or $duration -gt 3605)){throw 'First full-hour fragment duration'}
          if($clipOrdinal -eq 2 -and ($duration -lt 655 -or $duration -gt 785)){throw 'Final partial fragment duration'}
          Write-Host "C545D_HOUR_MEDIA,ordinal=$clipOrdinal,duration=$([math]::Round($duration,3)),bytes=$($clip.Length)"
        }
        $seconds+=$duration
        $decode=@('-q','filesrc',('location="'+$clip.FullName.Replace('\','/')+'"'),'!','qtdemux','name=d','d.video_0','!','queue','!','h264parse','!','avdec_h264','!','fakesink','sync=false','d.audio_0','!','queue','!','aacparse','!','avdec_aac','!','fakesink','sync=false')
        $p=Start-Process -FilePath $gst -ArgumentList ($decode -join ' ') -WorkingDirectory $work -RedirectStandardOutput (Join-Path $work 'decode.out') -RedirectStandardError (Join-Path $work 'decode.err') -PassThru
        try{if(!$p.WaitForExit($decodeTimeout) -or $p.ExitCode -ne 0){throw 'Fragment decode failed'}}finally{Stop-Owned $p}
      }
      if($seconds -lt $minSeconds -or $seconds -gt $maxSeconds){throw 'Aggregate duration out of range'}
      $v0=$metrics[0];$v8=$metrics[8];$v9=$metrics[9]
      $dp=$v8.private-$v0.private;$dh=$v8.handles-$v0.handles;$dc=$v8.cpu-$v0.cpu
      $elapsed=[math]::Round(($v8.qpc-$v0.qpc)/$v0.freq,3)
      if($Continuous){
        if($elapsed -lt 120 -or $elapsed -gt 150){throw 'Continuous observation interval'}
        for($i=1;$i -le 8;$i++){
          $dt=($metrics[$i].qpc-$metrics[$i-1].qpc)/$metrics[0].freq
          if($dt -lt 14.9 -or $dt -gt 20){throw 'Continuous checkpoint interval'}
        }
        $late=$v8.private-$metrics[4].private
        $lateHandles=$v8.handles-$metrics[4].handles
        Write-Host "C545D_CONTINUOUS_RESULT,mode=$diagnostic,live_seconds=$elapsed,late_private_delta=$late,late_handles_delta=$lateHandles,after_null_private=$($metrics[10].private),after_null_handles=$($metrics[10].handles)"
      }
      if($Endurance){
        if($elapsed -lt 480 -or $elapsed -gt 510){throw 'Endurance observation interval'}
        for($i=1;$i -le 8;$i++){
          $dt=($metrics[$i].qpc-$metrics[$i-1].qpc)/$metrics[0].freq
          if($dt -lt 59.9 -or $dt -gt 65){throw 'Endurance checkpoint interval'}
        }
        # Descriptive trend evidence, not a threshold that certifies zero leaks.
        for($i=0;$i -lt 8;$i+=2){
          $j=$i+2
          $a=$metrics[$i];$b=$metrics[$j]
          $dt=[math]::Round(($b.qpc-$a.qpc)/$a.freq,3)
          Write-Host "C545D_ENDURANCE_WINDOW,from=$i,to=$j,seconds=$dt,private_delta=$($b.private-$a.private),handles_delta=$($b.handles-$a.handles),cpu100ns_delta=$($b.cpu-$a.cpu)"
        }
        $late=@($metrics[4..8]|ForEach-Object {$_.private}|Measure-Object -Minimum -Maximum)
        $lateRange=[long]($late[0].Maximum-$late[0].Minimum)
        Write-Host "C545D_ENDURANCE_RESULT,mode=queue,live_seconds=$elapsed,late_private_delta=$($v8.private-$metrics[4].private),late_private_range=$lateRange,late_handles_delta=$($v8.handles-$metrics[4].handles),after_null_private=$($metrics[10].private),after_null_handles=$($metrics[10].handles)"
      }
      if($HourBoundary){
        if($elapsed -lt 3840 -or $elapsed -gt 3880){throw 'Hour observation interval'}
        for($i=1;$i -le 8;$i++){
          $dt=($metrics[$i].qpc-$metrics[$i-1].qpc)/$metrics[0].freq
          if($dt -lt 479.9 -or $dt -gt 485){throw 'Hour checkpoint interval'}
        }
        if($hourTimes[0].qpc -le $metrics[0].qpc -or $hourTimes[0].qpc -ge $metrics[8].qpc -or $hourTimes[1].qpc -le $metrics[8].qpc -or $hourTimes[1].qpc -gt $metrics[9].qpc){throw 'Hour rollover was not observed during live recording'}
        for($i=0;$i -lt 8;$i+=2){
          $j=$i+2;$a=$metrics[$i];$b=$metrics[$j]
          $dt=[math]::Round(($b.qpc-$a.qpc)/$a.freq,3)
          Write-Host "C545D_HOUR_WINDOW,from=$i,to=$j,seconds=$dt,private_delta=$($b.private-$a.private),handles_delta=$($b.handles-$a.handles),cpu100ns_delta=$($b.cpu-$a.cpu)"
        }
        Write-Host "C545D_HOUR_RESULT,live_seconds=$elapsed,late_private_delta=$($v8.private-$metrics[4].private),late_handles_delta=$($v8.handles-$metrics[4].handles),after_null_private=$($metrics[10].private),after_null_handles=$($metrics[10].handles)"
      }
      $entry=@{defer=$defer;mode=$mode;diagnostic=$diagnostic;scans=$scans;workScans=$workScans;private=$dp;handles=$dh;cpu=$dc;elapsed=$elapsed}
      if($Lifecycle){
        $entry.epoch=$batch.epoch
        $entry.afterPrivate=$metrics[10].private
        $entry.afterHandles=$metrics[10].handles
        $entry.afterQpc=$metrics[10].qpc
        $entry.beforeQpc=$metrics[0].qpc
        $entry.caps=0;$entry.other=0
        if($diagnostic -ceq 'trace'){$entry.caps=$net[4];$entry.other=$net[10]}
        Write-Host "C545D_LIFECYCLE_EPOCH,mode=$diagnostic,epoch=$($batch.epoch),private=$($entry.afterPrivate),handles=$($entry.afterHandles),caps_delta=$($entry.caps),other_delta=$($entry.other),trace=$([int]($diagnostic -ceq 'trace'))"
      }
      $arms+=$entry
      Write-Host "C545D_DEFER_RECORD_ARM,defer=$defer,mode=$mode,scans=$scans,work_scans=$workScans,segments=$($clips.Count),duration=$([math]::Round($seconds,3)),private_delta=$dp,handles_delta=$dh,cpu100ns_delta=$dc,elapsed=$elapsed,eos_private=$($v9.private)"
      foreach($clip in $clips){Remove-Item -LiteralPath $clip.FullName -Force}
      }
    }catch{
      $failures++
      $category=0
      switch -Exact ($_.Exception.Message){
        'Recording EOS/identity gate' {$category=1}
        'Recording client timeout' {$category=2}
        'Fragment coverage' {$category=3}
        'Fragment decode failed' {$category=4}
        'Fragment caps mismatch' {$category=5}
        'Aggregate duration out of range' {$category=6}
        'Stock loopback server not ready' {$category=7}
      }
      Write-Host "C545D_DEFER_RECORD_ARM_FAILURE,defer=$defer,mode=$mode,category=$category"
      if($Residual){Write-Host "C545D_RESIDUAL_ARM_FAILURE,mode=$diagnostic,category=$category"}
      # Preserve other independent arms; final qualification remains fail-closed.
    }finally{
      try{Stop-Owned $child}finally{$child=$null;Stop-Owned $server;$server=$null}
    }
  }
  $final=@($tracked|ForEach-Object {(Get-FileHash -LiteralPath $_).Hash})
  if(($hashes -join ':') -cne ($final -join ':')){throw 'Candidate file hash changed'}
  if($Lifecycle){
    if($failures -ne 0 -or $arms.Count -ne 6 -or @($arms|Where-Object {$_.scans -ne 0}).Count){throw 'Lifecycle qualification incomplete'}
    foreach($modeName in @('queue','trace')){
      $group=@($arms|Where-Object {$_.diagnostic -ceq $modeName})
      if($group.Count -ne 3){throw 'Lifecycle mode coverage'}
      for($i=0;$i -lt 3;$i++){
        if($group[$i].epoch -ne ($i+1) -or ($i -gt 0 -and $group[$i].beforeQpc -le $group[$i-1].afterQpc)){throw 'Lifecycle order'}
      }
      Write-Host "C545D_LIFECYCLE_BASELINE,mode=$modeName,private_1_to_2=$($group[1].afterPrivate-$group[0].afterPrivate),private_2_to_3=$($group[2].afterPrivate-$group[1].afterPrivate),handles_1_to_2=$($group[1].afterHandles-$group[0].afterHandles),handles_2_to_3=$($group[2].afterHandles-$group[1].afterHandles)"
    }
    Write-Host 'C545D_LIFECYCLE_PASS,arms=2,epochs_per_process=3,all_fragments_decoded=1,host_tested=0,release_HOLD=1'
    return
  }
  if($HourBoundary){
    if($failures -ne 0 -or $arms.Count -ne 1 -or $arms[0].diagnostic -cne 'queue' -or $arms[0].scans -ne 0){throw 'Hour boundary qualification incomplete'}
    Write-Host 'C545D_HOUR_PASS,arms=1,live_seconds_min=3840,split_seconds=3600,rollover_while_live=1,tracer=0,all_fragments_decoded=1,host_tested=0,release_HOLD=1'
    return
  }
  if($Endurance){
    if($failures -ne 0 -or $arms.Count -ne 1 -or $arms[0].diagnostic -cne 'queue' -or $arms[0].scans -ne 0){throw 'Endurance qualification incomplete'}
    Write-Host 'C545D_ENDURANCE_PASS,arms=1,live_seconds_min=480,split_seconds=60,tracer=0,all_fragments_decoded=1,host_tested=0,release_HOLD=1'
    return
  }
  if($Residual){
    if($failures -ne 0 -or $arms.Count -ne 2 -or @($arms|Where-Object {$_.scans -ne 0}).Count){throw 'Residual qualification incomplete'}
    if($Continuous){
      Write-Host 'C545D_CONTINUOUS_PASS,arms=2,live_seconds_min=120,split_seconds=20,all_fragments_decoded=1,host_tested=0,release_HOLD=1'
    }else{
      Write-Host 'C545D_RESIDUAL_PASS,arms=2,queue_points_per_arm=11,activity_rows=26,fixture=1,real_TCP_RTSP=1,mp4=1,eos=1,all_fragments_decoded=1,host_tested=0,release_HOLD=1'
    }
    return
  }
  if($failures -ne 0 -or $arms.Count -ne 4){
    Write-Host "C545D_DEFER_RECORD_INCOMPLETE,passed=$($arms.Count),failed=$failures"
    throw 'Incomplete 2x2 comparison; inspect numeric arm diagnostics'
  }
  $e0=$arms[0];$e1=$arms[1];$d1=$arms[2];$d0=$arms[3]
  if($e0.scans -lt 1 -or $e1.workScans -lt 1){throw 'Eager startup/churn positive control absent'}
  if($d0.scans -ne 0 -or $d1.scans -ne 0){throw 'Deferred parser activity observed'}
  foreach($metric in @('private','handles','cpu')){
    $e=$e1[$metric]-$e0[$metric];$d=$d1[$metric]-$d0[$metric]
    Write-Host "C545D_DEFER_RECORD_CONTRAST,metric=$metric,eager_adjusted=$e,deferred_adjusted=$d,difference=$($d-$e)"
  }
  Write-Host 'C545D_DEFER_RECORD_PASS,arms=4,churn_cycles=8,real_TCP_RTSP=1,mp4=1,eos=1,all_fragments_decoded=1,host_tested=0,release_HOLD=1'

}finally{
  foreach($k in $keys){if($null -eq $saved[$k]){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}else{Set-Item "Env:$k" -Value $saved[$k]}}
  # Runner-owned files are private and expire with the runner; never upload
  # raw output, registry cache, or test binaries. No recursive deletion.
  Remove-Item -LiteralPath $clientExe -Force -ErrorAction SilentlyContinue
}
