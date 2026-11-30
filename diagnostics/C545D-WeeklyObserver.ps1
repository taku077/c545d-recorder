# C545D diagnostic companion v0.4.2: Windows 10 / PowerShell 5.1.
# Separate, read-only and low-frequency. No recorder injection or restart.
[CmdletBinding()]
param(
  [ValidateRange(10,600)][int]$IntervalSeconds=60,
  [string]$RootDirectory=(Join-Path $env:LOCALAPPDATA 'C545D_GStreamer\WeeklyObserver'),
  [string]$RecorderLogDirectory=(Join-Path $env:LOCALAPPDATA 'C545D_GStreamer\Logs'),
  [string]$MetadataJournalRoot=(Join-Path $env:LOCALAPPDATA 'C545D_GStreamer\MetadataV04\journal'),
  [string]$WriterReceiptRoot=(Join-Path $env:LOCALAPPDATA 'C545D_GStreamer\MetadataV04\receipts'),
  [switch]$SelfTest,
  [switch]$Once,
  [switch]$ExportNow,
  [switch]$StopObserver
)
$ErrorActionPreference='Stop'
$culture=[Globalization.CultureInfo]::InvariantCulture
$utf8=New-Object Text.UTF8Encoding($false)
$version='0.4.2'
$schema='1'
# Logical bytes of observer-owned regular files, not filesystem allocation.
# Never auto-delete completed reports or unknown files to make room.
$script:ObserverMetricLimit=200MB
$script:ObserverDailyLimit=15000000
$script:ObserverMetricCountLimit=45
$script:ObserverReportLimit=256MB
$script:ObserverReportReserve=64MB
$script:ObserverReportCountLimit=32
$columns=@('schema_version','utc_time','status','pid','start_utc',
 'private_bytes','working_set_bytes','handle_count','thread_count',
 'cpu_100ns','observer_private_bytes')
$statuses=@('OK','NOT_RUNNING','MULTIPLE_PROCESSES',
 'PROCESS_ACCESS_ERROR','PROCESS_LOOKUP_ERROR')
function UtcText([datetime]$d){$d.ToUniversalTime().ToString('o',$culture)}
function ToUtc([string]$t){
 [datetime]::ParseExact($t,'o',$culture,
   [Globalization.DateTimeStyles]::RoundtripKind).ToUniversalTime()
}
# Prospective sparse Key census contract. Deliberately not wired to the
# live collector until the native helper and its packaging are qualified.
# Use elapsed monotonic milliseconds; no burst catch-up after suspension.
function New-KeyCensusSchedule {
 [pscustomobject]@{next_ms=0L;last_ms=-1L;interval_ms=300000L}
}
function Test-KeyCensusDue($schedule,[long]$elapsedMs,$row,[bool]$enabled){
 if(-not $enabled){return $false}
 if($elapsedMs -lt 0 -or $elapsedMs -lt $schedule.last_ms -or
    $elapsedMs -gt ([long]::MaxValue-$schedule.interval_ms)){throw 'KEY_CENSUS_CLOCK_INVALID'}
 $schedule.last_ms=$elapsedMs
 if($elapsedMs -lt $schedule.next_ms){return $false}
 # Consume the opportunity even if recorder is absent/ambiguous: no retries
 # on every one-minute sample and no catch-up of missed opportunities.
 $schedule.next_ms=$elapsedMs+$schedule.interval_ms
 return ($null -ne $row -and $row.status -ceq 'OK')
}
function Convert-KeyCensusWire([byte[]]$bytes,[int]$exitCode,$row){
 # Only numeric, fixed-width little-endian v1 result; do not export raw bytes.
 $invalid=[pscustomobject]@{status='invalid_result';total=$null;keys=$null;attempts=$null;elapsed_us=$null}
 if($null -eq $row -or $row.status -cne 'OK' -or $null -eq $bytes -or $bytes.Length -ne 40){return $invalid}
 try{
   $pidExpected=[uint32]$row.pid
   $start=[uint64](ToUtc ([string]$row.start_utc)).ToFileTimeUtc()
   $wireStart=[BitConverter]::ToUInt64($bytes,8)
   $status=[BitConverter]::ToUInt32($bytes,16)
   $total=[BitConverter]::ToUInt32($bytes,20)
   $keys=[BitConverter]::ToUInt32($bytes,24)
   $attempts=[BitConverter]::ToUInt32($bytes,28)
   $us=[BitConverter]::ToUInt64($bytes,32)
   if([BitConverter]::ToUInt32($bytes,0) -ne 1 -or
      [BitConverter]::ToUInt32($bytes,4) -ne $pidExpected -or $wireStart -ne $start -or
      $attempts -lt 1 -or $attempts -gt 4){return $invalid}
   if($status -eq 1 -and $exitCode -eq 0 -and $total -gt 0 -and $keys -le $total){
     return [pscustomobject]@{status='ok';total=$total;keys=$keys;attempts=$attempts;elapsed_us=$us}
   }
   if($status -eq 0 -and $exitCode -eq 4 -and $total -eq 0 -and $keys -eq 0){
     return [pscustomobject]@{status='unavailable';total=$null;keys=$null;attempts=$attempts;elapsed_us=$us}
   }
 }catch{}
 return $invalid
}
function Get-DisabledKeyCensusSummary {
 [ordered]@{status='not_collected';scheduled_opportunities=$null;successful=$null;
   unavailable=$null;coverage_percent=$null;candidate_interval_seconds=300;
   live_helper_integrated=$false;zero_keys_inferred=$false}
}
function Get-ObserverRow {
 $now=[datetime]::UtcNow
 $p=$null;$status='NOT_RUNNING'
 try{
   $found=@(Get-Process -Name 'gst-launch-1.0' -ErrorAction SilentlyContinue)
   if($found.Count -eq 1){$status='OK';$p=$found[0]}
   elseif($found.Count -gt 1){$status='MULTIPLE_PROCESSES'}
 }catch{$status='PROCESS_LOOKUP_ERROR'}
 $pidText='';$start='';$priv='';$ws='';$handles='';$threads='';$cpu=''
 if($null -ne $p){
   try{
     $p.Refresh()
     $pidText=[string]$p.Id
     $start=UtcText $p.StartTime
     $priv=[string]$p.PrivateMemorySize64
     $ws=[string]$p.WorkingSet64
     $handles=[string]$p.HandleCount
     $threads=[string]$p.Threads.Count
     $cpu=[string]$p.TotalProcessorTime.Ticks
   }catch{
     $status='PROCESS_ACCESS_ERROR'
     $pidText='';$start='';$priv='';$ws='';$handles='';$threads='';$cpu=''
   }
 }
 $observer=''
 try{$observer=[string](Get-Process -Id $PID).PrivateMemorySize64}catch{}
 [pscustomobject][ordered]@{
   schema_version=$schema;utc_time=(UtcText $now);status=$status
   pid=$pidText;start_utc=$start;private_bytes=$priv;working_set_bytes=$ws
   handle_count=$handles;thread_count=$threads;cpu_100ns=$cpu
   observer_private_bytes=$observer
 }
}
function Assert-ObserverRow($row){
 foreach($column in $columns){
   if($null -eq $row.PSObject.Properties[$column]){throw 'SCHEMA_MISSING_FIELD'}
 }
 if($row.schema_version -ne $schema -or $statuses -notcontains $row.status){
   throw 'SCHEMA_INVALID_STATUS'
 }
 $time=ToUtc ([string]$row.utc_time)
 if($time.Year -lt 2020 -or $time.Year -gt 2100){throw 'SCHEMA_BAD_TIME'}
 $active=$row.status -eq 'OK'
 foreach($name in @('pid','private_bytes','working_set_bytes','handle_count',
                   'thread_count','cpu_100ns','observer_private_bytes')){
   $v=[string]$row.$name
   if($v -eq ''){
     if($active -and $name -ne 'observer_private_bytes'){throw 'SCHEMA_MISSING_COUNTER'}
     continue
   }
   if($v -notmatch '^\d{1,19}$'){throw 'SCHEMA_UNSAFE_COUNTER'}
   $test=0L
   if(-not [long]::TryParse($v,[ref]$test)){throw 'SCHEMA_INTEGER_OVERFLOW'}
 }
 if($active){
   if(-not $row.start_utc){throw 'SCHEMA_MISSING_START'}
   if((ToUtc ([string]$row.start_utc)) -gt $time.AddMinutes(2)){
     throw 'SCHEMA_FUTURE_PROCESS'
   }
 }elseif($row.pid -or $row.start_utc -or $row.private_bytes){
   throw 'SCHEMA_INVALID_UNAVAILABLE'
 }
}
# Scope: trusted local diagnostic directory; reject reparse points and
# unexpected entries. This does not secure against concurrent hostile renames.
function Assert-ObserverDirectory([string]$path){
 $d=New-Object IO.DirectoryInfo([IO.Path]::GetFullPath($path))
 if($d.FullName -notmatch '^[A-Za-z]:\\' -or
    ([IO.DriveInfo]::new($d.Root.FullName)).DriveType -ne [IO.DriveType]::Fixed){throw 'OBSERVER_UNSAFE_STORAGE'}
 while($null -ne $d){
   if(-not $d.Exists -or ($d.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'OBSERVER_UNSAFE_STORAGE'}
   $d=$d.Parent
 }
}
function Get-ObserverStorage([string]$dir,[string]$kind){
 Assert-ObserverDirectory $dir
 $count=0;$bytes=0L
 # Enumerate lazily and fail immediately at the policy limit; no unbounded list.
 foreach($item in [IO.DirectoryInfo]::new($dir).EnumerateFileSystemInfos()){
   if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
      ($item.Attributes -band [IO.FileAttributes]::Directory)){throw 'OBSERVER_STORAGE_UNKNOWN_ENTRY'}
   if($kind -ceq 'metrics'){
     if($item.Name -cnotmatch '^process_\d{8}\.csv$'){throw 'OBSERVER_STORAGE_UNKNOWN_ENTRY'}
     $countLimit=$script:ObserverMetricCountLimit;$byteLimit=$script:ObserverMetricLimit
     if($item.Length -gt $script:ObserverDailyLimit){throw 'OBSERVER_DAILY_LIMIT'}
   }else{
     # Crash leftovers and unknown data are preserved and block further export.
     if($item.Name -cnotmatch '^C545D_SAFE_WEEKLY_\d{8}_\d{6}_[0-9a-f]{8}\.zip$'){throw 'OBSERVER_STORAGE_UNKNOWN_ENTRY'}
     $countLimit=$script:ObserverReportCountLimit;$byteLimit=$script:ObserverReportLimit
   }
   $count++;$bytes+=$item.Length
   if($count -gt $countLimit -or $bytes -gt $byteLimit){throw 'OBSERVER_STORAGE_LIMIT'}
 }
 return [pscustomobject]@{Count=$count;Bytes=$bytes}
}
function Save-ObserverRow($row,[string]$root){
 Assert-ObserverRow $row
 $dir=Join-Path $root 'metrics'
 if(-not(Test-Path -LiteralPath $dir)){New-Item -ItemType Directory -Path $dir -Force|Out-Null}
 $day=(ToUtc ([string]$row.utc_time)).ToString('yyyyMMdd',$culture)
 $name=Join-Path $dir ('process_'+$day+'.csv')
 $usage=Get-ObserverStorage $dir 'metrics'
 $present=Test-Path -LiteralPath $name
 $lines=@($row | Select-Object -Property $columns | ConvertTo-Csv -NoTypeInformation)
 if($lines.Count -ne 2){throw 'OBSERVER_ROW_SERIALIZATION'}
 $encoding=New-Object Text.UTF8Encoding($false)
 $text=if($present){$lines[1]+[Environment]::NewLine}else{($lines -join [Environment]::NewLine)+[Environment]::NewLine}
 $data=$encoding.GetBytes($text)
 $current=0L
 if($present){
   $file=Get-Item -LiteralPath $name -Force
   if($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'OBSERVER_UNSAFE_STORAGE'}
   $current=$file.Length
 }elseif($usage.Count -ge $script:ObserverMetricCountLimit){throw 'OBSERVER_STORAGE_LIMIT'}
 if($current+$data.Length -gt $script:ObserverDailyLimit -or
    $usage.Bytes+$data.Length -gt $script:ObserverMetricLimit){throw 'OBSERVER_STORAGE_LIMIT'}
 $mode=if($present){[IO.FileMode]::Open}else{[IO.FileMode]::CreateNew}
 $stream=[IO.File]::Open($name,$mode,[IO.FileAccess]::Write,[IO.FileShare]::Read)
 try{
   if($stream.Length -ne $current){throw 'OBSERVER_METRIC_CHANGED'}
   $stream.Position=$stream.Length
   $stream.Write($data,0,$data.Length)
 }finally{$stream.Dispose()}
}
function Read-ValidRows([string]$root,[datetime]$begin,[datetime]$end){
 $result=New-Object 'Collections.Generic.List[object]'
 $dir=Join-Path $root 'metrics'
 if(-not(Test-Path -LiteralPath $dir)){return $result}
 $files=@(Get-ChildItem -LiteralPath $dir -Filter 'process_*.csv' -File)
 if($files.Count -gt 45){throw 'TOO_MANY_DAILY_FILES'}
 foreach($file in $files){
   if($file.Name -notmatch '^process_\d{8}\.csv$' -or $file.Length -gt 15000000){
     throw 'UNEXPECTED_DAILY_METRICS_FILE'
   }
   foreach($row in @(Import-Csv -LiteralPath $file.FullName -Encoding UTF8)){
     Assert-ObserverRow $row
     $t=ToUtc ([string]$row.utc_time)
     if($t -ge $begin -and $t -le $end){
       if($result.Count -ge 50000){throw 'REPORT_TOO_MANY_ROWS'}
       $clean=[ordered]@{}
       foreach($name in $columns){$clean[$name]=[string]$row.$name}
       $result.Add([pscustomobject]$clean)
     }
   }
 }
 return $result
}
# Passive source: existing finalized-file renamer's timestamped log ONLY.
# We never enumerate, open, probe or rename any video file from this observer.
# Extract allowlisted event names and integer counts; discard all log payload.
function Read-NamerEvents([string]$directory,[datetime]$begin,[datetime]$end){
 $events=New-Object 'System.Collections.Generic.List[object]'
 $result=[pscustomobject]@{
   status='not_found';events=$events
   renamed=0;deferred=0;watcher_losses=0;watcher_errors=0;scan_lines=0
 }
 $path=Join-Path $directory 'Filename_Rename.log'
 if(-not(Test-Path -LiteralPath $path -PathType Leaf)){return $result}
 $stream=$null;$reader=$null
 try{
   $file=Get-Item -LiteralPath $path -Force -ErrorAction Stop
   if($file.Length -gt 8MB){$result.status='source_too_large';return $result}
   if(($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){
     $result.status='source_reparse_rejected';return $result
   }
   $stream=[IO.File]::Open($file.FullName,[IO.FileMode]::Open,
     [IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
   $reader=New-Object IO.StreamReader($stream,[Text.Encoding]::UTF8,$true)
   $result.status='complete'
   while(($line=$reader.ReadLine()) -ne $null){
     $result.scan_lines++
     if($result.scan_lines -gt 100000){
       $result.status='scan_limit';break
     }
     if($line.Length -gt 8192){continue}
     $m=[regex]::Match($line,
       '^(?<time>\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)  (?<event>Renamed \(closed\): |Rename deferred \(|WARNING: FileSystemWatcher lost events \(|Watcher shutdown grace expired|ERROR event watcher:)')
     if(-not $m.Success){continue}
     try{
       $stamp=[datetime]::ParseExact($m.Groups['time'].Value,
         'yyyy-MM-dd HH:mm:ss',$culture,
         [Globalization.DateTimeStyles]::AssumeLocal).ToUniversalTime()
     }catch{continue}
     if($stamp -lt $begin -or $stamp -ge $end){continue}
     $kind='';$number=1
     $label=$m.Groups['event'].Value
     if($label -eq 'Renamed (closed): '){
       $kind='MP4_RENAME_AFTER_CLOSED';$result.renamed++
     }elseif($label -eq 'Rename deferred ('){
       $kind='MP4_RENAME_DEFERRED';$result.deferred++
     }elseif($label -eq 'WARNING: FileSystemWatcher lost events ('){
       $n=[regex]::Match($line.Substring($m.Length),'^\d{1,6}\)')
       if(-not $n.Success){continue}
       $number=[int]($n.Value.TrimEnd(')'))
       $kind='MP4_WATCHER_LOST_EVENTS';$result.watcher_losses+=$number
     }elseif($label -eq 'Watcher shutdown grace expired'){
       $kind='MP4_WATCHER_SHUTDOWN_TIMEOUT';$result.watcher_errors++
     }elseif($label -eq 'ERROR event watcher:'){
       $kind='MP4_WATCHER_ERROR';$result.watcher_errors++
     }else{continue}
     if($events.Count -ge 20000){$result.status='event_limit';break}
     $events.Add([pscustomobject][ordered]@{
       utc_time=UtcText $stamp;event=$kind;count=$number
     })
   }
   if($result.status -ne 'complete'){
     $events.Clear()
     $result.renamed=0;$result.deferred=0
     $result.watcher_losses=0;$result.watcher_errors=0
   }
 }catch{
   $result.status='source_unreadable'
   $events.Clear()
   $result.renamed=0;$result.deferred=0
   $result.watcher_losses=0;$result.watcher_errors=0
 }finally{
   if($reader){$reader.Dispose()}
   elseif($stream){$stream.Dispose()}
 }
 return $result
}
# Existing RecordGUIWorker.ps1 transcribes stdout into Recording_*.txt.
# Every line is NOT timestamped: ONLY source-file LastWriteTimeUtc is used to
# select a recording SESSION, never to timestamp an exit/reconnect/EOS event.
# A log which did not reach "Windows PowerShell transcript end" cannot prove
# a fully completed session: it remains incomplete_or_active.
# This parser returns only fixed numeric/count/enum fields; no raw lines,
# PIDs, filenames, local paths, RTSP addresses or exception messages.
function Read-WorkerSessions([string]$directory,[datetime]$begin,[datetime]$end){
 $sessions=New-Object 'System.Collections.Generic.List[object]'
 $result=[pscustomobject]@{
   status='not_found'; sessions=$sessions; files_seen=0
   completed_sessions=0; incomplete_sessions=0
   eos_reported=0; policy_reconnect=0; unexpected_exit=0
   nonzero_exit=0
 }
 if(-not(Test-Path -LiteralPath $directory -PathType Container)){
   return $result
 }
 try{
   $files=@(Get-ChildItem -LiteralPath $directory -Filter 'Recording_*.txt' -File -ErrorAction Stop)
 }catch{$result.status='source_enumeration_error';return $result}
 if($files.Count -gt 100){$result.status='source_count_limit';return $result}
 $result.status='complete'
 foreach($file in $files){
   if($file.Name -cnotmatch '^Recording_\d{8}_\d{6}_\d{1,10}\.txt$'){continue}
   # Snapshot selection uses file mtime only; session events have no clock.
   if($file.LastWriteTimeUtc -lt $begin -or $file.LastWriteTimeUtc -ge $end){continue}
   if($sessions.Count -ge 80){$result.status='session_count_limit';break}
   $result.files_seen++
   $state='incomplete_or_active'
   $launch=0;$returned=0;$policyReconnect=0;$unexpected=0;$nonzero=0
   $eos=0;$stopMarkerRc0=$false;$stopPolicy=$false;$transcriptEnd=$false
   $scan=0;$stream=$null;$reader=$null
   if($file.Length -gt 8MB){$state='source_too_large'}
   elseif(($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){
     $state='source_reparse_rejected'
   }else{
     try{
       $stream=[IO.File]::Open($file.FullName,[IO.FileMode]::Open,
         [IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
       $reader=New-Object IO.StreamReader($stream,[Text.Encoding]::UTF8,$true)
       while(($line=$reader.ReadLine()) -ne $null){
         $scan++
         if($scan -gt 100000){$state='line_limit';break}
         if($line.Length -gt 8192){continue}
         # Source markers defined in Record.ps1, not arbitrary stderr text.
         if($line -cmatch '^GStreamer launching \(EOS enabled\); attempt=([1-9]\d{0,5})\s*$'){
           $launch++;$stopMarkerRc0=$false;$stopPolicy=$false
         }elseif($line -cmatch '^GStreamer returned; exitCode=(-?\d{1,10}); stopMarker=(True|False); consoleCtrlCEvents=(\d{1,8})\s*$'){
           $value=0
           if(-not [int]::TryParse($matches[1],[ref]$value)){
             $state='invalid_exit_code';break
           }
           $returned++;$stopMarkerRc0=($value -eq 0 -and $matches[2] -ceq 'True')
           $stopPolicy=$false
           if($value -ne 0){$nonzero++}
           if($matches[2] -ceq 'False'){$unexpected++}
         }elseif($line -cmatch '^Recorder exit policy: (stop|reconnect)\s*$'){
           if($matches[1] -ceq 'reconnect'){$policyReconnect++}
           $stopPolicy=$matches[1] -ceq 'stop'
         }elseif($line -ceq 'Recording stopped by GUI; GStreamer EOS completed.'){
           # Require BOTH an explicitly authorized stop with rc0, and
           # a source policy=stop in the same session. Never count alone.
           if($stopMarkerRc0 -and $stopPolicy){
             $eos++;$stopMarkerRc0=$false;$stopPolicy=$false
           }
         }elseif($line -ceq 'Windows PowerShell transcript end'){
           $transcriptEnd=$true
         }
       }
       if($state -eq 'incomplete_or_active' -and $transcriptEnd){
         $state='complete'
       }
     }catch{$state='source_unreadable'}
     finally{
       if($reader){$reader.Dispose()}
       elseif($stream){$stream.Dispose()}
     }
   }
   # A partial or failed source is NOT proof of any outcome; hide counters
   # rather than silently classify the absent events as zero.
   if($state -ne 'complete'){
     $launch=0;$returned=0;$policyReconnect=0
     $unexpected=0;$nonzero=0;$eos=0
     $result.incomplete_sessions++
   }else{
     $result.completed_sessions++
     $result.eos_reported+=$eos
     $result.policy_reconnect+=$policyReconnect
     $result.unexpected_exit+=$unexpected
     $result.nonzero_exit+=$nonzero
   }
   $sessions.Add([pscustomobject][ordered]@{
     source_last_write_utc=UtcText $file.LastWriteTimeUtc
     session_index=$sessions.Count+1
     source_status=$state
     launch_count=$launch
     gst_return_count=$returned
     authorized_eos_reported_count=$eos
     reconnect_policy_count=$policyReconnect
     exit_without_stop_marker_count=$unexpected
     nonzero_exit_count=$nonzero
     event_time_resolution='session_only'
   })
 }
 # A directory with no qualifying (session,mtime) file is not evidence of
 # error-free operation. An unfinished transcript means partial coverage.
 if($result.status -eq 'complete'){
   if($result.files_seen -eq 0){$result.status='no_sessions_in_window'}
   elseif($result.incomplete_sessions -gt 0){$result.status='partial_or_active'}
 }
 return $result
}

# Load exactly once, only when report sources exist. No sampling-loop compilation.
$script:metadataReportLoadAttempted=$false
function Initialize-MetadataReportTypes {
    if(-not $script:metadataReportLoadAttempted){
        $script:metadataReportLoadAttempted=$true
        try{
            Add-Type -Path @((Join-Path $PSScriptRoot 'C545DMetadataJournalV04.cs'),(Join-Path $PSScriptRoot 'C545DMetadataWriterV04.cs')) -ErrorAction Stop
        }catch{}
    }
    return [bool](('C545DMetadataJournalV04' -as [type]) -and ('C545DWriterReceipts' -as [type]))
}

# Read-only v0.4 report adapter.
# Source is typed bounded journal; never copy raw journal bytes into ZIP.
function Read-C545DMetadataReport([string]$journal,[datetime]$begin,[datetime]$end,$namer){
    $rows=New-Object 'System.Collections.Generic.List[object]'
    $result=[pscustomobject]@{
        status='not_found';rows=$rows;invalid_slots=0;busy_slots=0;saturated_slots=0;recovered_slots=0
        matches=0;mismatches=0;unknown=0;count_difference='not_classified'
        coverage='not_proven'
    }
    if($journal -and (Test-Path -LiteralPath $journal -PathType Container)){
        try{
            if(-not (Initialize-MetadataReportTypes)){throw 'METADATA_READER_UNAVAILABLE'}
            $snap=[C545DMetadataJournalV04]::ReadWindow($journal,$begin.ToUniversalTime(),$end.ToUniversalTime())
            $result.status=$snap.Status
            $result.invalid_slots=$snap.InvalidSlots
            $result.busy_slots=$snap.BusySlots
            $result.saturated_slots=$snap.SaturatedSlots
            $result.recovered_slots=$snap.RecoveredSlots
            foreach($r in $snap.Rows){
                $rows.Add([pscustomobject][ordered]@{
                    publication_utc=UtcText $r.Utc
                    metadata_status=$r.Status;duration_ms=$r.DurationMs
                    video_tracks=$r.VideoTracks;audio_tracks=$r.AudioTracks
                    width=$r.Width;height=$r.Height;fps_num=$r.FpsNum;fps_den=$r.FpsDen
                    sample_rate=$r.SampleRate;channels=$r.Channels
                    video_h264=$r.H264;audio_aac=$r.Aac
                })
                if($r.Status -eq 'profile_match_metadata_only'){$result.matches++}
                elseif($r.Status -eq 'profile_mismatch'){$result.mismatches++}
                else{$result.unknown++}
            }
            # Aggregate only. Count agreement is not per-event identity or proof
            # of complete coverage, especially near the reporting boundary.
            if($namer.status -eq 'complete' -and $snap.Status -in @('coverage_unverified','no_events_coverage_unverified')){
                $result.count_difference=[int]$namer.renamed-$rows.Count
            }
        }catch{
            $result.status='reader_unavailable';$rows.Clear()
            $result.matches=0;$result.mismatches=0;$result.unknown=0
            $result.count_difference='not_classified'
        }
    }
    return $result
}
function Write-C545DMetadataCsv($metadata,[string]$path){
    $fields=@('publication_utc','metadata_status','duration_ms','video_tracks','audio_tracks',
      'width','height','fps_num','fps_den','sample_rate','channels','video_h264','audio_aac')
    if($metadata.rows.Count -gt 0){
        $metadata.rows | Select-Object -Property $fields |
          Export-Csv -LiteralPath $path -NoTypeInformation -Encoding UTF8
    }else{
        [IO.File]::WriteAllText($path,($fields -join ',')+[Environment]::NewLine,$utf8)
    }
}

# Whole-run counters only, never interpreted as exact totals inside report dates.
function Read-C545DWriterReport([string]$root,[datetime]$begin,[datetime]$end){
    $rows=New-Object 'System.Collections.Generic.List[object]'
    $r=[pscustomobject]@{status='not_found';rows=$rows;completed=0;unfinished=0;invalid=0;busy=0;capacity='unavailable';empty=-1;reusable=-1;recent=-1;preserved=-1}
    if(-not $root -or -not(Test-Path -LiteralPath $root -PathType Container)){return $r}
    try{
        if(-not (Initialize-MetadataReportTypes)){throw 'METADATA_READER_UNAVAILABLE'}
        $s=[C545DWriterReceipts]::ReadWindow($root,$begin.ToUniversalTime(),$end.ToUniversalTime())
        $r.status=$s.Status;$r.completed=$s.CompletedRuns;$r.unfinished=$s.UnfinishedRuns
        $r.invalid=$s.InvalidSlots;$r.busy=$s.BusySlots
        if($s.CapacityObserved){
            $r.empty=$s.EmptySlots;$r.reusable=$s.ReusableSlots;$r.recent=$s.RecentFinalSlots;$r.preserved=$s.PreservedUnfinishedSlots
            $r.capacity=if($s.EmptySlots+$s.ReusableSlots -eq 0){'no_observed_available_slots'}else{'observed_available_not_reserved'}
        }
        foreach($e in $s.Rows){
            $state='unfinished_or_active';$endText='';$accepted='unknown';$rejected='unknown'
            $saved='unknown';$failed='unknown';$recovered='unknown'
            if($e.Final){
                $state='final_counters_saved';$endText=UtcText $e.EndUtc
                $accepted=$e.Accepted;$rejected=$e.Rejected;$saved=$e.Saved;$failed=$e.Failed;$recovered=$e.Recovered
            }
            $rows.Add([pscustomobject][ordered]@{
                start_utc=UtcText $e.StartUtc;end_utc=$endText;state=$state
                accepted=$accepted;rejected=$rejected;saved=$saved;failed=$failed;recovered=$recovered
                counter_scope='whole_run_not_report_window'
            })
        }
    }catch{
        $r.status='reader_unavailable';$rows.Clear()
        $r.completed=0;$r.unfinished=0;$r.invalid=0;$r.busy=0
        $r.capacity='unavailable';$r.empty=-1;$r.reusable=-1;$r.recent=-1;$r.preserved=-1
    }
    return $r
}
function Write-C545DWriterCsv($report,[string]$path){
    $fields=@('start_utc','end_utc','state','accepted','rejected','saved','failed','recovered','counter_scope')
    if($report.rows.Count -gt 0){
        $report.rows | Select-Object -Property $fields | Export-Csv -LiteralPath $path -NoTypeInformation -Encoding UTF8
    }else{
        [IO.File]::WriteAllText($path,($fields -join ',')+[Environment]::NewLine,$utf8)
    }
}

# Current on-disk package only. Never attribute historical samples to this snapshot.
# Fixed paths, no raw manifest or private path copied, no executable launched.
function Test-IdentityLocalPath([string]$path){
    if($path -notmatch '^[A-Za-z]:\\'){return $false}
    $d=New-Object IO.DirectoryInfo([IO.Path]::GetFullPath($path))
    if((New-Object IO.DriveInfo($d.Root.FullName)).DriveType -ne [IO.DriveType]::Fixed){return $false}
    while($d){
        if(-not $d.Exists -or ($d.Attributes -band [IO.FileAttributes]::ReparsePoint)){return $false}
        $d=$d.Parent
    }
    return $true
}
function Read-PackageIdentity {
    $r=[ordered]@{status='not_found';source_commit='unknown';manifest_observer_version='unknown';
        checked_files=0;matched_files=0;scope='export_time_disk_snapshot_only';
        report_window_attribution='not_proven';loaded_runtime_identity='not_collected';
        authenticity='not_proven';observed_utc=UtcText ([datetime]::UtcNow)}
    try{
        $package=Split-Path -Parent $PSScriptRoot
        $manifestPath=Join-Path $package 'BUILD_IDENTITY.json'
        if(-not(Test-Path -LiteralPath $manifestPath -PathType Leaf)){return $r}
        if(-not(Test-IdentityLocalPath $package)){$r.status='path_rejected';return $r}
        $item=Get-Item -LiteralPath $manifestPath
        if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $item.Length -gt 16384){
            $r.status='manifest_rejected';return $r
        }
        $stream=$null
        try{
            $stream=[IO.File]::Open($manifestPath,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
            if($stream.Length -le 0 -or $stream.Length -gt 16384){throw 'IDENTITY_SIZE'}
            $reader=New-Object IO.StreamReader($stream)
            try{$raw=$reader.ReadToEnd()}finally{$reader.Dispose()}
        }finally{if($stream){$stream.Dispose()}}
        $m=ConvertFrom-Json -InputObject $raw -ErrorAction Stop
        $expected=@('C545D_Recorder.exe','Record.ps1','RecordGUIWorker.ps1','SegmentNamer.ps1','SegmentNamerWorker.ps1',
          'diagnostics/C545D-WeeklyObserver.ps1','plugins/gstc545dsei.dll','diagnostics/C545DClosedProbeV04.cs',
          'diagnostics/C545DMetadataJournalV04.cs','diagnostics/C545DMetadataWriterV04.cs',
          'diagnostics/C545D-MetadataClassifierV04.ps1','diagnostics/C545D-MetadataIntegrationV04.ps1')
        if($m.schema_version -ne 1 -or $m.source_commit -isnot [string] -or
           $m.source_commit -cnotmatch '\A[0-9a-f]{40}\z' -or $m.observer_version -cnotin @('0.4.0','0.4.1','0.4.2') -or
           $m.metadata_candidate_version -cne '0.4.0' -or $m.metadata_default_enabled -ne 0 -or
           $m.host_runtime_verified -ne 0 -or @($m.files.PSObject.Properties).Count -ne $expected.Count){
            $r.status='manifest_rejected';return $r
        }
        foreach($name in $expected){
            $p=$m.files.PSObject.Properties[$name]
            if($null -eq $p -or $p.Value -isnot [string] -or $p.Value -notmatch '\A[0-9A-Fa-f]{64}\z'){
                $r.status='manifest_rejected';return $r
            }
        }
        $total=0L
        foreach($name in $expected){
            $file=Join-Path $package $name
            if(-not(Test-IdentityLocalPath (Split-Path -Parent $file))){
                $r.status='file_unavailable';return $r
            }
            $item=Get-Item -LiteralPath $file -ErrorAction Stop
            if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
               $item.Length -gt 67108864){$r.status='file_rejected';return $r}
            $total+=$item.Length
            if($total -gt 134217728){$r.status='size_limit';return $r}
            $beforeLength=$item.Length;$beforeWrite=$item.LastWriteTimeUtc
            $actual=(Get-FileHash -LiteralPath $file -Algorithm SHA256 -ErrorAction Stop).Hash
            $after=Get-Item -LiteralPath $file -ErrorAction Stop
            if($after.Length -ne $beforeLength -or $after.LastWriteTimeUtc -ne $beforeWrite){
                $r.status='file_changed';return $r
            }
            $r.checked_files++
            if($actual -ieq $m.files.PSObject.Properties[$name].Value){$r.matched_files++}
        }
        if($r.matched_files -ne $expected.Count){$r.status='hash_mismatch';return $r}
        $r.status='manifest_hashes_match'
        $r.source_commit=$m.source_commit
        $r.manifest_observer_version=[string]$m.observer_version
    }catch{$r.status='reader_unavailable'}
    return $r
}

# Read-only export-time observation of a uniquely named GStreamer process.
# A process name alone is NOT proof of recorder ownership. Hashes refer to
# files at reported module paths, not bytes mapped in the live process.
function Read-GStreamerRuntimeIdentity {
    $pins=[ordered]@{
        'gio-2.0-0.dll'='A875107C180FB248236D1E96E14F362F117124DF2FEE1237FA2142B7B363941B'
        'glib-2.0-0.dll'='CAF29CFC1467E3A3E5E91F0F649BD7A501107D9B3C32A2866B08E2ECFA209E3E'
        'gobject-2.0-0.dll'='811DAB4B420E520D91AC3FE5202975CC90CAF2C53EF2F8F0FCE8F8588A735C7A'
        'gmodule-2.0-0.dll'='86BE81A7011EC07E1992CE7A742AD881A80AE38583BBCFFBF973498D4748DAC5'
        'intl-8.dll'='2EF6A23F712FD7B9BF72B2FEF1A1FD5CDE27BA88F7D164E9E6DE18936C1F51B0'
        'z-1.dll'='B84851F9084247F466C076EE993BD5A92F3462466C4877B5C4ECC4125743A060'
    }
    $r=[ordered]@{status='unknown';observed_utc=UtcText ([datetime]::UtcNow);
        scope='export_time_unique_process_name_only';recorder_ownership='not_proven';
        report_window_attribution='not_proven';mapped_bytes_identity='not_collected';
        sdk_reference='gstreamer-1.0-msvc-x86_64-1.28.8';process_count=0;
        executable_version_on_disk='unknown';observed_modules=0;matched_disk_files=0;modules=[ordered]@{}}
    foreach($name in $pins.Keys){$r.modules[$name]='unknown'}
    $found=@();$again=@()
    try{
        if(-not [Environment]::Is64BitProcess){$r.status='requires_64bit_observer';return $r}
        $found=@([Diagnostics.Process]::GetProcessesByName('gst-launch-1.0'))
        $r.process_count=$found.Count
        if($found.Count -eq 0){$r.status='no_process';return $r}
        if($found.Count -ne 1){$r.status='ambiguous_process';return $r}
        $p=$found[0];$start=$p.StartTime.ToUniversalTime().Ticks
        $p.Refresh()
        $exe=$p.MainModule.FileName
        if([IO.Path]::GetFileName($exe) -ine 'gst-launch-1.0.exe' -or
           -not(Test-IdentityLocalPath (Split-Path -Parent $exe))){
            $r.status='executable_path_rejected';return $r
        }
        $exeInfo=Get-Item -LiteralPath $exe -ErrorAction Stop
        if(($exeInfo.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $exeInfo.Length -gt 67108864){
            $r.status='executable_rejected';return $r
        }
        $v=[Diagnostics.FileVersionInfo]::GetVersionInfo($exe)
        $version=('{0}.{1}.{2}.{3}' -f $v.FileMajorPart,$v.FileMinorPart,$v.FileBuildPart,$v.FilePrivatePart)
        $initial=@{}
        $mods=@($p.Modules)
        if($mods.Count -gt 4096){$r.status='module_limit';return $r}
        foreach($name in $pins.Keys){
            $hits=@($mods|Where-Object {$_.ModuleName -ieq $name})
            if($hits.Count -gt 1){$r.status='ambiguous_module';return $r}
            if($hits.Count -eq 1){$initial[$name]=$hits[0].FileName}
        }
        $states=[ordered]@{};$matched=0;$total=0L
        foreach($name in $pins.Keys){
            $states[$name]='not_observed'
            if(-not $initial.ContainsKey($name)){continue}
            $states[$name]='observed_disk_unavailable'
            try{
                $path=$initial[$name]
                if([IO.Path]::GetFileName($path) -ine $name -or
                   -not(Test-IdentityLocalPath (Split-Path -Parent $path))){continue}
                $item=Get-Item -LiteralPath $path -ErrorAction Stop
                if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                   $item.Length -gt 67108864){continue}
                $total+=$item.Length
                if($total -gt 134217728){continue}
                $len=$item.Length;$write=$item.LastWriteTimeUtc
                $hash=(Get-FileHash -LiteralPath $path -Algorithm SHA256 -ErrorAction Stop).Hash
                $after=Get-Item -LiteralPath $path -ErrorAction Stop
                if($after.Length -ne $len -or $after.LastWriteTimeUtc -ne $write){continue}
                if($hash -ieq $pins[$name]){$states[$name]='observed_disk_reference_match';$matched++}
                else{$states[$name]='observed_disk_reference_mismatch'}
            }catch{}
        }
        # Recheck process identity and the target module paths after IO.
        $again=@([Diagnostics.Process]::GetProcessesByName('gst-launch-1.0'))
        if($again.Count -ne 1 -or $again[0].Id -ne $p.Id -or
           $again[0].StartTime.ToUniversalTime().Ticks -ne $start -or $p.HasExited){
            $r.status='process_changed';return $r
        }
        $p.Refresh()
        if($p.MainModule.FileName -ine $exe){$r.status='process_changed';return $r}
        $final=@($p.Modules)
        if($final.Count -gt 4096){$r.status='module_limit';return $r}
        foreach($name in $pins.Keys){
            $hits=@($final|Where-Object {$_.ModuleName -ieq $name})
            if($initial.ContainsKey($name)){
                if($hits.Count -ne 1 -or $hits[0].FileName -ine $initial[$name]){
                    $r.status='modules_changed';return $r
                }
            }elseif($hits.Count -ne 0){$r.status='modules_changed';return $r}
        }
        if($p.HasExited){$r.status='process_changed';return $r}
        $r.status='observed'
        $r.modules=$states;$r.observed_modules=$initial.Count;$r.matched_disk_files=$matched
        if($version -match '^\d{1,5}\.\d{1,5}\.\d{1,5}\.\d{1,5}$' -and $version -ne '0.0.0.0'){
            $r.executable_version_on_disk=$version
        }
    }catch{$r.status='observation_unavailable'}
    finally{foreach($p0 in @($found)+@($again)){try{$p0.Dispose()}catch{}}}
    return $r
}

# Additive report-only analysis. Historical v1 daily CSVs remain untouched.
# CPU percent is one logical processor=100%, not Task Manager host percent.
# Only adjacent valid same-PID/start samples with gap<=90s contribute to CPU.
function Get-ReportProcessTrends($rows,[datetime]$begin,[datetime]$end,$media=$null){
 # Rename timestamps are publication events, not mux boundaries or ownership evidence.
 $renameStatus='source_unavailable'
 $renameTimes=@()
 if($null -ne $media -and $media.status -eq 'complete' -and
    $media.watcher_losses -eq 0 -and $media.watcher_errors -eq 0){
   $renameTimes=@($media.events | Where-Object event -eq 'MP4_RENAME_AFTER_CLOSED' |
     ForEach-Object {ToUtc ([string]$_.utc_time)} | Sort-Object)
   $renameStatus='observed_log_only'
 }
 $ordered=@($rows | Sort-Object utc_time)
 $valid=@($ordered | Where-Object status -eq 'OK')
 $groups=@($valid | Group-Object -Property pid,start_utc)
 $result=New-Object 'Collections.Generic.List[object]'
 $gapCount=0;$maxGap=0.0;$duplicate=0;$transitions=0
 $prev=$null;$prevTime=$null;$adjacent=@{}
 foreach($row in $ordered){
   $t=ToUtc ([string]$row.utc_time)
   if($null -ne $prev){
     $dt=($t-$prevTime).TotalSeconds
     if($dt -le 0){$duplicate++}
     if($dt -gt 90){$gapCount++}
     $maxGap=[Math]::Max($maxGap,$dt)
     if($row.status -eq 'OK' -and $prev.status -eq 'OK' -and
        ($row.pid -ne $prev.pid -or $row.start_utc -ne $prev.start_utc)){$transitions++}
     if($dt -gt 0 -and $dt -le 90 -and $row.status -eq 'OK' -and $prev.status -eq 'OK' -and
        $row.pid -eq $prev.pid -and $row.start_utc -eq $prev.start_utc){
       $adjacent[[string]$row.utc_time]=[string]$prev.utc_time
     }
   }
   $prev=$row;$prevTime=$t
 }
 if($groups.Count -gt 512){throw 'REPORT_TOO_MANY_PROCESS_IDENTITIES'}
 foreach($group in $groups){
   $g=@($group.Group | Sort-Object utc_time)
   $first=$g[0];$last=$g[-1]
   $t0=ToUtc ([string]$first.utc_time)
   $start=ToUtc ([string]$first.start_utc)
   $span=((ToUtc ([string]$last.utc_time))-$t0).TotalHours
   $warm=@($g | Where-Object { ((ToUtc ([string]$_.utc_time))-$start).TotalMinutes -ge 15 })
   $slopes=[ordered]@{private_bytes_per_hour=$null;handles_per_hour=$null}
   if($warm.Count -ge 3){
     $n=0.0;$sx=0.0;$xx=0.0;$sy=0.0;$xy=0.0;$sh=0.0;$xh=0.0
     $origin=ToUtc ([string]$warm[0].utc_time)
     foreach($row in $warm){
       $x=((ToUtc ([string]$row.utc_time))-$origin).TotalHours
       $y=[double]$row.private_bytes;$hh=[double]$row.handle_count
       $n++;$sx+=$x;$xx+=$x*$x;$sy+=$y;$xy+=$x*$y;$sh+=$hh;$xh+=$x*$hh
     }
     $den=$n*$xx-$sx*$sx
     if($den -gt 0){
       $slopes.private_bytes_per_hour=[Math]::Round(($n*$xy-$sx*$sy)/$den,3)
       $slopes.handles_per_hour=[Math]::Round(($n*$xh-$sx*$sh)/$den,3)
     }
   }
   $cpuTicks=0.0;$cpuSeconds=0.0;$cpuIntervals=0;$badCpu=0;$jumps=0
   $phases=New-Object 'int[]' 60
   $jumpHandles=0L;$jumpPrivate=0L;$nearRename=0;$eligibleRename=0;$renameIndex=0
   $nearestSeconds=$null
   $previous=$null
   foreach($row in $g){
     $t=ToUtc ([string]$row.utc_time)
     if($null -ne $previous){
       $dt=($t-(ToUtc ([string]$previous.utc_time))).TotalSeconds
       $dc=[long]$row.cpu_100ns-[long]$previous.cpu_100ns
       if($dt -gt 0 -and $dt -le 90 -and $adjacent.ContainsKey([string]$row.utc_time) -and
          $adjacent[[string]$row.utc_time] -ceq [string]$previous.utc_time){
         if($dc -ge 0){$cpuTicks+=$dc;$cpuSeconds+=$dt;$cpuIntervals++}else{$badCpu++}
         $dh=[long]$row.handle_count-[long]$previous.handle_count
         if($dh -gt 100){
           $jumps++
           $jumpHandles+=$dh
           $jumpPrivate+=([long]$row.private_bytes-[long]$previous.private_bytes)
           # Exclude incomplete +/-90s report-boundary windows. Linear scan of
           # sorted publication timestamps, restarted for each process identity.
           if($renameStatus -eq 'observed_log_only' -and
              $t.AddSeconds(-90) -ge $begin -and $t.AddSeconds(90) -lt $end){
             $eligibleRename++
             while($renameIndex -lt $renameTimes.Count -and $renameTimes[$renameIndex] -lt $t){$renameIndex++}
             $distance=[double]::PositiveInfinity
             if($renameIndex -lt $renameTimes.Count){$distance=[Math]::Min($distance,($renameTimes[$renameIndex]-$t).TotalSeconds)}
             if($renameIndex -gt 0){$distance=[Math]::Min($distance,($t-$renameTimes[$renameIndex-1]).TotalSeconds)}
             if($distance -le 90){$nearRename++}
             if(-not [double]::IsInfinity($distance) -and ($null -eq $nearestSeconds -or $distance -lt $nearestSeconds)){
               $nearestSeconds=[Math]::Round($distance,3)
             }
           }
           $phase=[int][Math]::Floor((($t-$start).TotalMinutes)%60)
           if($phase -ge 0 -and $phase -lt 60){$phases[$phase]++}
         }
       }
     }
     $previous=$row
   }
   $cpuPercent=$null
   if($cpuSeconds -gt 0){$cpuPercent=[Math]::Round($cpuTicks/10000000/$cpuSeconds*100,3)}
   $result.Add([pscustomobject][ordered]@{
     pid=[long]$first.pid;start_utc=[string]$first.start_utc
     first_utc=[string]$first.utc_time;last_utc=[string]$last.utc_time
     samples=$g.Count;span_hours=[Math]::Round($span,6);after_15min_samples=$warm.Count
     private_first=[long]$first.private_bytes;private_last=[long]$last.private_bytes
     private_delta=([long]$last.private_bytes-[long]$first.private_bytes)
     private_max=[long](($g | Measure-Object -Property private_bytes -Maximum).Maximum)
     working_set_first=[long]$first.working_set_bytes;working_set_last=[long]$last.working_set_bytes
     handle_first=[long]$first.handle_count;handle_last=[long]$last.handle_count
     handle_delta=([long]$last.handle_count-[long]$first.handle_count)
     handle_max=[long](($g | Measure-Object -Property handle_count -Maximum).Maximum)
     thread_first=[long]$first.thread_count;thread_last=[long]$last.thread_count
     after_warmup_slopes=$slopes;cpu_one_core_percent=$cpuPercent;cpu_covered_seconds=[Math]::Round($cpuSeconds,3)
     cpu_intervals=$cpuIntervals;negative_cpu_intervals=$badCpu
     handle_jumps_gt100=$jumps;handle_jump_phase_minutes=$phases
     handle_jump_sum=$jumpHandles;private_delta_during_handle_jumps=$jumpPrivate
     rename_proximity=[ordered]@{
       status=$renameStatus;threshold_seconds=90;eligible_jumps=$eligibleRename
       near_observed_rename=$(if($renameStatus -eq 'observed_log_only'){$nearRename}else{$null})
       nearest_observed_rename_seconds=$nearestSeconds
       semantics='sample_end_vs_logged_publication_not_mux_boundary_or_causality'
     }
   })
 }
 $leading=$null;$trailing=$null
 if($ordered.Count){
   $leading=[Math]::Round(((ToUtc ([string]$ordered[0].utc_time))-$begin).TotalSeconds,3)
   $trailing=[Math]::Round(($end-(ToUtc ([string]$ordered[-1].utc_time))).TotalSeconds,3)
 }
 return [ordered]@{
   analysis_version=2;scope='pid_and_process_start_identity_not_ownership'
   expected_default_seconds=60;large_gap_threshold_seconds=90
   large_internal_gaps=$gapCount;duplicate_or_nonincreasing_times=$duplicate
   max_internal_interval_seconds=[Math]::Round($maxGap,3)
   leading_unobserved_seconds=$leading;trailing_unobserved_seconds=$trailing
   adjacent_identity_changes=$transitions;process_identity_count=$groups.Count
   cpu_unit='one_logical_processor_100_percent';logical_processors_at_export=[Environment]::ProcessorCount
   cpu_gap_policy='exclude_over_90s_and_identity_changes';warmup_minutes=15
   process_trends=$result.ToArray();leak_proven=$false
 }
}
function New-SafeBundle([string]$root,[datetime]$begin,[datetime]$end,[string]$reason){
 # Serialize manual and scheduled exports, independently of sampling.
 $reportGate=New-Object Threading.Mutex($false,'Local\C545D_WeeklyObserver_Export')
 $locked=$false
 try{
   try{$locked=$reportGate.WaitOne(0)}catch [Threading.AbandonedMutexException]{$locked=$true}
   if(-not $locked){throw 'OBSERVER_EXPORT_BUSY'}
   return (New-SafeBundleCore $root $begin $end $reason)
 }finally{
   if($locked){$reportGate.ReleaseMutex()}
   $reportGate.Dispose()
 }
}
function New-SafeBundleCore([string]$root,[datetime]$begin,[datetime]$end,[string]$reason){
 if($end -le $begin -or ($end-$begin).TotalDays -gt 31){throw 'REPORT_WINDOW_INVALID'}
 Assert-ObserverDirectory $root
 $dir=Join-Path $root 'reports'
 New-Item -ItemType Directory -Path $dir -Force|Out-Null
 $usage=Get-ObserverStorage $dir 'reports'
 if($usage.Count -ge $script:ObserverReportCountLimit -or
    $usage.Bytes+$script:ObserverReportReserve -gt $script:ObserverReportLimit){throw 'OBSERVER_REPORT_LIMIT_REVIEW_NEEDED'}
 $rows=Read-ValidRows $root $begin $end
 $media=Read-NamerEvents $RecorderLogDirectory $begin $end
 $worker=Read-WorkerSessions $RecorderLogDirectory $begin $end
 $writerReport=Read-C545DWriterReport $WriterReceiptRoot $begin $end
 $metadata=Read-C545DMetadataReport $MetadataJournalRoot $begin $end $media
 $work=Join-Path $dir ('work_'+[guid]::NewGuid().ToString('N'))
 New-Item -ItemType Directory -Path $work|Out-Null
 $base='C545D_SAFE_WEEKLY_'+$end.ToString('yyyyMMdd_HHmmss',$culture)+'_'+
   [guid]::NewGuid().ToString('N').Substring(0,8)
 $partial=Join-Path $dir ($base+'.partial.zip')
 $output=Join-Path $dir ($base+'.zip')
 try{
   $samples=@($rows)
   $okay=@($samples|Where-Object status -eq 'OK').Count
   $manifest=[ordered]@{
     schema_version=1;diagnostics_version=$version
     recorder_version='not_collected'
     package_identity=(Read-PackageIdentity)
     runtime_identity=(Read-GStreamerRuntimeIdentity)
     writer_receipt_source_status=$writerReport.status
     writer_completed_runs=$writerReport.completed
     writer_unfinished_or_active_runs=$writerReport.unfinished
     writer_invalid_slots=$writerReport.invalid
     writer_busy_slots=$writerReport.busy
     writer_slot_capacity=[ordered]@{status=$writerReport.capacity;total_slots=128;empty=$writerReport.empty;reusable=$writerReport.reusable;recent_final=$writerReport.recent;preserved_unfinished=$writerReport.preserved;scope='current_snapshot_not_report_window';reservation='not_proven'}
     writer_event_coverage='not_proven'
     writer_counter_scope='whole_run_not_report_window'
     metadata_journal_source_status=$metadata.status
     metadata_journal_invalid_slots=$metadata.invalid_slots
     metadata_journal_busy_slots=$metadata.busy_slots
     metadata_journal_saturated_slots=$metadata.saturated_slots
     metadata_journal_recovered_slots=$metadata.recovered_slots
     metadata_event_count=$metadata.rows.Count
     metadata_profile_match_count=$metadata.matches
     metadata_profile_mismatch_count=$metadata.mismatches
     metadata_unknown_count=$metadata.unknown
     metadata_rename_count_difference=$metadata.count_difference
     metadata_event_coverage='not_proven'
     metadata_time_semantics='publication_utc_not_exact_rename_time'
     camera_composition='not_collected';av_sync='not_collected';full_media_decode='not_collected'
     utc_from=UtcText $begin;utc_until=UtcText $end;mode=$reason
     expected_sample_interval_seconds=60
     actual_samples=$samples.Count;valid_process_samples=$okay
     unavailable_process_samples=$samples.Count-$okay
     missing_intervals='not_classified';derived_trend_summary_version=2
     observer_storage_failures=(Read-ObserverFailureSummary $root)
     recording_integrity='closed_rename_events_only_not_media_integrity'
     namer_event_source_status=$media.status
     renamed_closed_mp4_count=$media.renamed
     video_stream_count='not_collected'
     aac_audio_integrity='not_collected'
     mp4_duration='not_collected'
     eos_confirmation='recorder_log_reported_only_not_mp4_proven'
     recorder_session_event_source_status=$worker.status
     recorder_completed_transcripts=$worker.completed_sessions
     recorder_incomplete_transcripts=$worker.incomplete_sessions
     recorder_reported_authorized_eos_count=$worker.eos_reported
     precise_recorder_event_timestamps='not_collected'
     rtsp_reconnects='not_collected'
     gstreamer_heap_attribution='not_collected'
     key_handle_census=(Get-DisabledKeyCensusSummary)
     heavy_etw='disabled';automatic_upload=$false
   }
   $summary=[ordered]@{
     actual_samples=$samples.Count;valid_samples=$okay
     process_analysis=(Get-ReportProcessTrends $samples $begin $end $media)
     not_running=@($samples|Where-Object status -eq 'NOT_RUNNING').Count
     ambiguous_gstreamer_process=@($samples|Where-Object status -eq 'MULTIPLE_PROCESSES').Count
     memory_leak_proven=$false
     key_handle_census=(Get-DisabledKeyCensusSummary)
     closed_mp4_rename_events=$media.renamed
     rename_deferred_events=$media.deferred
     watcher_lost_event_count=$media.watcher_losses
     watcher_error_count=$media.watcher_errors
     namer_source_status=$media.status
     worker_session_log_source_status=$worker.status
     worker_session_reported_eos_count=$worker.eos_reported
     worker_session_reconnect_policy_count=$worker.policy_reconnect
     worker_session_unexpected_exit_count=$worker.unexpected_exit
     worker_session_nonzero_exit_count=$worker.nonzero_exit
     worker_session_incomplete_count=$worker.incomplete_sessions
     next_instrumentation_gap='actual_mp4_AV_duration_and_precise_EOS_times_not_proven_by_session_log'
   }
   $writerFile=Join-Path $work 'diagnostic_writer_runs.csv'
   Write-C545DWriterCsv $writerReport $writerFile
   $metadataFile=Join-Path $work 'mp4_metadata.csv'
   Write-C545DMetadataCsv $metadata $metadataFile
   $summary['metadata_event_count']=$metadata.rows.Count
   $summary['metadata_coverage']='not_proven'
   $metric=Join-Path $work 'process_metrics.csv'
   if($samples.Count){
     $samples | Select-Object -Property $columns | Export-Csv -LiteralPath $metric -NoTypeInformation -Encoding UTF8
   }else{
     [IO.File]::WriteAllText($metric,($columns -join ',')+[Environment]::NewLine,$utf8)
   }
   $mediaFile=Join-Path $work 'recording_events.csv'
   # Windows PowerShell 5.1 may throw a dynamic binder ArgumentException
   # when wrapping a generic List property inside @(...). Enumerate directly.
   if($media.events.Count -gt 0) {
     $media.events | Select-Object utc_time,event,count |
       Export-Csv -LiteralPath $mediaFile -NoTypeInformation -Encoding UTF8
   }else{
     [IO.File]::WriteAllText($mediaFile,'utc_time,event,count'+[Environment]::NewLine,$utf8)
   }
   $sessionFile=Join-Path $work 'recorder_sessions.csv'
   if($worker.sessions.Count -gt 0){
     $worker.sessions | Select-Object source_last_write_utc,session_index,
       source_status,launch_count,gst_return_count,authorized_eos_reported_count,
       reconnect_policy_count,exit_without_stop_marker_count,nonzero_exit_count,
       event_time_resolution |
       Export-Csv -LiteralPath $sessionFile -NoTypeInformation -Encoding UTF8
   }else{
     $sessionHeader=@('source_last_write_utc','session_index','source_status',
       'launch_count','gst_return_count','authorized_eos_reported_count',
       'reconnect_policy_count','exit_without_stop_marker_count',
       'nonzero_exit_count','event_time_resolution')
     [IO.File]::WriteAllText($sessionFile,
       ($sessionHeader -join ',')+[Environment]::NewLine,$utf8)
   }
   [IO.File]::WriteAllText((Join-Path $work 'manifest.json'),
      (ConvertTo-Json $manifest -Depth 4 -Compress),$utf8)
   [IO.File]::WriteAllText((Join-Path $work 'summary.json'),
      (ConvertTo-Json $summary -Depth 8 -Compress),$utf8)
   # All source rows and fields are bounded by their existing strict schemas.
   # Verify workspace size before compression, reserve for both copies.
   $workspaceBytes=0L
   foreach($entry in [IO.DirectoryInfo]::new($work).EnumerateFileSystemInfos()){
     if(($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        ($entry.Attributes -band [IO.FileAttributes]::Directory)){throw 'OBSERVER_EXPORT_WORKSPACE_UNSAFE'}
     $workspaceBytes+=$entry.Length
   }
   if($workspaceBytes -gt ($script:ObserverReportReserve/2-1MB)){throw 'OBSERVER_EXPORT_WORKSPACE_LIMIT'}
   Compress-Archive -LiteralPath @($metric,$mediaFile,$sessionFile,$metadataFile,$writerFile,(Join-Path $work 'manifest.json'),
     (Join-Path $work 'summary.json')) -DestinationPath $partial -CompressionLevel Optimal -ErrorAction Stop
   if(-not(Test-Path $partial)){throw 'ZIP_NOT_CREATED'}
   $zipBytes=(Get-Item -LiteralPath $partial).Length
   if($workspaceBytes+$zipBytes -gt $script:ObserverReportReserve -or
      $usage.Bytes+$zipBytes -gt $script:ObserverReportLimit){throw 'OBSERVER_REPORT_LIMIT_REVIEW_NEEDED'}
   Move-Item -LiteralPath $partial -Destination $output -ErrorAction Stop
   return $output
 }finally{
   Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
   Remove-Item -LiteralPath $partial -Force -ErrorAction SilentlyContinue
 }
}
function Assert-ObserverStateFile([string]$path){
 if(Test-Path -LiteralPath $path){
   $item=Get-Item -LiteralPath $path -Force
   if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $item.Length -gt 4096){throw 'OBSERVER_STATE_UNSAFE'}
 }
}
function Load-ObserverState([string]$root,[datetime]$now){
 Assert-ObserverDirectory $root
 $file=Join-Path $root 'observer_state.json'
 if(Test-Path -LiteralPath $file){
   Assert-ObserverStateFile $file
   $x=Get-Content -LiteralPath $file -Raw -Encoding UTF8|ConvertFrom-Json
   if($x.schema_version -ne $schema){throw 'STATE_VERSION_INVALID'}
   foreach($k in @('started_utc','window_from_utc','next_cut_utc')){[void](ToUtc ([string]$x.$k))}
   $clean=[ordered]@{schema_version=$schema;started_utc=[string]$x.started_utc;window_from_utc=[string]$x.window_from_utc;next_cut_utc=[string]$x.next_cut_utc}
   foreach($key in @('report_count','sample_save_failures','scheduled_export_failures')){
     $value=0L
     if($null -ne $x.PSObject.Properties[$key]){
       if(([string]$x.$key) -cnotmatch '^\d{1,10}$' -or -not [long]::TryParse([string]$x.$key,[ref]$value) -or $value -gt 2147483647){throw 'STATE_COUNTER_INVALID'}
     }
     $clean[$key]=[int]$value
   }
   return [pscustomobject]$clean
 }
 [pscustomobject]@{
   schema_version=$schema;started_utc=UtcText $now
   window_from_utc=UtcText $now
   next_cut_utc=UtcText $now.AddHours(72)
   report_count=0;sample_save_failures=0;scheduled_export_failures=0
 }
}
function Save-ObserverState($state,[string]$root){
 Assert-ObserverDirectory $root
 $name=Join-Path $root 'observer_state.json'
 $temp=$name+'.partial'
 foreach($path in @($name,$temp,($name+'.previous'))){Assert-ObserverStateFile $path}
 $data=$utf8.GetBytes((ConvertTo-Json $state -Depth 5))
 if($data.Length -gt 4096){throw 'OBSERVER_STATE_LIMIT'}
 [IO.File]::WriteAllBytes($temp,$data)
 if(Test-Path -LiteralPath $name){
   [IO.File]::Replace($temp,$name,($name+'.previous'))
 }else{Move-Item -LiteralPath $temp -Destination $name}
}
function Add-ObserverFailure($state,[string]$root,[string]$kind){
 if($kind -notin @('sample_save_failures','scheduled_export_failures')){throw 'STATE_COUNTER_INVALID'}
 $state.$kind=[int][Math]::Min(2147483647,([long]$state.$kind+1))
 try{Save-ObserverState $state $root}
 catch{Write-Warning 'OBSERVER_FAILURE_COUNTER_NOT_PERSISTED'}
}
function Read-ObserverFailureSummary([string]$root){
 $result=[ordered]@{status='unavailable';scope='cumulative_since_state_creation_not_report_window';sample_save_failures=-1;scheduled_export_failures=-1;coverage='not_proven'}
 try{
   if(-not(Test-Path -LiteralPath (Join-Path $root 'observer_state.json'))){$result.status='not_found';return $result}
   $x=Load-ObserverState $root ([datetime]::UtcNow)
   $result.status='observed_state'
   $result.sample_save_failures=$x.sample_save_failures
   $result.scheduled_export_failures=$x.scheduled_export_failures
 }catch{}
 return $result
}
function Export-WhenDue($state,[string]$root,[datetime]$now){
 $cut=ToUtc ([string]$state.next_cut_utc)
 if($now -lt $cut){return $null}
 $from=ToUtc ([string]$state.window_from_utc)
 $zip=New-SafeBundle $root $from $cut 'scheduled'
 $state.report_count=[int]$state.report_count+1
 $state.window_from_utc=UtcText $cut
 $next=$cut.AddDays(7)
 # Downtime cannot force unlimited catch-up ZIPs in one minute.
 while($next -lt $now.AddDays(-7)){$next=$next.AddDays(7)}
 $state.next_cut_utc=UtcText $next
 Save-ObserverState $state $root
 return $zip
}
function Prune-Metrics([string]$root,[datetime]$now,[datetime]$reportedFrom,[datetime]$reportedBefore){
 $folder=Join-Path $root 'metrics'
 if(-not(Test-Path -LiteralPath $folder)){return}
 Assert-ObserverDirectory $folder
 # Only exact, regular, fully reported daily files older than 30 days.
 # Never prune on LastWriteTime alone or delete unreported history for space.
 $items=0
 $eligible=New-Object 'Collections.Generic.List[string]'
 foreach($old in [IO.DirectoryInfo]::new($folder).EnumerateFileSystemInfos()){
   $items++
   if($items -gt $script:ObserverMetricCountLimit){throw 'OBSERVER_STORAGE_LIMIT'}
   if(($old.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
      ($old.Attributes -band [IO.FileAttributes]::Directory) -or
      $old.Name -cnotmatch '^process_(\d{8})\.csv$'){throw 'OBSERVER_STORAGE_UNKNOWN_ENTRY'}
   $day=[datetime]::ParseExact($Matches[1],'yyyyMMdd',$culture,[Globalization.DateTimeStyles]::AssumeUniversal).ToUniversalTime()
   if($day -ge $reportedFrom -and $day.AddDays(1) -le $reportedBefore -and $day.AddDays(1) -le $now.AddDays(-30) -and
      $old.LastWriteTimeUtc -lt $now.AddDays(-30)){
     $eligible.Add($old.FullName)
   }
 }
 foreach($path in $eligible){Remove-Item -LiteralPath $path -Force -ErrorAction Stop}
}
function Test-Observer {
 $root=Join-Path $env:TEMP ('C545D_weekly_test_'+[guid]::NewGuid().ToString('N'))
 New-Item -ItemType Directory -Path $root|Out-Null
 try{
   $now=[datetime]::UtcNow
   # Mixed historical schema-1 samples and a PID transition; no stored file migration.
   $fixture=@()
   for($i=0;$i -lt 5;$i++){
     $t=$now.AddMinutes($i+20)
     $id=if($i -lt 4){'7001'}else{'7002'}
     $baseTime=if($i -lt 4){$now}else{$t}
     $fixture+=[pscustomobject]@{utc_time=(UtcText $t);pid=$id;start_utc=(UtcText $baseTime);status='OK';
       private_bytes=[string](1000+$i*100);working_set_bytes='1000';handle_count=[string](100+$i*200);
       thread_count='4';cpu_100ns=[string]($i*600000000L)}
   }
   # Test the prospective schedule independently of real processes.
   $plan=New-KeyCensusSchedule
   $active=$fixture[0];$inactive=[pscustomobject]@{status='NOT_RUNNING'}
   if((Test-KeyCensusDue $plan 0 $active $false) -or $plan.next_ms -ne 0){throw 'KEY_DISABLED_SIDE_EFFECT'}
   if(-not (Test-KeyCensusDue $plan 0 $active $true)){throw 'KEY_INITIAL_DUE'}
   if((Test-KeyCensusDue $plan 299999 $active $true)){throw 'KEY_TOO_EARLY'}
   if((Test-KeyCensusDue $plan 300000 $inactive $true)){throw 'KEY_ABSENT'}
   if((Test-KeyCensusDue $plan 300001 $active $true)){throw 'KEY_ABSENT_RETRY'}
   if(-not (Test-KeyCensusDue $plan 3600000 $active $true) -or
      (Test-KeyCensusDue $plan 3600000 $active $true) -or $plan.next_ms -ne 3900000){throw 'KEY_NO_CATCHUP'}
   $denied=$false
   try{[void](Test-KeyCensusDue $plan 1 $active $true)}catch{$denied=$_.Exception.Message -eq 'KEY_CENSUS_CLOCK_INVALID'}
   if(-not $denied){throw 'KEY_REVERSED_CLOCK'}
   $wire=New-Object 'byte[]' 40
   $ft=[uint64](ToUtc ([string]$active.start_utc)).ToFileTimeUtc()
   [Array]::Copy([BitConverter]::GetBytes([uint32]1),0,$wire,0,4)
   [Array]::Copy([BitConverter]::GetBytes([uint32]$active.pid),0,$wire,4,4)
   [Array]::Copy([BitConverter]::GetBytes($ft),0,$wire,8,8)
   [Array]::Copy([BitConverter]::GetBytes([uint32]1),0,$wire,16,4)
   [Array]::Copy([BitConverter]::GetBytes([uint32]65613),0,$wire,20,4)
   [Array]::Copy([BitConverter]::GetBytes([uint32]65538),0,$wire,24,4)
   [Array]::Copy([BitConverter]::GetBytes([uint32]2),0,$wire,28,4)
   [Array]::Copy([BitConverter]::GetBytes([uint64]5000),0,$wire,32,8)
   $result=Convert-KeyCensusWire $wire 0 $active
   if($result.status -ne 'ok' -or $result.keys -ne 65538){throw 'KEY_WIRE_POSITIVE'}
   if((Convert-KeyCensusWire $wire 4 $active).status -ne 'invalid_result' -or
      (Convert-KeyCensusWire $wire 0 $fixture[4]).status -ne 'invalid_result' -or
      (Convert-KeyCensusWire ([byte[]]$wire[0..38]) 0 $active).status -ne 'invalid_result'){throw 'KEY_WIRE_NEGATIVE'}
   [Array]::Clear($wire,16,12)
   $result=Convert-KeyCensusWire $wire 4 $active
   if($result.status -ne 'unavailable' -or $null -ne $result.total -or $null -ne $result.keys){throw 'KEY_WIRE_MISSING_NOT_ZERO'}
   if((Get-DisabledKeyCensusSummary).status -ne 'not_collected'){throw 'KEY_DEFAULT_OFF'}
   Write-Output 'C545D_KEY_OBSERVER_CONTRACT_PASS,sparse=1,no_catchup=1,identity=1,missing_not_zero=1,live_helper_integrated=0'
   $a=Get-ReportProcessTrends $fixture $now $now.AddHours(1)
   if($a.process_identity_count -ne 2 -or $a.adjacent_identity_changes -ne 1 -or
      $a.process_trends[0].handle_jumps_gt100 -ne 3 -or
      $a.process_trends[0].cpu_one_core_percent -ne 100 -or
      $a.process_trends[0].after_warmup_slopes.handles_per_hour -ne 12000 -or
      $a.process_trends[1].cpu_intervals -ne 0 -or $null -ne $a.process_trends[1].cpu_one_core_percent){throw 'SELFTEST_PROCESS_TREND'}
   $gap=[pscustomobject]@{utc_time=(UtcText $now.AddMinutes(20).AddSeconds(30));status='NOT_RUNNING';pid='';start_utc=''}
   $b=Get-ReportProcessTrends @($fixture+$gap) $now $now.AddHours(1)
   if($b.process_trends[0].cpu_intervals -ne 2 -or $b.process_trends[0].handle_jumps_gt100 -ne 2){throw 'SELFTEST_PROCESS_GAP_BRIDGED'}
   $mediaFixture=[pscustomobject]@{status='complete';watcher_losses=0;watcher_errors=0;events=@(
     [pscustomobject]@{event='MP4_RENAME_AFTER_CLOSED';utc_time=(UtcText $now.AddMinutes(21))}
   )}
   $c=Get-ReportProcessTrends $fixture $now $now.AddHours(1) $mediaFixture
   $trend=$c.process_trends[0]
   if($trend.handle_jump_sum -ne 600 -or $trend.private_delta_during_handle_jumps -ne 300 -or
      $trend.rename_proximity.eligible_jumps -ne 3 -or $trend.rename_proximity.near_observed_rename -ne 2 -or
      $trend.rename_proximity.nearest_observed_rename_seconds -ne 0){throw 'SELFTEST_JUMP_RENAME_PROXIMITY'}
   $mediaFixture.watcher_losses=1
   $e=Get-ReportProcessTrends $fixture $now $now.AddHours(1) $mediaFixture
   if($null -ne $e.process_trends[0].rename_proximity.near_observed_rename -or
      $e.process_trends[0].rename_proximity.status -ne 'source_unavailable'){throw 'SELFTEST_RENAME_LOSS'}
   Write-Output 'C545D_OBSERVER_JUMP_PROXIMITY_PASS,positive=1,loss_rejected=1,report_only=1'
   Write-Output 'C545D_OBSERVER_TREND_SELFTEST_PASS,identity=2,handle_jumps=3,cpu_gap_policy=1,warmup=1,legacy_schema=1,invalid_gap_rejected=1'
   $row=Get-ObserverRow
   Assert-ObserverRow $row
   Save-ObserverRow $row $root
   # Synthetic preexisting namer log contains private file/RTSP text;
   # only allowlisted event type, UTC time and count may appear in the ZIP.
   $logFixture=Join-Path $root 'fake_namer_logs'
   New-Item -ItemType Directory -Path $logFixture -Force | Out-Null
   $script:RecorderLogDirectory=$logFixture
   $script:MetadataJournalRoot=Join-Path $root 'missing_journal'
   $script:WriterReceiptRoot=Join-Path $root 'missing_receipts'
   $t=$now.ToLocalTime().ToString('yyyy-MM-dd HH:mm:ss',$culture)
   [IO.File]::WriteAllLines((Join-Path $logFixture 'Filename_Rename.log'),@(
     ($t+'  Renamed (closed): PRIVATE_SECRET_923.mp4 -> rtsp://secret@host/stream1'),
     ($t+'  WARNING: FileSystemWatcher lost events (3). Run a private script.'),
     ($t+'  Rename deferred (secret): C:\Users\PRIVATE_SECRET_923')
   ),$utf8)
   $stem='Recording_'+$now.ToLocalTime().ToString('yyyyMMdd_HHmmss',$culture)+'_'
   $completed=@(
     'GStreamer launching (EOS enabled); attempt=1',
     'RTSP_PASSWORD_SECRET_992 from a process output line',
     'GStreamer returned; exitCode=1; stopMarker=False; consoleCtrlCEvents=0',
     'Recorder exit policy: reconnect',
     'GStreamer launching (EOS enabled); attempt=2',
     'GStreamer returned; exitCode=0; stopMarker=True; consoleCtrlCEvents=1',
     'Recorder exit policy: stop',
     'Recording stopped by GUI; GStreamer EOS completed.',
     'Windows PowerShell transcript end'
   )
   [IO.File]::WriteAllLines((Join-Path $logFixture ($stem+'991.txt')),$completed,$utf8)
   # A fake success marker alone, even inside an ended transcript, must
   # NOT count as EOS without the paired authorized rc0+stop policy.
   [IO.File]::WriteAllLines((Join-Path $logFixture ($stem+'992.txt')),@(
     'RTSP_PASSWORD_SECRET_992 in original output',
     'Recording stopped by GUI; GStreamer EOS completed.',
     'Windows PowerShell transcript end'
   ),$utf8)
   # A still-running/incomplete transcript is not negative proof.
   [IO.File]::WriteAllLines((Join-Path $logFixture ($stem+'993.txt')),@(
     'GStreamer returned; exitCode=0; stopMarker=True; consoleCtrlCEvents=1',
     'Recorder exit policy: stop',
     'Recording stopped by GUI; GStreamer EOS completed.'
   ),$utf8)
   $zip=New-SafeBundle $root $now.AddHours(-1) $now.AddHours(1) 'selftest'
   $unpacked=Join-Path $root 'unpacked'
   Expand-Archive -LiteralPath $zip -DestinationPath $unpacked
   $meta=Get-Content (Join-Path $unpacked 'manifest.json') -Raw | ConvertFrom-Json
   if(@(Get-ChildItem $unpacked -File).Count -ne 7 -or
      $meta.metadata_journal_source_status -ne 'not_found' -or
      $meta.writer_receipt_source_status -ne 'not_found' -or
      $meta.metadata_event_coverage -ne 'not_proven' -or
      $meta.writer_event_coverage -ne 'not_proven'){throw 'SELFTEST_V04_MISSING_SOURCE'}
   $metric=Get-Content (Join-Path $unpacked 'process_metrics.csv') -Raw
   $mediaCsv=Get-Content (Join-Path $unpacked 'recording_events.csv') -Raw
   $workerCsv=Get-Content (Join-Path $unpacked 'recorder_sessions.csv') -Raw
   $workerRows=@(Import-Csv (Join-Path $unpacked 'recorder_sessions.csv'))
   $allReport=(@(Get-ChildItem $unpacked -File|ForEach-Object {
     [IO.File]::ReadAllText($_.FullName)
   }) -join [Environment]::NewLine)
   if($meta.diagnostics_version -ne $version -or $meta.heavy_etw -ne 'disabled' -or
      $meta.renamed_closed_mp4_count -ne 1 -or
      $mediaCsv -notmatch 'MP4_WATCHER_LOST_EVENTS' -or
      $mediaCsv -notmatch 'MP4_RENAME_DEFERRED' -or
      $allReport -match 'PRIVATE_SECRET_923|RTSP_PASSWORD_SECRET_992|rtsp://|C:\\Users\\' -or
      $meta.recorder_completed_transcripts -ne 2 -or
      $meta.recorder_incomplete_transcripts -ne 1 -or
      $meta.recorder_reported_authorized_eos_count -ne 1 -or
      $meta.recorder_session_event_source_status -ne 'partial_or_active' -or
      $workerRows.Count -ne 3 -or
      @($workerRows|Where-Object source_status -eq 'incomplete_or_active').Count -ne 1 -or
      @($workerRows|Where-Object authorized_eos_reported_count -eq '1').Count -ne 1 -or
      $workerCsv -notmatch 'session_only' -or
      $metric -notmatch 'private_bytes'){
       throw 'SELFTEST_REPORT_INCOMPLETE'
   }
   $bad=Get-ObserverRow
   $bad.private_bytes='rtsp://fakeuser:SECRET_923@192.0.2.1/stream1'
   $denied=$false
   try{Assert-ObserverRow $bad}catch{$denied=$true}
   if(-not $denied){throw 'SECRET_UNSAFE_SCHEMA_ACCEPTED'}
   $state=Load-ObserverState $root $now
   Save-ObserverState $state $root
   Save-ObserverState $state $root
   $restored=Load-ObserverState $root $now.AddHours(3)
   if((ToUtc $restored.next_cut_utc) -ne $now.AddHours(72)){throw 'RESTART_CHANGED_CADENCE'}
   Add-ObserverFailure $restored $root 'sample_save_failures'
   Add-ObserverFailure $restored $root 'scheduled_export_failures'
   $restored=Load-ObserverState $root $now.AddHours(3)
   if($restored.sample_save_failures -ne 1 -or $restored.scheduled_export_failures -ne 1){throw 'SELFTEST_FAILURE_COUNTER_RESTART'}
   $first=Export-WhenDue $restored $root $now.AddHours(73)
   if(-not $first -or -not(Test-Path $first)){throw 'FIRST_72H_REPORT_MISSING'}
   if((ToUtc $restored.next_cut_utc) -ne $now.AddHours(72).AddDays(7)){
     throw 'WEEKLY_INTERVAL_NOT_SEVEN_DAYS'
   }
   $second=Export-WhenDue $restored $root $now.AddHours(72).AddDays(8)
   if(-not $second -or -not(Test-Path $second)){throw 'SEVEN_DAY_REPORT_MISSING'}
   $emptyUnpack=Join-Path $root 'empty_week'
   Expand-Archive -LiteralPath $second -DestinationPath $emptyUnpack
   $emptyMeta=Get-Content (Join-Path $emptyUnpack 'manifest.json') -Raw|ConvertFrom-Json
   if($emptyMeta.actual_samples -ne 0 -or $emptyMeta.missing_intervals -ne 'not_classified'){
     throw 'MISSING_SAMPLES_SILENTLY_MARKED_NORMAL'
   }
   # Independent tiny-limit fixture exercises production pre-write checks
   # without allocating hundreds of MB or touching real recorder files.
   $capRoot=Join-Path $root 'quota-fixture'
   New-Item -ItemType Directory -Path $capRoot|Out-Null
   Save-ObserverRow $row $capRoot
   $metricDir=Join-Path $capRoot 'metrics'
   $file=@(Get-ChildItem -LiteralPath $metricDir -File)[0]
   $originalHash=(Get-FileHash -LiteralPath $file.FullName).Hash
   $originalLength=$file.Length
   $oldDaily=$script:ObserverDailyLimit;$oldMetric=$script:ObserverMetricLimit
   $oldCount=$script:ObserverReportCountLimit;$oldReport=$script:ObserverReportLimit
   try{
     $script:ObserverDailyLimit=$originalLength
     $denied=$false
     try{Save-ObserverRow $row $capRoot}catch{$denied=$_.Exception.Message -eq 'OBSERVER_STORAGE_LIMIT'}
     if(-not $denied -or (Get-FileHash -LiteralPath $file.FullName).Hash -cne $originalHash){throw 'SELFTEST_DAILY_LIMIT'}
     $script:ObserverDailyLimit=$oldDaily
     $script:ObserverMetricLimit=$originalLength
     $denied=$false
     try{Save-ObserverRow $row $capRoot}catch{$denied=$_.Exception.Message -eq 'OBSERVER_STORAGE_LIMIT'}
     if(-not $denied -or (Get-FileHash -LiteralPath $file.FullName).Hash -cne $originalHash){throw 'SELFTEST_GLOBAL_METRIC_LIMIT'}
     $script:ObserverMetricLimit=$oldMetric
     $reportDir=Join-Path $capRoot 'reports'
     New-Item -ItemType Directory -Path $reportDir|Out-Null
     $existing=Join-Path $reportDir 'C545D_SAFE_WEEKLY_20261124_000000_01234567.zip'
     [IO.File]::WriteAllText($existing,'CI_EXISTING_KEEP')
     $zipHash=(Get-FileHash -LiteralPath $existing).Hash
     $script:ObserverReportCountLimit=1
     $denied=$false
     try{[void](New-SafeBundle $capRoot $now.AddHours(-1) $now.AddHours(1) 'selftest')}catch{$denied=$_.Exception.Message -eq 'OBSERVER_REPORT_LIMIT_REVIEW_NEEDED'}
     if(-not $denied -or (Get-FileHash -LiteralPath $existing).Hash -cne $zipHash){throw 'SELFTEST_REPORT_COUNT_LIMIT'}
     $script:ObserverReportCountLimit=$oldCount
     $script:ObserverReportLimit=$script:ObserverReportReserve
     $denied=$false
     try{[void](New-SafeBundle $capRoot $now.AddHours(-1) $now.AddHours(1) 'selftest')}catch{$denied=$_.Exception.Message -eq 'OBSERVER_REPORT_LIMIT_REVIEW_NEEDED'}
     if(-not $denied -or (Get-FileHash -LiteralPath $existing).Hash -cne $zipHash){throw 'SELFTEST_REPORT_BYTE_LIMIT'}
     $script:ObserverReportLimit=$oldReport
     $leftover=Join-Path $reportDir 'work_interrupted'
     New-Item -ItemType Directory -Path $leftover|Out-Null
     $sentinel=Join-Path $leftover 'keep.txt'
     [IO.File]::WriteAllText($sentinel,'PRESERVE')
     $denied=$false
     try{[void](New-SafeBundle $capRoot $now.AddHours(-1) $now.AddHours(1) 'selftest')}catch{$denied=$_.Exception.Message -eq 'OBSERVER_STORAGE_UNKNOWN_ENTRY'}
     if(-not $denied -or [IO.File]::ReadAllText($sentinel) -cne 'PRESERVE'){throw 'SELFTEST_CRASH_LEFTOVER'}
     # Old unreported and already-reported files have identical ages.
     $oldDay=$now.Date.AddDays(-40);$newerDay=$oldDay.AddDays(2)
     $unreported=Join-Path $metricDir ('process_'+$oldDay.ToString('yyyyMMdd',$culture)+'.csv')
     $reported=Join-Path $metricDir ('process_'+$newerDay.ToString('yyyyMMdd',$culture)+'.csv')
     foreach($p in @($unreported,$reported)){
       [IO.File]::WriteAllText($p,'CI_KEEP_OR_PRUNE')
       [IO.File]::SetLastWriteTimeUtc($p,$oldDay)
     }
     Prune-Metrics $capRoot $now $newerDay $newerDay.AddDays(1)
     if(-not(Test-Path -LiteralPath $unreported) -or (Test-Path -LiteralPath $reported)){throw 'SELFTEST_UNREPORTED_PRUNE'}
     Write-Output 'C545D_OBSERVER_STORAGE_SELFTEST_PASS,daily=1,total_csv=1,zip_count=1,zip_bytes=1,crash_preserved=1,unreported_preserved=1,real_camera=0'
   }finally{
     $script:ObserverDailyLimit=$oldDaily;$script:ObserverMetricLimit=$oldMetric
     $script:ObserverReportCountLimit=$oldCount;$script:ObserverReportLimit=$oldReport
   }
   if($emptyMeta.observer_storage_failures.status -ne 'observed_state' -or $emptyMeta.observer_storage_failures.sample_save_failures -ne 1 -or $emptyMeta.observer_storage_failures.scheduled_export_failures -ne 1 -or $emptyMeta.observer_storage_failures.coverage -ne 'not_proven'){throw 'SELFTEST_FAILURE_COUNTER_EXPORT'}
   Write-Output 'C545D_OBSERVER_FAILURE_COUNTER_CI_PASS,restart=1,export=1,window_attribution=0,coverage_proven=0'
   Write-Output 'C545D_WEEKLY_OBSERVER_SELFTEST_PASS,zip=1,windows51=1,schema=1,negative_redaction=1,namer_sanitized=1,closed_rename=1,watcher_loss=3,worker_eos_pair=1,reconnect=1,incomplete_session=1,72h_restart=1,72h_then_7d=1,empty_week_gap=1,recorder_untouched=1'
 }finally{
   Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
 }
}
# Stop is cooperative and scoped to the current Windows user/session and normalized history path.
# Never enumerate or terminate a recorder or an arbitrary PowerShell process.
function Get-ObserverStopEventName([string]$root){
 $normalized=[IO.Path]::GetFullPath($root).TrimEnd('\','/').ToUpperInvariant()
 $sid=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value
 $sha=[Security.Cryptography.SHA256]::Create()
 try{$hash=[BitConverter]::ToString($sha.ComputeHash($utf8.GetBytes($sid+'|'+$normalized))).Replace('-','')}
 finally{$sha.Dispose()}
 return ('Local\C545D_WeeklyObserver_Stop_'+$hash)
}
if($StopObserver){
 if($Once -or $SelfTest -or $ExportNow){throw 'OBSERVER_STOP_MODE_CONFLICT'}
 $event=$null;$gate=$null;$locked=$false
 try{
   try{$event=[Threading.EventWaitHandle]::OpenExisting((Get-ObserverStopEventName $RootDirectory))}
   catch [Threading.WaitHandleCannotBeOpenedException]{throw 'OBSERVER_STOP_UNAVAILABLE'}
   try{$gate=[Threading.Mutex]::OpenExisting('Local\C545D_WeeklyObserver')}
   catch [Threading.WaitHandleCannotBeOpenedException]{throw 'OBSERVER_STOP_OWNER_UNAVAILABLE'}
   if(-not $event.Set()){throw 'OBSERVER_STOP_SIGNAL_FAILED'}
   try{$locked=$gate.WaitOne(30000)}
   catch [Threading.AbandonedMutexException]{$locked=$true;throw 'OBSERVER_STOP_ABANDONED'}
   if(-not $locked){throw 'OBSERVER_STOP_TIMEOUT'}
   Write-Output 'C545D_OBSERVER_STOP_ACK'
 }finally{
   if($locked){$gate.ReleaseMutex()}
   if($gate){$gate.Dispose()}
   if($event){$event.Dispose()}
 }
 exit 0
}
if($SelfTest){
 try{Test-Observer}
 catch{
   Write-Host ('C545D_OBSERVER_SELFTEST_FAILURE,line='+
      $_.InvocationInfo.ScriptLineNumber+',type='+$_.Exception.GetType().Name)
   throw
 }
 exit 0
}
if(-not(Test-Path -LiteralPath $RootDirectory)){
 New-Item -ItemType Directory -Path $RootDirectory -Force|Out-Null
}
# ZIP export must work WHILE the detached observer owns its sampling mutex.
# It is read-only against the local CSV history and must never block recording.
if($ExportNow){
 $end=[datetime]::UtcNow
 $zip=New-SafeBundle $RootDirectory $end.AddDays(-7) $end 'manual'
 Write-Output ('C545D_SAFE_WEEKLY_READY: '+$zip)
 exit 0
}
$mutex=New-Object System.Threading.Mutex($false,'Local\C545D_WeeklyObserver')
if(-not $mutex.WaitOne(0)){$mutex.Dispose();throw 'OBSERVER_ALREADY_RUNNING'}
$stopEvent=$null
try{
 if(-not $Once){
   $created=$false
   $stopEvent=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,(Get-ObserverStopEventName $RootDirectory),[ref]$created)
   if(-not $created){throw 'OBSERVER_STOP_EVENT_ALREADY_EXISTS'}
 }
 $state=Load-ObserverState $RootDirectory ([datetime]::UtcNow)
 Save-ObserverState $state $RootDirectory
 do{
     $row=Get-ObserverRow
     try{
       Prune-Metrics $RootDirectory ([datetime]::UtcNow) (ToUtc ([string]$state.started_utc)) (ToUtc ([string]$state.window_from_utc))
       Save-ObserverRow $row $RootDirectory
     }catch{
       # Capacity failure is observable, not a reason to stop the recorder.
       $reason=[string]$_.Exception.Message
       if($reason -cnotmatch '^OBSERVER_[A-Z_]+$'){$reason='STORAGE_ERROR'}
       Add-ObserverFailure $state $RootDirectory 'sample_save_failures'
       Write-Warning ('OBSERVER_SAMPLE_NOT_SAVED: '+$reason)
     }
     try{
       $zip=Export-WhenDue $state $RootDirectory ([datetime]::UtcNow)
       if($zip){
         Prune-Metrics $RootDirectory ([datetime]::UtcNow) (ToUtc ([string]$state.started_utc)) (ToUtc ([string]$state.window_from_utc))
         Write-Output ('C545D_SAFE_WEEKLY_READY: '+$zip)
       }
     }catch{
       # Fail independently: no GStreamer process is killed/restarted or changed.
       Add-ObserverFailure $state $RootDirectory 'scheduled_export_failures'
       Write-Warning 'OBSERVER_EXPORT_FAILED'
     }
     if(-not $Once -and $stopEvent.WaitOne($IntervalSeconds*1000)){break}
   }while(-not $Once)
}finally{
 if($stopEvent){$stopEvent.Dispose()}
 $mutex.ReleaseMutex()
 $mutex.Dispose()
}
