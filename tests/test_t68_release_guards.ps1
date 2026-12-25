$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$powershell = (Get-Command powershell.exe).Source
$python = Join-Path $root 'msys64\ucrt64\bin\python.exe'
$checks = @(
    @{ Path = (Join-Path $root 'tests\test_release_source_guard.ps1'); Program = $powershell; Prefix = @('-NoProfile','-ExecutionPolicy','Bypass','-File') },
    @{ Path = (Join-Path $root 'tests\test_build_provenance.py'); Program = $python; Prefix = @() },
    @{ Path = (Join-Path $root 'tests\test_release_payload_guard.py'); Program = $python; Prefix = @() }
    @{ Path = (Join-Path $root 'tests\test_release_upload_guard.py'); Program = $python; Prefix = @() }
    @{ Path = (Join-Path $root 'tests\test_release_stage_imports.ps1'); Program = $powershell; Prefix = @('-NoProfile','-ExecutionPolicy','Bypass','-File') }
)
$runs = @()
foreach ($check in $checks) {
    if (-not (Test-Path -LiteralPath $check.Program -PathType Leaf) -or
        -not (Test-Path -LiteralPath $check.Path -PathType Leaf)) {
        throw "T68 required program or test is missing: $($check.Program), $($check.Path)"
    }
    $logOut = Join-Path $root ('tmp\t68-' + [IO.Path]::GetFileNameWithoutExtension($check.Path) + '.out')
    $logErr = Join-Path $root ('tmp\t68-' + [IO.Path]::GetFileNameWithoutExtension($check.Path) + '.err')
    $argList = @($check.Prefix) + @('"' + $check.Path + '"')
    $proc = Start-Process -FilePath $check.Program -ArgumentList $argList -WindowStyle Hidden -PassThru -RedirectStandardOutput $logOut -RedirectStandardError $logErr
    $null = $proc.Handle
    $runs += [pscustomobject]@{ Check = $check; Process = $proc; Out = $logOut; Err = $logErr }
}
try {
    foreach ($run in $runs) {
        if (-not $run.Process.WaitForExit(120000)) {
            $run.Process.Kill()
            throw "T68 guard test timed out: $($run.Check.Path)"
        }
        if (Test-Path -LiteralPath $run.Out) { Get-Content -LiteralPath $run.Out | Write-Host }
        if ($run.Process.ExitCode -ne 0) {
            if (Test-Path -LiteralPath $run.Err) { Get-Content -LiteralPath $run.Err | Write-Host }
            throw "T68 guard test failed (exit $($run.Process.ExitCode)): $($run.Check.Path)"
        }
    }
} finally {
    foreach ($run in $runs) {
        if ($run.Process -and -not $run.Process.HasExited) { $run.Process.Kill() }
        if ($run.Process) { $run.Process.Dispose() }
        Remove-Item -LiteralPath $run.Out, $run.Err -Force -ErrorAction SilentlyContinue
    }
}
Write-Host 'T68 PASS: source, provenance and release payload guards'
