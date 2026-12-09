# Hosted-only actual five-digit MP4 and existing direct rename helper.
# No watcher race, live input, product installation or camera credentials.
param(
    [Parameter(Mandatory=$true)][string]$RecorderExe,
    [Parameter(Mandatory=$true)][string]$FFmpegPath,
    [Parameter(Mandatory=$true)][string]$FFprobePath
)
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'HOSTED_ONLY'}
$root=Join-Path $env:RUNNER_TEMP ('filename '+[char]0x9332+[char]0x753B+' '+[guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory -Path $root)
$env:C545D_CI_PRODUCT_FILENAME_ROOT=$root
. (Join-Path $PSScriptRoot '../SegmentNamer.ps1')
$script:C545DNamerLogDir=Join-Path $root 'ci-log'
$script:C545DProbeSearched=$true
$script:C545DProbePath=$FFprobePath
$script:C545DMetadataWriterV04=$null
try{
    & $RecorderExe
    if($LASTEXITCODE -ne 0){throw 'PRODUCT_FILENAME_GRAPH'}
    $files=@(Get-ChildItem -LiteralPath $root -File -Filter '*.mp4'|Sort-Object Name)
    if($files.Count -ne 6){throw 'PRODUCT_FILENAME_CENSUS'}
    $hashes=@()
    for($i=0;$i -lt $files.Count;$i++){
        $expected='2026-12-09_21-55-00-123_{0:00000}.mp4' -f $i
        if($files[$i].Name -cne $expected -or !(Test-C545DTempName $expected)){throw 'PRODUCT_TEMP_NAME'}
        $json=& $FFprobePath -v error -show_entries stream=codec_type,codec_name -of json $files[$i].FullName
        if($LASTEXITCODE -ne 0){throw 'PRODUCT_PROBE'}
        $streams=@((($json -join [Environment]::NewLine)|ConvertFrom-Json).streams)
        if($streams.Count -ne 2 -or @($streams|Where-Object {$_.codec_type -ceq 'audio' -and $_.codec_name -ceq 'aac'}).Count -ne 1 -or @($streams|Where-Object {$_.codec_type -ceq 'video' -and $_.codec_name -ceq 'h264'}).Count -ne 1){throw 'PRODUCT_TRACKS'}
        & $FFmpegPath -nostdin -v error -xerror -i $files[$i].FullName -map 0:v:0 -map 0:a:0 -f null -
        if($LASTEXITCODE -ne 0){throw 'PRODUCT_DECODE'}
        $hashes+=(Get-FileHash -LiteralPath $files[$i].FullName).Hash
    }
    $first=$files[0]
    $h=[IO.File]::Open($first.FullName,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try{
        if((Invoke-C545DRenameOne -FullPath $first.FullName -OutputDirectory $root) -cne 'pending'){throw 'GUARD_RENAME_NOT_DEFERRED'}
        if(!(Test-Path -LiteralPath $first.FullName -PathType Leaf)){throw 'GUARD_FILE_MISSING'}
    }finally{$h.Dispose()}
    $duration=Get-C545DDuration $first.FullName
    if($null -eq $duration){throw 'PRODUCT_DURATION'}
    $first.Refresh()
    $begin=$first.CreationTime
    $stem=('{0:yyyy-MM-dd_HH-mm}_{1:HH-mm}' -f $begin,$begin.AddSeconds([double]$duration))
    $collision=Join-Path $root ($stem+'.mp4')
    [IO.File]::Copy($first.FullName,$collision,$false)
    $collisionHash=(Get-FileHash -LiteralPath $collision).Hash
    foreach($file in $files){
        if((Invoke-C545DRenameOne -FullPath $file.FullName -OutputDirectory $root) -cne 'done'){throw 'PRODUCT_RENAME'}
        if(Test-Path -LiteralPath $file.FullName){throw 'PRODUCT_TEMP_REMAINS'}
    }
    if((Get-FileHash -LiteralPath $collision).Hash -cne $collisionHash){throw 'PRODUCT_COLLISION_OVERWRITE'}
    if(!(Test-Path -LiteralPath (Join-Path $root ($stem+'_02.mp4')) -PathType Leaf)){throw 'PRODUCT_COLLISION_SUFFIX'}
    $renamed=@(Get-ChildItem -LiteralPath $root -File -Filter '*.mp4'|Where-Object {$_.FullName -cne $collision})
    if($renamed.Count -ne 6){throw 'PRODUCT_RENAMED_CENSUS'}
    $after=@(foreach($file in $renamed){
        if($file.Name -cnotmatch '^\d{4}-\d{2}-\d{2}_\d{2}-\d{2}_\d{2}-\d{2}(?:_\d{2,})?\.mp4$'){throw 'PRODUCT_FINAL_NAME'}
        (Get-FileHash -LiteralPath $file.FullName).Hash
    })
    if((($hashes|Sort-Object) -join ',') -cne (($after|Sort-Object) -join ',')){throw 'PRODUCT_RENAME_HASH'}
    Write-Output 'C545D_PRODUCT_FILENAME_PASS,decoded=6,renamed=6,guard_deferred=1,collision_preserved=1,hashes_unchanged=1,watcher=0,actual_rtsp=0,publication=0'
}finally{Remove-Item Env:C545D_CI_PRODUCT_FILENAME_ROOT -ErrorAction SilentlyContinue}
