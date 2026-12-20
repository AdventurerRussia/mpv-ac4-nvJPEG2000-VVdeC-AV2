param([string]$MsysScript = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $MsysScript) { $MsysScript = Join-Path $root 'agent\msys.ps1' }
$id = [guid]::NewGuid().ToString('N')
$stage = Join-Path $root "tmp\msys-stage-test-$id"
$unix = "/r/tmp/msys-stage-test-$id"
$ps = (Get-Command powershell.exe).Source
$oldWinDir = $env:WINDIR
$oldFixture = $env:MPV_AC4_TEST_STAGE_ROOT
$first = $null
$second = $null
try {
    $dirs = @('agent', 'msys64\ucrt64\bin', 'msys64\usr\bin',
              'msys64\ucrt64\lib\gcc\x86_64-w64-mingw32\1',
              'msys64\ucrt64\x86_64-w64-mingw32\bin')
    foreach ($dir in $dirs) { New-Item -ItemType Directory -Path (Join-Path $stage $dir) -Force | Out-Null }
    Copy-Item -LiteralPath $MsysScript -Destination (Join-Path $stage 'agent\msys.ps1')
    $fakeRoot = (Join-Path $stage 'msys64').Replace("'", "''")
    [IO.File]::WriteAllText((Join-Path $stage 'agent\env.ps1'), "`$env:MPV_AC4_MSYS_ROOT = '$fakeRoot'`n")
    [IO.File]::WriteAllText((Join-Path $stage 'msys64\ucrt64\bin\libgmp-10.dll'), 'fake DLL')
    [IO.File]::WriteAllText((Join-Path $stage 'msys64\ucrt64\lib\gcc\x86_64-w64-mingw32\1\cc1.exe'), 'fake compiler')
    $compile = "gcc -std=c11 -O2 -static /r/tests/test_msys_stage_stub.c -o $unix/msys64/usr/bin/bash.exe"
    & $ps -NoProfile -ExecutionPolicy Bypass -File 'R:\agent\msys.ps1' $compile
    if ($LASTEXITCODE -ne 0) { throw 'Could not compile fake bash helper' }

    $env:WINDIR = $stage
    $env:MPV_AC4_TEST_STAGE_ROOT = $stage
    $fakeScript = '"' + (Join-Path $stage 'agent\msys.ps1') + '"'
    $first = Start-Process -FilePath $ps -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',$fakeScript,'owner') -PassThru -WindowStyle Hidden
    $deadline = (Get-Date).AddSeconds(30)
    while (-not (Test-Path -LiteralPath (Join-Path $stage 'ready'))) {
        if ($first.HasExited -or (Get-Date) -gt $deadline) { throw 'Fake owner did not start' }
        Start-Sleep -Milliseconds 100
    }
    $second = Start-Process -FilePath $ps -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',$fakeScript,'follower') -PassThru -WindowStyle Hidden
    if (-not $second.WaitForExit(30000)) { throw 'Fake follower timed out' }
    if (-not $first.WaitForExit(30000) -or $first.ExitCode -ne 0) { throw 'Fake owner failed' }
    if ($second.ExitCode -ne 0) { throw "Staged DLL disappeared during a concurrent invocation: exit $($second.ExitCode)" }
    $target = Join-Path $stage 'msys64\ucrt64\lib\gcc\x86_64-w64-mingw32\1\libgmp-10.dll'
    if (Test-Path -LiteralPath $target) { throw 'Staged DLL was not cleaned after the last command' }
    Write-Output 'MSYS concurrent runtime staging: PASS'
} finally {
    foreach ($process in @($first,$second)) { if ($process -and -not $process.HasExited) { $process.Kill() } }
    $env:WINDIR = $oldWinDir
    $env:MPV_AC4_TEST_STAGE_ROOT = $oldFixture
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
}
