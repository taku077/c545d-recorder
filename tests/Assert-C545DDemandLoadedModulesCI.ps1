# CI only: verify actual loaded module paths of a controller-owned child.
# Caller must identify the exact recording child (not a gst-launch preflight).
# Expected hashes originate from independently qualified build outputs.
function Assert-C545DDemandLoadedModulesCI {
  [CmdletBinding()]
  param(
    [Parameter(Mandatory=$true)][Diagnostics.Process]$Child,
    [Parameter(Mandatory=$true)][string]$ExpectedExecutable,
    [Parameter(Mandatory=$true)][string]$ExpectedBin,
    [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$GioSha256,
    [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$GlibSha256
  )
  if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or
     $env:RUNNER_ENVIRONMENT -cne 'github-hosted' -or ![Environment]::Is64BitProcess){throw 'Hosted x64 CI only'}
  $bin=(Resolve-Path -LiteralPath $ExpectedBin -ErrorAction Stop).Path
  $exe=(Resolve-Path -LiteralPath $ExpectedExecutable -ErrorAction Stop).Path
  $temp=[IO.Path]::GetFullPath($env:RUNNER_TEMP).TrimEnd('\')+'\'
  if(!$bin.StartsWith($temp,[StringComparison]::OrdinalIgnoreCase) -or
     ![string]::Equals([IO.Path]::GetDirectoryName($exe),$bin,[StringComparison]::OrdinalIgnoreCase)){throw 'Unowned expected paths'}
  $expected=@{'gio-2.0-0.dll'=$GioSha256.ToUpperInvariant();'glib-2.0-0.dll'=$GlibSha256.ToUpperInvariant()}
  foreach($name in $expected.Keys){
    $file=Get-Item -LiteralPath (Join-Path $bin $name) -ErrorAction Stop
    if($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -or
       (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash -cne $expected[$name]){throw 'Candidate disk identity mismatch'}
  }
  # Two separate refreshed observations of the same live process. A changing
  # loader list is not guaranteed atomic; any exception is a failed gate.
  $start=$Child.StartTime
  for($sample=0;$sample -lt 2;$sample++){
    $Child.Refresh()
    if($Child.HasExited -or $Child.StartTime -ne $start -or
       ![string]::Equals($Child.MainModule.FileName,$exe,[StringComparison]::OrdinalIgnoreCase)){throw 'Recording child identity mismatch'}
    $modules=@($Child.Modules)
    foreach($name in $expected.Keys){
      $matches=@($modules|Where-Object {$_.ModuleName -ieq $name})
      if($matches.Count -ne 1 -or
         ![string]::Equals($matches[0].FileName,(Join-Path $bin $name),[StringComparison]::OrdinalIgnoreCase)){throw 'Loaded candidate path mismatch'}
    }
    if($sample -eq 0){Start-Sleep -Milliseconds 100}
  }
  foreach($name in $expected.Keys){
    if((Get-FileHash -LiteralPath (Join-Path $bin $name) -Algorithm SHA256).Hash -cne $expected[$name]){throw 'Candidate disk identity changed'}
  }
  if($Child.HasExited){throw 'Recording child exited during observation'}
  Write-Output 'C545D_DEMAND_LOADED_MODULES_PASS,gio=1,glib=1,exe=1,samples=2,disk_hashes=2,host_tested=0'
}
