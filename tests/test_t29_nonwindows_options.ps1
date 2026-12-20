$ErrorActionPreference = 'Stop'

$decoderPath = Join-Path $PSScriptRoot '..\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$source = Get-Content -Raw -LiteralPath $decoderPath
$source = [regex]::Replace($source, '(?s)/\*.*?\*/|//[^\r\n]*', '')

$elseMatch = [regex]::Match($source, '(?m)^#else\s*\r?\n\s*typedef struct NVJPEG2KContext')
if (-not $elseMatch.Success) {
    Write-Error 'Could not isolate the non-Windows decoder branch.'
}
$elseIndex = $elseMatch.Index

$tail = $source.Substring($elseIndex)
$endMatch = [regex]::Match($tail, '(?m)^#endif\s*\r?\n\s*#define OFFSET')
if (-not $endMatch.Success) {
    Write-Error 'Could not isolate the common options section.'
}
$endIfIndex = $elseIndex + $endMatch.Index

$nonWindowsBranch = $source.Substring($elseIndex, $endIfIndex - $elseIndex)
$context = [regex]::Match($nonWindowsBranch, '(?ms)^\s*typedef struct NVJPEG2KContext\s*\{(.*?)^\s*\}\s*NVJPEG2KContext\s*;')
if (-not $context.Success) { throw 'Could not find the non-Windows NVJPEG2KContext definition.' }
$optionsTail = $source.Substring($endIfIndex)
$offsets = @([regex]::Matches($optionsTail, '\bOFFSET\((\w+)\)') |
    ForEach-Object { $_.Groups[1].Value } | Where-Object { $_ -ne 'x' } | Sort-Object -Unique)
if ($offsets.Count -eq 0) {
    throw 'No option offsets were found in the common options section.'
}

Write-Output "=== T29 non-Windows option audit ==="
$missing = @($offsets | Where-Object {
    $context.Groups[1].Value -notmatch ('(?m)^\s*\w+\s+\**\s*' + [regex]::Escape($_) + '\s*;')
})
if ($missing.Count -gt 0) {
    Write-Output "[FAIL] Missing non-Windows option members: $($missing -join ', ')"
    exit 1
}

Write-Output "[PASS] 29-01 All $($offsets.Count) common option offsets have non-Windows struct members."
exit 0
