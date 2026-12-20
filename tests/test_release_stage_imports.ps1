$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root ('tmp\release-import-enumeration-' + [guid]::NewGuid().ToString('N'))
$stage = Join-Path $work 'stage'
$inner = 'payload'
$payload = Join-Path $stage $inner
try {
    New-Item -ItemType Directory -Path $payload -Force | Out-Null
    foreach ($name in @('player.exe', 'visible.dll', 'hidden.dll', 'notes.txt')) {
        [IO.File]::WriteAllText((Join-Path $payload $name), 'fixture')
    }
    (Get-Item -LiteralPath (Join-Path $payload 'hidden.dll')).Attributes = [IO.FileAttributes]::Hidden
    New-Item -ItemType Directory -Path (Join-Path $payload 'nested.dll') | Out-Null

    foreach ($path in @((Join-Path $root 'agent\make_release_zip.ps1'),
                        (Join-Path $root 'mpv-ac4-repo\agent\make_release_zip.ps1'))) {
        $source = Get-Content -Raw -LiteralPath $path
        $match = [regex]::Match($source, '(?ms)^\s*(Get-ChildItem[^\r\n]*\r?\n\s*\|?\s*(?:Where-Object[^\r\n]*\r?\n\s*)?ForEach-Object\s*\{\s*\$pending\.Enqueue\(\$_\.FullName\)\s*\})')
        if (-not $match.Success) { throw "Could not find release import enumeration in $path" }
        $STAGE_DIR = $stage
        $INNER_DIR = $inner
        $pending = [Collections.Generic.Queue[string]]::new()
        & ([scriptblock]::Create($match.Groups[1].Value))
        $actual = @($pending | ForEach-Object { [IO.Path]::GetFileName($_) } | Sort-Object)
        $expected = @('hidden.dll', 'player.exe', 'visible.dll') | Sort-Object
        if (($actual -join ',') -ne ($expected -join ',')) {
            throw "Release import enumeration missed PE files in $path (actual: $($actual -join ', '))"
        }
    }
    Write-Output 'Release staged PE enumeration: PASS'
} finally {
    if (Test-Path -LiteralPath $work) {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
