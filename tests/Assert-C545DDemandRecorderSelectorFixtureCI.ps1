# Hosted CI only. Exercise the actual selector statements extracted from the
# controller AST, without executing any recorder, process lookup or DLL code.
$ErrorActionPreference='Stop'
if($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_OS -cne 'Windows' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'){throw 'CI only'}
$path=Join-Path $PSScriptRoot 'Assert-C545DDemandDualRecorderLiveCI.ps1'
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile($path,[ref]$tokens,[ref]$errors)
if(@($errors).Count){throw 'Controller parse error'}
$collisions=@($ast.FindAll({param($a)
  $a -is [Management.Automation.Language.AssignmentStatementAst] -and
  $a.Left -is [Management.Automation.Language.VariableExpressionAst] -and
  $a.Left.VariablePath.UserPath -ieq 'matches'
},$true))
if($collisions.Count){throw 'Automatic Matches variable collision'}
$select=@()
foreach($name in @('exact','recordCandidates')){
  $nodes=@($ast.FindAll({param($a)
    $a -is [Management.Automation.Language.AssignmentStatementAst] -and
    $a.Left -is [Management.Automation.Language.VariableExpressionAst] -and
    $a.Left.VariablePath.UserPath -ceq $name
  },$true))
  if($nodes.Count -ne 1){throw 'Selector AST coverage'}
  $select+=$nodes[0].Extent.Text
}
$guards=@($ast.FindAll({param($a)
  $a -is [Management.Automation.Language.IfStatementAst] -and
  $a.Clauses.Count -eq 1 -and
  $a.Clauses[0].Item2.Extent.Text -ceq "{throw 'Recording graph qualification mismatch'}"
},$true))
if($guards.Count -ne 1){throw 'Graph guard AST coverage'}
$guard=[scriptblock]::Create($guards[0].Extent.Text)
$selector=[scriptblock]::Create(($select -join [Environment]::NewLine))
$expectedExe='C:\CI_DUMMY\bin\gst-launch-1.0.exe'
$recordProcess=[pscustomobject]@{StartTime=[datetime]'2026-01-01T00:00:00'}
function New-DummyChild([int]$Id,[string]$Exe,[datetime]$Created,[string]$Graph){
  [pscustomobject]@{ProcessId=$Id;ExecutablePath=$Exe;CreationDate=$Created;CommandLine=$Graph}
}
$good='gst-launch-1.0.exe rtspsrc location=rtsp://127.0.0.1/stream1 ! avdec_h264 rtspsrc location=rtsp://127.0.0.1/stream6 ! avdec_h264 avenc_aac ! splitmuxsink max-size-time=3600000000000'
$when=$recordProcess.StartTime.AddSeconds(1)
$children=@(
  (New-DummyChild 101 $expectedExe $when $good),
  (New-DummyChild 102 $expectedExe $when 'gst-launch-1.0.exe videotestsrc ! fakesink'),
  (New-DummyChild 103 'C:\CI_DUMMY\other\gst-launch-1.0.exe' $when $good),
  (New-DummyChild 104 $expectedExe $recordProcess.StartTime.AddSeconds(-1) $good),
  (New-DummyChild 105 $expectedExe $when ($good.Replace('/stream6','/stream2')))
)
. $selector
if($exact.Count -ne 3 -or $recordCandidates.Count -ne 1 -or $recordCandidates[0].ProcessId -ne 101){throw 'Selector positive/negative mismatch'}
. $guard
# A scalar match updates Matches, but the actual selected child stays intact.
if(!('probe123' -match 'probe(\d+)') -or $Matches[1] -cne '123' -or $recordCandidates[0].ProcessId -ne 101){throw 'Automatic variable isolation'}
$rejected=0
foreach($bad in @($good.Replace('avdec_h264','decodebin'),$good.Replace('avenc_aac','voaacenc'),$good.Replace('3600000000000','20000000000'))){
  $children=@(New-DummyChild 201 $expectedExe $when $bad)
  . $selector
  if($recordCandidates.Count -ne 1){throw 'Codec fixture selection'}
  try{. $guard}catch{
    if($_.Exception.Message -ceq 'Recording graph qualification mismatch'){$rejected++;continue}
    throw
  }
  throw 'Wrong graph accepted'
}
if($rejected -ne 3){throw 'Graph fixture coverage'}
Write-Host 'C545D_RECORDER_SELECTOR_FIXTURE_PASS,actual_ast=1,valid=1,excluded=4,wrong_graph=3,matches_isolated=1,real_process=0,release_HOLD=1'
