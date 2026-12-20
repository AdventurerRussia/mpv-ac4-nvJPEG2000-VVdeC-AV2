param(
    [ValidateRange(1, 1500000)] [int]$Fuzz = 200000,
    [switch]$VerifyRedGreen
)
$ErrorActionPreference = 'Stop'
$python = 'R:\msys64\ucrt64\bin\python.exe'
$runner = 'R:\agent\parser_fuzz.py'
if (-not (Test-Path -LiteralPath $python -PathType Leaf)) {
    throw "T60 Python runtime not found: $python"
}
$arguments = @($runner, '--fuzz', "$Fuzz")
if ($VerifyRedGreen) { $arguments += '--verify-red-green' }
& $python @arguments
$code = $LASTEXITCODE
if ($code -ne 0) {
    throw "T60 parser fuzz failed with exit code $code."
}
$global:LASTEXITCODE = 0
