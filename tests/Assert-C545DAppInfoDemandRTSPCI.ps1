# CI-only matched AppInfo test using previously qualified genuine dual TCP RTSP.
# No camera access, no production script, no output media, no installation.
[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$SdkRoot,
  [Parameter(Mandatory=$true)][string]$OverlayDir,
  [Parameter(Mandatory=$true)][string]$WatchDll
)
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
$original=Get-Content tests/c545d_synthetic_loopback_rtsp_ci.c -Raw
function Replace-ExactlyOnce([string]$s,[string]$a,[string]$b){
  if(([regex]::Matches($s,[regex]::Escape($a))).Count -ne 1){throw 'RTSP source anchor mismatch'}
  $s.Replace($a,$b)
}
$helper=@'
#include <windows.h>
#include <wchar.h>
/* Observe, never force-load GIO; otherwise this would manufacture demand. */
static int mapped(const wchar_t *name,const wchar_t *key)
{
  wchar_t actual[32768],expected[32768];
  HMODULE m=GetModuleHandleW(name);
  DWORD n,k;
  if(!m)return 0;
  n=GetEnvironmentVariableW(key,expected,32768);
  k=GetModuleFileNameW(m,actual,32768);
  if(n==0||n>=32768||k==0||k>=32768)return 2;
  return _wcsicmp(actual,expected)==0?1:2;
}
static void mapped_report(const char *phase)
{
  printf("C545D_DEFER_RTSP_MODULES,phase=%s,gio=%d,glib=%d\n",phase,
    mapped(L"gio-2.0-0.dll",L"C545D_EXPECTED_GIO_DLL"),
    mapped(L"glib-2.0-0.dll",L"C545D_EXPECTED_GLIB_DLL"));
  fflush(stdout);
}
'@
$source=Replace-ExactlyOnce $original '#include <string.h>' ('#include <string.h>'+[Environment]::NewLine+$helper)
$anchor='if (strcmp(argv[1], "client") == 0) return run_client();'
$replacement=@'
if (strcmp(argv[1], "client") == 0) {
    int rc;
    mapped_report("before");
    rc=run_client();
    mapped_report("after");
    return rc;
  }
'@
$source=Replace-ExactlyOnce $source $anchor $replacement
$c=Join-Path $root 'client.c'
Set-Content -LiteralPath $c -Value $source -Encoding utf8
$stock=Join-Path $root 'rtsp-stock-server.exe'
$clientExe=Join-Path $dir 'c545d-demand-rtsp-client.exe'
if(Test-Path -LiteralPath $clientExe){throw 'Refuse existing client executable'}
$keys=@('PATH','GST_REGISTRY','GST_PLUGIN_SCANNER','GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH','GST_PLUGIN_SYSTEM_PATH_1_0')
$keys+=@(Get-ChildItem Env:|Where-Object {$_.Name -match '^C545D_(DIAG_|CI_|EXPECTED_|CAPACITY_)'}|ForEach-Object Name)
$keys+=@('C545D_EXPECTED_GIO_DLL','C545D_EXPECTED_GLIB_DLL','C545D_CI_DEFER_APPINFO','C545D_DIAG_UWP_CACHE_DISPLAYNAME','C545D_DIAG_UWP_CACHE_EVENT_BRIDGE','C545D_DIAG_UWP_C_BRIDGE_DLL','C545D_DIAG_UWP_NATIVE_PATH')
$keys=@($keys|Sort-Object -Unique)
$saved=@{}
foreach($key in $keys){$saved[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
$server=$null;$child=$null;$arms=@()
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
  & cl.exe @flags $c "/Fo$root/client.obj" "/Fe:$clientExe" @libs
  if($LASTEXITCODE -ne 0){throw 'Instrumented client compile failed'}
  $env:GST_PLUGIN_SCANNER=Join-Path $sdk 'libexec/gstreamer-1.0/gst-plugin-scanner.exe'
  foreach($k in @('GST_PLUGIN_PATH','GST_PLUGIN_PATH_1_0','GST_PLUGIN_SYSTEM_PATH')){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}
  $env:GST_PLUGIN_SYSTEM_PATH_1_0=Join-Path $sdk 'lib/gstreamer-1.0'
  foreach($defer in @(0,1)){
    foreach($k in $keys){if($k -match '^C545D_'){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}}
    $env:PATH="$bin;$($saved['PATH'])"
    $env:GST_REGISTRY=Join-Path $root "server-$defer.bin"
    $so=Join-Path $root "server-$defer.stdout"
    $se=Join-Path $root "server-$defer.stderr"
    $server=Start-Process -FilePath $stock -ArgumentList server -WorkingDirectory $env:RUNNER_TEMP -RedirectStandardOutput $so -RedirectStandardError $se -PassThru
    try{
      Wait-Ready $server $so
      $env:PATH="$dir;$bin;$($saved['PATH'])"
      $env:GST_REGISTRY=Join-Path $root "client-$defer.bin"
      $env:C545D_EXPECTED_GIO_DLL=$gio
      $env:C545D_EXPECTED_GLIB_DLL=$glib
      $env:C545D_DIAG_UWP_CACHE_DISPLAYNAME='1'
      $env:C545D_DIAG_UWP_CACHE_EVENT_BRIDGE='1'
      $env:C545D_DIAG_UWP_C_BRIDGE_DLL=$watch
      $env:C545D_DIAG_UWP_NATIVE_PATH='1'
      if($defer){$env:C545D_CI_DEFER_APPINFO='1'}
      $co=Join-Path $root "client-$defer.stdout"
      $ce=Join-Path $root "client-$defer.stderr"
      Write-Host "C545D_DEFER_RTSP_BEGIN,defer=$defer"
      $child=Start-Process -FilePath $clientExe -ArgumentList client -WorkingDirectory $env:RUNNER_TEMP -RedirectStandardOutput $co -RedirectStandardError $ce -PassThru
      if(!$child.WaitForExit(40000)){throw 'Loopback client timeout'}
      $code=$child.ExitCode
      $rows=@()
      foreach($file in @($co,$ce)){
        if((Get-Item -LiteralPath $file).Length -gt 2000000){throw 'Client output bound'}
        $rows+=@(Get-Content -LiteralPath $file)
      }
      $expected='C545D_SYNTHETIC_RTSP_CLIENT,pass=1,loopback_only=1,streams=2,video_branches=2,audio_branches=2,v0_present=1,a0_present=1,v1_present=1,a1_present=1,real_camera=0'
      $mods=@($rows|Where-Object {$_.StartsWith('C545D_DEFER_RTSP_MODULES,')})
      $routes=@($rows|Where-Object {$_.StartsWith('C545D_ROUTE_SCAN,')})
      foreach($line in $mods){
        if($line -cnotmatch '^C545D_DEFER_RTSP_MODULES,phase=(before|after),gio=[012],glib=[012]$'){throw 'Malformed module marker'}
        Write-Host $line
      }
      foreach($line in $routes){
        if($line -cnotmatch '^C545D_ROUTE_SCAN,seen=\d+,original=\d+,success=\d+,fallback=\d+,match=\d+,mismatch=\d+,parse_ok=\d+,parse_fail=\d+,callbacks=\d+,result=[01]$'){throw 'Malformed route marker'}
        Write-Host $line
      }
      if($code -ne 0 -or @($rows|Where-Object {$_ -ceq $expected}).Count -ne 1){throw 'Real dual RTSP media gate failed'}
      if($mods.Count -ne 2 -or @($mods|Where-Object {$_ -match 'phase=before,'}).Count -ne 1 -or @($mods|Where-Object {$_ -match 'phase=after,'}).Count -ne 1){throw 'Missing module observations'}
      if(@($mods|Where-Object {$_ -match 'gio=2|glib=2|glib=0'}).Count){throw 'Wrong DLL or absent GLib'}
      $mapped=[int](@($mods|Where-Object {$_ -match 'gio=1,glib=1'}).Count -gt 0)
      $arms+=@{mapped=$mapped;scans=$routes.Count}
      Write-Host $expected
      Write-Host "C545D_DEFER_RTSP_ARM,defer=$defer,mapped=$mapped,scans=$($routes.Count),client_exit=0"
    }finally{
      try{Stop-Owned $child}finally{$child=$null;Stop-Owned $server;$server=$null}
    }
  }
  $final=@($tracked|ForEach-Object {(Get-FileHash -LiteralPath $_).Hash})
  if(($hashes -join ':') -cne ($final -join ':')){throw 'Candidate file hash changed'}
  if($arms.Count -ne 2 -or @($arms|Where-Object {$_.mapped -ne 1}).Count -or $arms[0].scans -lt 1){
    Write-Host 'C545D_DEFER_RTSP_COVERAGE_GAP,media_pass=1,appinfo_claim=0,release_HOLD=1'
    throw 'GIO or eager parser positive control absent'
  }
  if($arms[1].scans -ne 0){
    Write-Host 'C545D_DEFER_RTSP_CONSUMER_OBSERVED,release_HOLD=1'
    throw 'Deferred RTSP parser ran'
  }
  Write-Host 'C545D_DEFER_RTSP_PASS,arms=2,real_TCP_RTSP=1,video_branches=2,audio_branches=2,mapped_pair=1,eager_positive=1,deferred_scans=0,mp4=0,host_tested=0,release_HOLD=1'
}finally{
  foreach($k in $keys){if($null -eq $saved[$k]){Remove-Item "Env:$k" -ErrorAction SilentlyContinue}else{Set-Item "Env:$k" -Value $saved[$k]}}
  # Runner-owned files are private and expire with the runner; never upload
  # raw output, registry cache, or test binaries. No recursive deletion.
  Remove-Item -LiteralPath $clientExe -Force -ErrorAction SilentlyContinue
}
