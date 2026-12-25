$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$fixtureRoot = Join-Path $root 'samples\codec_matrix'
$manifestPath = Join-Path $fixtureRoot 'manifest.json'
$tempRoot = Join-Path $root 'tmp'
$stage = Join-Path $tempRoot "codec-matrix-$PID"
$resultsDir = Join-Path $root 'tests\results\codec_matrix\latest'
$reportPath = Join-Path $resultsDir 'latest.md'
$durationLimit = 5.0
$frameLimit = 12

if (-not (Test-Path -LiteralPath $buildExe)) {
    throw "Rebuilt mpv binary is missing: $buildExe"
}
if (-not (Test-Path -LiteralPath (Join-Path $playerDir 'mpv.exe'))) {
    throw "Portable player directory is missing mpv.exe: $playerDir"
}
if (-not (Test-Path -LiteralPath $manifestPath)) {
    throw "Codec fixtures are missing: $manifestPath. Run R:\agent\prepare_codec_matrix.ps1 once before the general test."
}

try {
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
} catch {
    throw "Codec fixture manifest is invalid: $manifestPath ($($_.Exception.Message))"
}

if ([double]$manifest.duration_limit_seconds -ne $durationLimit) {
    throw "Codec fixture manifest has an unexpected duration limit: $($manifest.duration_limit_seconds)s"
}

$fixtures = @($manifest.fixtures)
if ($fixtures.Count -ne 3) {
    throw "Codec fixture manifest must contain exactly three player fixtures, found $($fixtures.Count)"
}
$expected = @{
    JPEG2000 = @('jpeg2000', 'jpeg2000_nvjpeg', 'jpeg2000_5s.mkv')
    VVC = @('vvc', 'libvvdec', 'vvc_5s.mkv')
    AV2 = @('av2', 'libdav2d', 'av2_5s.mkv')
}
$expectedCodecs = @($expected.Keys)
$actualCodecs = @($fixtures | ForEach-Object { [string]$_.name })
if (Compare-Object ($expectedCodecs | Sort-Object) ($actualCodecs | Sort-Object)) {
    throw 'The manifest must contain one fixture for each expected codec.'
}

foreach ($fixture in $fixtures) {
    $codec, $decoder, $file = $expected[[string]$fixture.name]
    if ($fixture.decoder -cne $decoder -or $fixture.path -cne $file -or
        $fixture.probe.codec -cne $codec -or $fixture.probe.file -cne $file -or
        [int]$fixture.probe.width -le 0 -or [int]$fixture.probe.height -le 0) {
        throw "Fixture identity mismatch for $($fixture.name)"
    }
    if ([double]$fixture.probe.duration -le 0 -or [double]$fixture.probe.duration -gt $durationLimit) {
        throw "Unexpected fixture duration: $($fixture.name)"
    }
    $fixturePath = Join-Path $fixtureRoot ([string]$fixture.path)
    if (-not (Test-Path -LiteralPath $fixturePath)) {
        throw "Codec fixture is missing: $fixturePath. Run R:\agent\prepare_codec_matrix.ps1."
    }
    $actualHash = (Get-FileHash -LiteralPath $fixturePath -Algorithm SHA256).Hash.ToLowerInvariant()
    $expectedHash = [string]$fixture.probe.sha256
    if ([string]::IsNullOrWhiteSpace($expectedHash) -or $actualHash -ne $expectedHash.ToLowerInvariant()) {
        throw "Codec fixture hash mismatch: $fixturePath. Run R:\agent\prepare_codec_matrix.ps1."
    }
}

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null
if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null

$results = @()

function Add-Result {
    param(
        [string]$Name,
        [string]$Decoder,
        [string]$Status,
        [string]$Details,
        [string]$Artifact
    )

    $script:results += [PSCustomObject]@{
        Codec    = $Name
        Decoder  = $Decoder
        Status   = $Status
        Details  = $Details
        Artifact = $Artifact
    }
    $color = if ($Status -eq 'PASS') { 'Green' } else { 'Red' }
    Write-Host ("[{0}] {1}: {2}" -f $Status, $Name, $Details) -ForegroundColor $color
}

function Start-PlayerFixture {
    param([object]$Fixture)

    $fixturePath = Join-Path $fixtureRoot ([string]$Fixture.path)
    $safeName = ([string]$Fixture.name -replace '[^A-Za-z0-9]+', '_').ToLowerInvariant()
    $logName = "codec_matrix_$safeName.log"
    $decoder = [string]$Fixture.decoder
    $arguments = @(
        '--no-config',
        '--load-scripts=no',
        '--vo=null',
        '--ao=null',
        '--audio=no',
        '--hwdec=no',
        '--osc=no',
        '--input-terminal=no',
        '--keep-open=no',
        '--idle=no',
        ('--frames=' + $frameLimit),
        ('--vd=' + $decoder),
        '--msg-level=all=v',
        ('--log-file=' + $logName),
        ('"' + $fixturePath + '"')
    )
    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $arguments
    return [pscustomobject]@{
        Fixture     = $Fixture
        FixturePath = $fixturePath
        LogName     = $logName
        Decoder     = $decoder
        Process     = $process
    }
}

function Complete-PlayerFixture {
    param([object]$Run)

    $Fixture = $Run.Fixture
    $fixturePath = $Run.FixturePath
    $logName = $Run.LogName
    $savedLog = Join-Path $resultsDir $logName
    $decoder = $Run.Decoder

    try {
        $exitCode = Wait-TestExit $Run.Process 25
        $log = Join-Path $stage $logName
        if (-not (Test-Path -LiteralPath $log)) {
            throw "mpv exited with code $exitCode without a runtime log"
        }
        Copy-Item -LiteralPath $log -Destination $savedLog -Force
        $text = Get-Content -LiteralPath $log -Raw

        if ($exitCode -ne 0) {
            throw "mpv exited with code $exitCode"
        }
        if ($text -notmatch ('Selected decoder: ' + [regex]::Escape($decoder) + '\s+-')) {
            throw "runtime log does not prove that decoder '$decoder' was selected"
        }
        if ($text -notmatch 'finished playback, success') {
            throw 'runtime log does not contain successful playback completion'
        }
        $size = "$($Fixture.probe.width)x$($Fixture.probe.height)"
        if ($text -notmatch ('VO: \[null\] ' + [regex]::Escape($size) + '\s') -or
            $text -notmatch 'first video frame after restart shown' -or
            $text -match 'Error while decoding|Error decoding|\[e\]\[ffmpeg/video\]') {
            throw "runtime log does not prove successful output at $size"
        }

        $details = [string]::Format(
            [Globalization.CultureInfo]::InvariantCulture,
            'player playback completed; fixture duration={0:F3}s; decoded frames={1} (parallel)',
            [double]$Fixture.probe.duration, $frameLimit
        )
        Add-Result ([string]$Fixture.name) $decoder 'PASS' $details $fixturePath
    } catch {
        if (Test-Path -LiteralPath (Join-Path $stage $logName)) {
            Copy-Item -LiteralPath (Join-Path $stage $logName) -Destination $savedLog -Force
        }
        Add-Result ([string]$Fixture.name) $decoder 'FAIL' $_.Exception.Message $fixturePath
    }
}

try {
    Write-Host '==========================================================' -ForegroundColor Cyan
    Write-Host "      T30 Player Codec Matrix ($frameLimit frames, parallel)      " -ForegroundColor Cyan
    Write-Host '==========================================================' -ForegroundColor Cyan
    Write-Host ("Fixture manifest: {0}" -f $manifestPath)
    Write-Host 'Runtime rule: T30 only launches staged mpv; it never invokes FFmpeg.'

    # Use the complete portable DLL set and replace only mpv.exe with the
    # rebuilt binary. This is the same deterministic loader setup used by the
    # other player integration tests.
    Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
    Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force

    $runs = @($fixtures | ForEach-Object { Start-PlayerFixture $_ })
    foreach ($run in $runs) {
        Complete-PlayerFixture $run
    }
} finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$reportLines = @(
    '# T30 Player Codec Matrix',
    '',
    '- Runtime test: launches the staged rebuilt `mpv.exe`; it never invokes FFmpeg or performs encoding.',
    '- Fixtures: prepared once by `agent/prepare_codec_matrix.ps1`.',
    "- Playback limit: $frameLimit decoded frames per fixture (parallel execution).",
    '',
    '| Codec | Decoder | Status | Details | Fixture |',
    '|---|---|---|---|---|'
)
foreach ($result in $results) {
    $details = ($result.Details -replace '\|', '\\|')
    $reportLines += ("| {0} | {1} | {2} | {3} | {4} |" -f
        $result.Codec, $result.Decoder, $result.Status, $details, $result.Artifact)
}
Set-Content -LiteralPath $reportPath -Value $reportLines -Encoding UTF8
$results | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $resultsDir 'latest.json') -Encoding UTF8

$passed = @($results | Where-Object { $_.Status -eq 'PASS' }).Count
$failed = @($results | Where-Object { $_.Status -eq 'FAIL' }).Count
Write-Host '==========================================================' -ForegroundColor Cyan
Write-Host ("T30 summary: {0} PASS, {1} FAIL. Report: {2}" -f $passed, $failed, $reportPath) -ForegroundColor $(if ($failed -eq 0) { 'Green' } else { 'Red' })

if ($failed -gt 0) {
    exit 1
}
exit 0
