$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$id = [guid]::NewGuid().ToString('N')
$stage = Join-Path $root "tmp\environment-guards-$id"
$envScript = Join-Path $root 'agent\env.ps1'
$msys = 'R:\agent\msys.ps1'
$ps = (Get-Command powershell.exe).Source
New-Item -ItemType Directory -Path (Join-Path $stage 'agent') -Force | Out-Null
try {
    # A separate checkout with the same marker must not be accepted for R:.
    Copy-Item -LiteralPath $envScript -Destination (Join-Path $stage 'agent\env.ps1')
    $ErrorActionPreference = 'Continue'
    $wrongOutput = & $ps -NoProfile -ExecutionPolicy Bypass -File (Join-Path $stage 'agent\env.ps1') 2>&1
    $wrongExit = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($wrongExit -eq 0 -or ($wrongOutput -join ' ') -notmatch 'different directory') {
        throw "Wrong project was accepted: $wrongOutput"
    }
    & $ps -NoProfile -ExecutionPolicy Bypass -File $envScript
    if ($LASTEXITCODE -ne 0) { throw 'Correct physical project root was rejected' }
    & $ps -NoProfile -ExecutionPolicy Bypass -File 'R:\agent\env.ps1'
    if ($LASTEXITCODE -ne 0) { throw 'Correct R: alias was rejected' }

    # An overlapping invocation must not run while another command owns the
    # temporary compiler DLLs. The second command checks the first's marker.
    $unixStage = "/r/tmp/environment-guards-$id"
    $firstCommand = "touch $unixStage/ready; sleep 3; touch $unixStage/done"
    $secondCommand = "test -f $unixStage/done"
    $args1 = @('-NoProfile','-ExecutionPolicy','Bypass','-File',$msys,('"' + $firstCommand + '"'))
    $args2 = @('-NoProfile','-ExecutionPolicy','Bypass','-File',$msys,('"' + $secondCommand + '"'))
    $first = Start-Process -FilePath $ps -ArgumentList $args1 -PassThru -WindowStyle Hidden
    try {
        $deadline = (Get-Date).AddSeconds(30)
        while (-not (Test-Path -LiteralPath (Join-Path $stage 'ready'))) {
            if ($first.HasExited -or (Get-Date) -gt $deadline) { throw 'First MSYS command did not start' }
            Start-Sleep -Milliseconds 100
        }
        $second = Start-Process -FilePath $ps -ArgumentList $args2 -PassThru -WindowStyle Hidden
        if (-not $second.WaitForExit(30000)) { $second.Kill(); throw 'Second MSYS command timed out' }
        if ($second.ExitCode -ne 0) { throw "Concurrent MSYS command ran before the first finished (exit $($second.ExitCode))" }
        if (-not $first.WaitForExit(30000) -or $first.ExitCode -ne 0) { throw 'First MSYS command failed' }
    } finally {
        if (-not $first.HasExited) { $first.Kill() }
    }

    # Reentrant use from a foreground child must not deadlock on the mutex.
    & $ps -NoProfile -ExecutionPolicy Bypass -File $msys "timeout 15s powershell.exe -NoProfile -ExecutionPolicy Bypass -File R:/agent/msys.ps1 'exit 0'"
    if ($LASTEXITCODE -ne 0) { throw "Nested MSYS command failed or timed out: $LASTEXITCODE" }
    Write-Output 'Environment guard regressions: PASS'
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
}
