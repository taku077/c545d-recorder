# CI-only matched first-use concurrent AppInfo test. Called after pinned native build.
[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$SdkRoot,
  [Parameter(Mandatory=$true)][string]$OverlayDir,
  [Parameter(Mandatory=$true)][string]$WatchDll
)
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'Hosted Windows CI required'}
$sdk=(Resolve-Path -LiteralPath $SdkRoot).Path
$dir=(Resolve-Path -LiteralPath $OverlayDir).Path
$watch=(Resolve-Path -LiteralPath $WatchDll).Path
$gio=Join-Path $dir 'gio-2.0-0.dll'
$glib=Join-Path $dir 'glib-2.0-0.dll'
$files=@($gio,$glib,$watch)
$hashes=@($files|ForEach-Object {(Get-FileHash -LiteralPath $_).Hash})
$root=Join-Path $env:RUNNER_TEMP ('demand-concurrent-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root -ErrorAction Stop|Out-Null
$exe=Join-Path $dir 'c545d-demand-concurrent.exe'
if(Test-Path -LiteralPath $exe){throw 'Unexpected existing executable'}
$keys=@('PATH','C545D_EXPECTED_GIO_DLL','C545D_EXPECTED_GLIB_DLL','C545D_CI_DEFER_APPINFO','C545D_DIAG_UWP_CACHE_DISPLAYNAME','C545D_DIAG_UWP_CACHE_EVENT_BRIDGE','C545D_DIAG_UWP_C_BRIDGE_DLL','C545D_DIAG_UWP_NATIVE_PATH')
$keys+=@(Get-ChildItem Env:|Where-Object {$_.Name -match '^C545D_(DIAG_|CI_|EXPECTED_|CAPACITY_)'}|ForEach-Object Name)
$keys=@($keys|Sort-Object -Unique)
$saved=@{}
foreach($key in $keys){$saved[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
try{
  & cl.exe /nologo /W4 /MD /O2 /TC "/I$sdk/include/glib-2.0" "/I$sdk/lib/glib-2.0/include" tests/c545d_appinfo_demand_concurrent_ci.c "/Fo$root/probe.obj" "/Fe:$exe" /link "/LIBPATH:$sdk/lib" gio-2.0.lib gobject-2.0.lib glib-2.0.lib
  if($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $exe)){throw 'Concurrent probe compile failed'}
  foreach($k in $keys){if($k -ne 'PATH'){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}}
  $env:PATH="$dir;$sdk/bin;$($saved['PATH'])"
  $env:C545D_EXPECTED_GIO_DLL=$gio
  $env:C545D_EXPECTED_GLIB_DLL=$glib
  $env:C545D_DIAG_UWP_CACHE_DISPLAYNAME='1'
  $env:C545D_DIAG_UWP_CACHE_EVENT_BRIDGE='1'
  $env:C545D_DIAG_UWP_C_BRIDGE_DLL=$watch
  $env:C545D_DIAG_UWP_NATIVE_PATH='1'
  $reference=$null
  # Fresh process per arm. Repeat the first-use race twice, reversed order.
  $schedule=@(0,1,1,0)
  for($arm=0;$arm -lt $schedule.Count;$arm++){
    $defer=$schedule[$arm]
    Remove-Item Env:C545D_CI_DEFER_APPINFO -ErrorAction SilentlyContinue
    if($defer){$env:C545D_CI_DEFER_APPINFO='1'}
    $out=Join-Path $root "arm-$arm.stdout"
    $err=Join-Path $root "arm-$arm.stderr"
    Write-Host "C545D_DEFER_CONCURRENT_BEGIN,arm=$arm,defer=$defer"
    $p=Start-Process -FilePath $exe -WorkingDirectory $root -RedirectStandardOutput $out -RedirectStandardError $err -PassThru
    try{
      if(!$p.WaitForExit(90000)){throw 'Concurrent first-use timeout'}
      $rows=@()
      foreach($path in @($out,$err)){
        if((Get-Item -LiteralPath $path).Length -gt 2000000){throw 'Output bound'}
        $rows+=@(Get-Content -LiteralPath $path)
      }
      $safe=@($rows|Where-Object {$_ -match '^C545D_(DEFER_CONCURRENT_|ROUTE_SCAN,)'})
      foreach($row in $safe){
        if($row -cnotmatch '^C545D_(DEFER_CONCURRENT_(IDENTITY,gio=1,glib=1|RELEASE,workers=8,monitor_first=4,query_first=4|WORKER,index=[0-7],ok=[01],monitor=[01],file=[01],count=\d+,sha256=[0-9a-f]{0,64}|DONE,workers=8,queries=32,monitors=8,contexts_released=8,files=8)|ROUTE_SCAN,seen=\d+,original=\d+,success=\d+,fallback=\d+,match=\d+,mismatch=\d+,parse_ok=\d+,parse_fail=\d+,callbacks=\d+,result=[01])$'){throw 'Malformed concurrent marker'}
        Write-Host $row
      }
      if($p.ExitCode -ne 0){throw 'Concurrent child failed'}
      foreach($line in @('C545D_DEFER_CONCURRENT_IDENTITY,gio=1,glib=1','C545D_DEFER_CONCURRENT_RELEASE,workers=8,monitor_first=4,query_first=4','C545D_DEFER_CONCURRENT_DONE,workers=8,queries=32,monitors=8,contexts_released=8,files=8')){
        if(@($safe|Where-Object {$_ -ceq $line}).Count -ne 1){throw 'Required concurrent marker absent'}
      }
      $workers=@($safe|Where-Object {$_.StartsWith('C545D_DEFER_CONCURRENT_WORKER,')})
      if($workers.Count -ne 8){throw 'Worker coverage'}
      for($i=0;$i -lt 8;$i++){
        $m=[regex]::Match($workers[$i],"^C545D_DEFER_CONCURRENT_WORKER,index=$i,ok=1,monitor=1,file=1,count=([1-9]\d*),sha256=([0-9a-f]{64})$")
        if(!$m.Success){throw 'Worker failed or duplicate index'}
        $graph=$m.Groups[1].Value+':'+$m.Groups[2].Value
        if($null -eq $reference){$reference=$graph}elseif($graph -cne $reference){throw 'AppInfo ID graph differs'}
      }
      # Markers are emitted by the parser, not a complete init counter.
      $release=[Array]::IndexOf($safe,'C545D_DEFER_CONCURRENT_RELEASE,workers=8,monitor_first=4,query_first=4')
      $scans=@()
      for($i=0;$i -lt $safe.Count;$i++){if($safe[$i].StartsWith('C545D_ROUTE_SCAN,')){$scans+=$i}}
      if($scans.Count -lt 1){throw 'Missing parser positive control'}
      if($defer -and @($scans|Where-Object {$_ -lt $release}).Count){throw 'AppInfo parser ran before first-use gate'}
      Write-Host "C545D_DEFER_CONCURRENT_ARM,arm=$arm,defer=$defer,workers=8,queries=32,scans=$($scans.Count)"
    }finally{
      try{if(!$p.HasExited){$p.Kill();[void]$p.WaitForExit(5000)}}finally{$p.Dispose()}
    }
  }
  $final=@($files|ForEach-Object {(Get-FileHash -LiteralPath $_).Hash})
  if(($hashes -join ':') -cne ($final -join ':')){throw 'Candidate changed'}
  Write-Host 'C545D_DEFER_CONCURRENT_PASS,arms=4,workers=32,queries=128,monitor_refs=32,ids_equal=1,preconsumer_scans=0,notification_delivery_tested=0,release_HOLD=1'
}finally{
  foreach($k in $keys){if($null -eq $saved[$k]){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}else{Set-Item "Env:$k" -Value $saved[$k]}}
  Remove-Item -LiteralPath $exe -Force -ErrorAction SilentlyContinue
}
