#Requires -Version 5.1
# CI-only paired measurement; no production qualification implied.
[CmdletBinding()]
param(
 [Parameter(Mandatory=$true)][string]$SdkRoot,
 [Parameter(Mandatory=$true)][string]$CandidateDll,
 [Parameter(Mandatory=$true)][string]$CandidateGlib,
 [Parameter(Mandatory=$true)][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedGioSha256,
 [Parameter(Mandatory=$true)][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedGlibSha256,
 [Parameter(Mandatory=$true)][string]$WatchDll,
 [Parameter(Mandatory=$true)][string]$ReferenceManifest
)
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'Hosted Windows only'}
$stockGio=Join-Path $SdkRoot 'bin/gio-2.0-0.dll'
$stockGlib=Join-Path $SdkRoot 'bin/glib-2.0-0.dll'
$ref=Get-Content -LiteralPath $ReferenceManifest -Raw|ConvertFrom-Json
$stockHash=$ref.dll_sha256.'gio-2.0-0.dll'
$stockCore=$ref.dll_sha256.'glib-2.0-0.dll'
$armScript=Join-Path $PSScriptRoot 'Measure-C545DMatchedSyncArmCI.ps1'
$all=@()
# Balanced AB/BA/AB/BA; fresh isolated stage and process per trial.
$order=@('stock','candidate','candidate','stock','stock','candidate','candidate','stock')
for($i=0;$i -lt $order.Count;$i++){
 $arm=$order[$i]
 $pair=[int][Math]::Floor($i/2)+1
 $gio=if($arm -ceq 'stock'){$stockGio}else{$CandidateDll}
 $glib=if($arm -ceq 'stock'){$stockGlib}else{$CandidateGlib}
 $gh=if($arm -ceq 'stock'){$stockHash}else{$ExpectedGioSha256}
 $ch=if($arm -ceq 'stock'){$stockCore}else{$ExpectedGlibSha256}
 Write-Output "C545D_MATCHED_SYNC_BEGIN,pair=$pair,arm=$arm"
 $rows=@(& $armScript -SdkRoot $SdkRoot -CandidateDll $gio -CandidateGlib $glib -ExpectedGioSha256 $gh -ExpectedGlibSha256 $ch -WatchDll $WatchDll -ReferenceManifest $ReferenceManifest -Arm $arm)
 $rows|Write-Output
 $summ=@($rows|Where-Object {$_ -cmatch '^C545D_RTSP_SYNC_SUMMARY,source_max_ns=\d+,recorded_max_ns=\d+,added_max_ns=\d+,elapsed_error_max_ns=\d+,markers=9$'})
 $capture=@($rows|Where-Object {$_ -cmatch "^C545D_MATCHED_SYNC_CAPTURE,arm=$arm,markers=9,output_within_100ms=[01],added_within_100ms=[01],elapsed_within_100ms=[01],release_HOLD=1$"})
 $done=@($rows|Where-Object {$_ -ceq "C545D_MATCHED_SYNC_CAPTURE_COMPLETE,arm=$arm,loaded_dual=1,route_scans=0,real_recorder=1,rtsp_two_mounts=1,mp4_decodable=1,owned_rollback=1,install_approved=0"})
 if($summ.Count -ne 1 -or $capture.Count -ne 1 -or $done.Count -ne 1){throw 'Incomplete paired arm'}
 if($summ[0] -cnotmatch '^C545D_RTSP_SYNC_SUMMARY,source_max_ns=(\d+),recorded_max_ns=(\d+),added_max_ns=(\d+),elapsed_error_max_ns=(\d+),markers=9$'){throw 'Malformed summary'}
 $all += [pscustomobject]@{pair=$pair;arm=$arm;source=[long]$Matches[1];output=[long]$Matches[2];added=[long]$Matches[3];elapsed=[long]$Matches[4]}
 if((Get-FileHash -LiteralPath $CandidateDll).Hash -cne $ExpectedGioSha256.ToUpperInvariant() -or (Get-FileHash -LiteralPath $CandidateGlib).Hash -cne $ExpectedGlibSha256.ToUpperInvariant()){throw 'Candidate changed'}
}
foreach($pair in 1..4){
 $a=@($all|Where-Object {$_.pair -eq $pair -and $_.arm -ceq 'stock'})
 $b=@($all|Where-Object {$_.pair -eq $pair -and $_.arm -ceq 'candidate'})
 if($a.Count -ne 1 -or $b.Count -ne 1){throw 'Pair coverage'}
 Write-Output "C545D_MATCHED_SYNC_DELTA,pair=$pair,source_ns=$($b[0].source-$a[0].source),output_ns=$($b[0].output-$a[0].output),added_ns=$($b[0].added-$a[0].added),elapsed_ns=$($b[0].elapsed-$a[0].elapsed)"
}
Write-Output 'C545D_MATCHED_SYNC_MATRIX_CAPTURE_PASS,pairs=4,arms=8,same_runner=1,qualification_not_implied=1,release_HOLD=1'
