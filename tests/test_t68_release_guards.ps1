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
foreach ($check in $checks) {
    if (-not (Test-Path -LiteralPath $check.Program -PathType Leaf) -or
        -not (Test-Path -LiteralPath $check.Path -PathType Leaf)) {
        throw "T68 required program or test is missing: $($check.Program), $($check.Path)"
    }
    & $check.Program @($check.Prefix) $check.Path
    if ($LASTEXITCODE -ne 0) { throw "T68 guard test failed (exit $LASTEXITCODE): $($check.Path)" }
}
Write-Host 'T68 PASS: source, provenance and release payload guards'
