# Called by the pinned native Windows workflow after building its owned fixture.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ServerExe,
    [Parameter(Mandatory)][string]$FFmpegPath,
    [Parameter(Mandatory)][string]$FFprobePath,
    [string]$ClassifierPath,
    [switch]$SameServer
)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or
    $env:RUNNER_ENVIRONMENT -cne 'github-hosted') { throw 'AUDIO_RECOVERY_RUNNER' }

function Wait-AudioLog([string]$Log, [string]$Pattern, [int]$Seconds, $Processes, [string]$Failure) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while ($clock.Elapsed.TotalSeconds -lt $Seconds) {
        foreach ($process in $Processes) {
            if ($process.HasExited) { throw "${Failure}_EXIT:$($process.ExitCode)" }
        }
        if ((Test-Path -LiteralPath $Log) -and
            (Select-String -LiteralPath $Log -Pattern $Pattern -CaseSensitive -Quiet)) { return }
        Start-Sleep -Milliseconds 50
    }
    throw "${Failure}_DEADLINE"
}

function Get-AudioLogMatch([string]$Log, [string]$Pattern) {
    $lines = @(Select-String -LiteralPath $Log -Pattern $Pattern -CaseSensitive)
    if ($lines.Count -ne 1) { throw "AUDIO_RECOVERY_LOG_CENSUS:$($lines.Count):$Pattern" }
    return $lines[0]
}

function Assert-AudioReadback([string]$Directory, [int]$Generation) {
    python tests/c545d_audio_admitted_readback_ci.py --generation $Generation --ffprobe $FFprobePath --ffmpeg $FFmpegPath $Directory
    if ($LASTEXITCODE -ne 0) { throw "AUDIO_RECOVERY_AUDIO_READBACK:$Generation" }
    python tests/c545d_video_fault_readback_ci.py --generation $Generation --exact-admission --ffprobe $FFprobePath --ffmpeg $FFmpegPath $Directory
    if ($LASTEXITCODE -ne 0) { throw "AUDIO_RECOVERY_VIDEO_READBACK:$Generation" }
}

$root = Join-Path $env:RUNNER_TEMP ('c545d-audio-auto-' + [guid]::NewGuid().ToString('N'))
$old = Join-Path $root 'old'
$restored = Join-Path $root 'restored'
New-Item -ItemType Directory -Path $old, $restored | Out-Null
$oldSource = Join-Path $old 'server.stdout'
$sourceLive = if($SameServer){Join-Path $root 'server-live.stdout'}else{$oldSource}
$restoreRequest = Join-Path $root 'upstream.restore'
$oldSourceCount=0
$newSource = Join-Path $restored 'server.stdout'
$workerOut = Join-Path $root 'worker.stdout'
$workerErr = Join-Path $root 'worker.stderr'
$oldErr = Join-Path $old 'worker.stderr'
$newErr = Join-Path $restored 'worker.stderr'
$cutRequest = Join-Path $old 'upstream.request'
$stop = Join-Path $root 'stop.request'
$modeKeys = @('C545D_CI_AUDIO_IDENTITY', 'C545D_CI_UPSTREAM_TRACK', 'C545D_CI_UPSTREAM_REQUEST', 'C545D_CI_UPSTREAM_RESTORE')
$saved = @{}
foreach ($key in $modeKeys) { $saved[$key] = [Environment]::GetEnvironmentVariable($key, 'Process') }
$oldServer = $newServer = $worker = $null
try {
    $env:C545D_CI_AUDIO_IDENTITY = '1'
    $env:C545D_CI_UPSTREAM_TRACK = '2'
    $env:C545D_CI_UPSTREAM_REQUEST = $cutRequest
    if($SameServer){$env:C545D_CI_UPSTREAM_RESTORE=$restoreRequest}
    else{[Environment]::SetEnvironmentVariable('C545D_CI_UPSTREAM_RESTORE',$null,'Process')}
    $oldServer = Start-Process -FilePath $ServerExe -ArgumentList 'server' -PassThru -RedirectStandardOutput $sourceLive -RedirectStandardError "$sourceLive.err"
    # Only the first server sees the injection target or request.
    foreach ($key in $modeKeys[1..3]) { [Environment]::SetEnvironmentVariable($key, $null, 'Process') }
    $sourceReady = '^C545D_FINITE_RTSP_SERVER,ready=1,loopback_only=1'
    Wait-AudioLog $sourceLive $sourceReady 30 @($oldServer) 'AUDIO_RECOVERY_OLD_SOURCE'
    $worker = Start-FrozenWorker ('"' + $root + '" --audio-auto-recovery') $workerOut $workerErr
    $workerId = $worker.Id
    Wait-AudioLog $workerErr '^C545D_NATIVE_LIVE_CHECKPOINT,upstream_observe_ready' 45 @($oldServer, $worker) 'AUDIO_RECOVERY_OLD_READY'
    New-Item -ItemType File -Path $cutRequest | Out-Null

    $sealPattern = ('^C545D_AUDIO_RECOVERY_OLD_SEALED,pid={0},closed=([1-9][0-9]*)$' -f $workerId)
    Wait-AudioLog $workerErr $sealPattern 75 @($oldServer, $worker) 'AUDIO_RECOVERY_OLD_SEAL'
    $seal = Get-AudioLogMatch $workerErr $sealPattern
    if($SameServer){
        Wait-AudioLog $sourceLive '^C545D_UPSTREAM_UNPREPARED,mask=[25],remaining=0,valid=1,publication=0$' 15 @($oldServer,$worker) 'AUDIO_RECOVERY_SOURCE_QUIESCENCE'
        $oldRows=@(Get-Content -LiteralPath $sourceLive)
        $oldSourceCount=$oldRows.Count
        $oldRows | Set-Content -LiteralPath $oldSource -Encoding utf8
        foreach($mask in @(2,5)){
            $null=Get-AudioLogMatch $oldSource "^C545D_UPSTREAM_UNPREPARED,mask=$mask,remaining=[025],valid=1,publication=0$"
        }
    }else{
        $oldServer.Kill()
        if (!$oldServer.WaitForExit(5000) -or $worker.HasExited) { throw 'AUDIO_RECOVERY_SOURCE_RESTART_BOUNDARY' }
    }
    Get-Content -LiteralPath $workerErr -TotalCount $seal.LineNumber | Set-Content -LiteralPath $oldErr -Encoding utf8
    $cut = Get-AudioLogMatch $oldSource '^C545D_UPSTREAM_SOURCE_CUT,tick_ms=([0-9]+),track=2$'
    Write-Host $cut.Line
    $cutTick = [long]$cut.Matches[0].Groups[1].Value
    $classification = Get-AudioLogMatch $oldErr '^C545D_AUDIO_RECOVERY_CLASSIFIED,audio_loss=1,tick_ms=([0-9]+)$'
    $classifiedTick = [long]$classification.Matches[0].Groups[1].Value
    $null = Get-AudioLogMatch $oldErr ('^C545D_AUDIO_RECOVERY_GRAPH,generation=1,pid={0}$' -f $workerId)
    $null = Get-AudioLogMatch $oldErr '^C545D_AUDIO_RECOVERY_DRAIN,mask=4,eos_and_queues_ok=1,recoverable=1,publication=0$'
    $sourceAudit = python tests/c545d_upstream_observation_ci.py $old --expected-track 2
    if ($LASTEXITCODE -ne 0 -or $sourceAudit -cnotmatch '^C545D_UPSTREAM_OBSERVATION,(\{.*\})$') { throw 'AUDIO_RECOVERY_SOURCE_AUDIT' }
    Write-Host $sourceAudit
    $v = $Matches[1] | ConvertFrom-Json
    if ($v.independent_suppression -ne 4 -or $v.watchdog_mask -ne 4 -or
        $v.receiver_candidate_matches -ne 1 -or $v.source_peers_progress -ne 1 -or
        ($v.pressure -band 4)) { throw 'AUDIO_RECOVERY_SOURCE_ATTRIBUTION' }

    $oldFiles = @(Get-ChildItem -LiteralPath $old -Filter '*.mp4' -File)
    if ($oldFiles.Count -ne [int]$seal.Matches[0].Groups[1].Value) { throw 'AUDIO_RECOVERY_OLD_FILE_CENSUS' }
    $hashes = @{}
    $oldAv = 0
    foreach ($file in $oldFiles) {
        $hashes[$file.FullName] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        $inventory = Get-StallInventoryStatus $file
        if ($inventory -ceq 'av') { $oldAv++ }
        elseif ($inventory -cne 'audio_empty') { throw "AUDIO_RECOVERY_OLD_INVENTORY:$inventory" }
    }
    if (!$oldAv) { throw 'AUDIO_RECOVERY_OLD_AV_MISSING' }
    Assert-AudioReadback $old 1

    if ($worker.HasExited) { throw 'AUDIO_RECOVERY_WORKER_EXIT_BEFORE_RESTART' }
    if($SameServer){
        New-Item -ItemType File -Path $restoreRequest | Out-Null
        $restorePattern='^C545D_UPSTREAM_RESTORED,tick_ms=([0-9]+),old_inactive=1,sent_audio=([1-9][0-9]*),dropped_audio=([1-9][0-9]*),publication=0$'
        Wait-AudioLog $sourceLive $restorePattern 10 @($oldServer,$worker) 'AUDIO_RECOVERY_RESTORE'
        $restore=Get-AudioLogMatch $sourceLive $restorePattern
        $restoreTick=[long]$restore.Matches[0].Groups[1].Value
        $restoreSent=[long]$restore.Matches[0].Groups[2].Value
        $restoreDropped=[long]$restore.Matches[0].Groups[3].Value
        if($restoreTick -le $classifiedTick){throw 'AUDIO_RECOVERY_RESTORE_ORDER'}
        Write-Host $restore.Line
    }else{
        $newServer = Start-Process -FilePath $ServerExe -ArgumentList 'server' -PassThru -RedirectStandardOutput $newSource -RedirectStandardError "$newSource.err"
        Wait-AudioLog $newSource $sourceReady 30 @($newServer, $worker) 'AUDIO_RECOVERY_NEW_SOURCE'
    }
    New-Item -ItemType File -Path (Join-Path $root 'verified-source.ready') | Out-Null

    Wait-AudioLog $workerErr '^C545D_NATIVE_LIVE_CHECKPOINT,operator_stop_ready' 45 @($newServer, $worker) 'AUDIO_RECOVERY_NEW_AV'
    New-Item -ItemType File -Path $stop | Out-Null
    if (!$worker.WaitForExit(90000)) { throw 'AUDIO_RECOVERY_STOP_DEADLINE' }
    if ($worker.ExitCode -ne 0) { throw "AUDIO_RECOVERY_STOP_EXIT:$($worker.ExitCode)" }
    $second = Get-AudioLogMatch $workerErr ('^C545D_AUDIO_RECOVERY_GRAPH,generation=2,pid={0}$' -f $workerId)
    Get-Content -LiteralPath $workerErr | Select-Object -Skip ($second.LineNumber - 1) | Set-Content -LiteralPath $newErr -Encoding utf8
    $firstAudio = Get-AudioLogMatch $newErr ("^C545D_AUDIO_RECOVERY_FIRST_TRANSFER,generation=2,pid=$workerId," + 'tick_ms=([0-9]+)$')
    $audioTick = [long]$firstAudio.Matches[0].Groups[1].Value
    if ($classifiedTick -le $cutTick -or $audioTick -le $classifiedTick) { throw 'AUDIO_RECOVERY_MONOTONIC_ORDER' }
    $null = Get-AudioLogMatch $newErr '^C545D_NATIVE_GATE_SEAL,generation=2,phase=2,admitted=[1-9][0-9]*/[1-9][0-9]*/[1-9][0-9]*,closed=1,recoverable=0,pass=1$'
    $null = Get-AudioLogMatch $newErr '^C545D_NATIVE_AUDIO_ADMISSION,generation=2,startup_samples_8k=[1-9][0-9]*,live_samples_8k=[1-9][0-9]*,invalid_size=0,last_mapped_pts_ns=[0-9]+,last_duration_ns=[1-9][0-9]*,pass=1$'
    $null = Get-AudioLogMatch $newErr ('^C545D_AUDIO_RECOVERY_TERMINAL,pid={0},graphs=2,pass=1$' -f $workerId)
    $fresh = @(Get-ChildItem -LiteralPath $restored -Filter '*.mp4' -File)
    if ($fresh.Count -ne 1 -or $fresh[0].Name -cne 'segment-0000000000.mp4' -or
        (Get-StallInventoryStatus $fresh[0]) -cne 'av') { throw 'AUDIO_RECOVERY_NEW_INVENTORY' }
    if($SameServer){
        if($oldServer.HasExited -or $audioTick -le $restoreTick){throw 'AUDIO_RECOVERY_SAME_SERVER_ORDER'}
        $pollDeadline=[DateTime]::UtcNow.AddSeconds(5)
        do{
            $sourceRows=@(Get-Content -LiteralPath $sourceLive)
            $post=@($sourceRows|Where-Object {$_ -cmatch '^C545D_UPSTREAM_SOURCE,tick_ms=([0-9]+),attached=[0-7],sent=[0-9]+/[0-9]+/([0-9]+),dropped=0/0/([0-9]+)$' -and [long]$Matches[1] -gt $restoreTick -and [long]$Matches[2] -gt $restoreSent -and [long]$Matches[3] -eq $restoreDropped})
            if($post.Count){break}
            if($oldServer.HasExited -or [DateTime]::UtcNow -ge $pollDeadline){throw 'AUDIO_RECOVERY_RESTORED_RTP'}
            Start-Sleep -Milliseconds 50
        }while($true)
        if(@($sourceRows|Where-Object {$_ -cmatch '^C545D_SYNC_SOURCE_(ERROR|ATTACH_FAIL)|^C545D_UPSTREAM_(ATTACH|UNPREPARED),.*valid=0,'}).Count){throw 'AUDIO_RECOVERY_SOURCE_ERROR'}
        foreach($k in 0..2){
            foreach($g in 1..2){
                $null=Get-AudioLogMatch $sourceLive "^C545D_UPSTREAM_ATTACH,track=$k,generation=$g,valid=1,publication=0$"
            }
        }
        $sourceRows|Select-Object -Skip $oldSourceCount|Set-Content -LiteralPath $newSource -Encoding utf8
    }
    Assert-AudioReadback $restored 2

    $after = @(Get-ChildItem -LiteralPath $old -Filter '*.mp4' -File)
    if ($after.Count -ne $hashes.Count) { throw 'AUDIO_RECOVERY_OLD_FILE_CENSUS_AFTER' }
    foreach ($file in $after) {
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        if ($hash -cne $hashes[$file.FullName]) { throw 'AUDIO_RECOVERY_OLD_FILE_CHANGED' }
        Write-Host "C545D_AUDIO_RECOVERY_OLD_SHA256,file=$($file.Name),sha256=$hash,unchanged=1"
    }
    if ($ClassifierPath) {
        python tests/c545d_disposition_binding_ci.py $old --classifier $ClassifierPath --ffprobe $FFprobePath --ffmpeg $FFmpegPath --phase 13
        if ($LASTEXITCODE -ne 0) { throw 'AUDIO_RETENTION_SOURCE_READBACK' }
    }
    if($SameServer){
        if($oldServer.HasExited){throw 'AUDIO_RECOVERY_SERVER_EXIT'}
        Write-Host "C545D_AUDIO_SAME_SERVER_RESTORE,server_pid=$($oldServer.Id),worker_pid=$workerId,restore_to_qualified_ms=$($audioTick-$restoreTick),source_rtp_resumed=1,continuous_source_proof=0,publication=0"
    }
    Write-Host "C545D_AUDIO_AUTO_RECOVERY_PASS,pid=$workerId,old_files=$($hashes.Count),old_av=$oldAv,new_files=1,classification_ms=$($classifiedTick - $cutTick),first_qualified_audio_ms=$($audioTick - $cutTick),same_process=1,real_camera=0,publication=0"
} finally {
    if (Test-Path -LiteralPath $workerErr) {
        Select-String -LiteralPath $workerErr -Pattern '^C545D_(AUDIO_RECOVERY_|DISPOSITION_|UPSTREAM_AUDIO_ONSET|UPSTREAM_SAFE_STOP|UPSTREAM_RX_CANDIDATE|NATIVE_(GATE_SEAL|TRACK_STALL|RECONNECT_|STOP_BOUNDARY|AUDIO_ADMISSION|LIVE_EXIT|LIVE_CHECKPOINT))' |
            ForEach-Object { Write-Host $_.Line }
    }
    foreach ($log in @($workerOut, "$sourceLive.err", "$newSource.err")) {
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 35 | Write-Host }
    }
    if($SameServer -and (Test-Path -LiteralPath $sourceLive)){
        Select-String -LiteralPath $sourceLive -Pattern '^C545D_UPSTREAM_(ATTACH|UNPREPARED|RESTORED),|^C545D_SYNC_SOURCE_(ERROR|ATTACH_FAIL)' | ForEach-Object { Write-Host $_.Line }
    }
    foreach ($process in @($worker, $newServer, $oldServer)) {
        if ($null -eq $process) { continue }
        if (!$process.HasExited) {
            $process.Kill()
            $null = $process.WaitForExit(5000)
        }
        $process.Dispose()
    }
    foreach ($key in $modeKeys) { [Environment]::SetEnvironmentVariable($key, $saved[$key], 'Process') }
}
