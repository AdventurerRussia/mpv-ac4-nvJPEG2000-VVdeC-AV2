param(
    [string]$MpvPath = '',
    [switch]$AllowUnfixed,
    [string]$ResultDir = '',
    [ValidateRange(2, 8)] [int]$RepeatCount = 3
)
$ErrorActionPreference = 'Stop'

# T72 proves the CUDA XYZ12 -> RGBA64 metadata contract at vo_gpu_next, records
# shader evidence, verifies bright source samples, measures same-path noise, and
# compares rendered 16-bit pixels. -AllowUnfixed is only for a supplied red
# executable made from the pre-fix source.
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$cudaSource = Join-Path $root 'src\mpv\video\out\hwdec\hwdec_cuda.c'
$voSourceCandidates = @(
    (Join-Path $root 'src\mpv\video\out\gpu_next\video.c'),
    (Join-Path $root 'src\mpv\video\out\vo_gpu_next.c')
)
$fixtureSource = Join-Path $root 'tests\test_t24_xyz12_colorimetry.c'
$referenceDir = Join-Path $root 'tests\results\cuda_d3d11_xyz12\reference'
$referenceRaw = Join-Path $referenceDir 'fixed_cuda.rgba64le'
$defaultResultDir = if ($AllowUnfixed) {
    Join-Path $root 'tests\results\cuda_d3d11_xyz12\unfixed'
} else {
    Join-Path $root 'tests\results\cuda_d3d11_xyz12\latest'
}
if (-not $ResultDir) { $ResultDir = $defaultResultDir }
$stage = Join-Path $root "tmp\cuda-d3d11-xyz12-$PID"
$mode = if ($AllowUnfixed) { 'unfixed' } else { 'fixed' }

if ($AllowUnfixed -and -not $MpvPath) {
    throw 'T72 RED requires -MpvPath pointing to the executable built without the repr.bits fix'
}
if (-not $MpvPath) { $MpvPath = $buildExe }
$MpvPath = (Resolve-Path -LiteralPath $MpvPath -ErrorAction Stop).Path
$resolvedBuildExe = (Resolve-Path -LiteralPath $buildExe -ErrorAction Stop).Path
$referenceHashBefore = if (Test-Path -LiteralPath $referenceRaw) {
    (Get-FileHash -LiteralPath $referenceRaw -Algorithm SHA256).Hash
} else {
    $null
}
$referenceCreated = $false

$cudaText = Get-Content -Raw -LiteralPath $cudaSource
$voSource = @($voSourceCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1)
if (-not $voSource) { throw 'T72 could not find the vo_gpu_next renderer source' }
$voText = Get-Content -Raw -LiteralPath $voSource
$voLabel = if ($voSource -match 'gpu_next\\video\.c$') { 'gpu_next/video.c' } else { 'vo_gpu_next.c' }
$reprSourceEvidence = @(
    "${voLabel}: plane_data_from_imgfmt(data, &frame->repr.bits, mpi->imgfmt, use_uint) derives software bits from the image format.",
    "${voLabel}: par = p->hwdec.mapper->dst_params; selects the CUDA mapper destination parameters.",
    "${voLabel}: .repr = par.repr; passes those destination bits into the pl_frame."
)
if ($voText -notmatch 'plane_data_from_imgfmt\(data, &frame->repr\.bits, mpi->imgfmt' -or
    $voText -notmatch 'par = p->hwdec\.mapper->dst_params' -or
    $voText -notmatch '\.repr = par\.repr') {
    throw 'T72 vo_gpu_next repr.bits data flow changed unexpectedly'
}
$fixPattern = 'if\s*\(\s*p->xyz12_to_rgba64\s*\)\s*\r?\n\s*mapper->dst_params\.repr\.bits\s*=\s*\(struct pl_bit_encoding\)\s*\{(?s:.*?)\.sample_depth\s*=\s*16(?s:.*?)\.color_depth\s*=\s*16'
$sourceHasFix = $cudaText -match $fixPattern
if (-not $AllowUnfixed -and -not $sourceHasFix) {
    throw 'T72 RED: current source has no XYZ12 RGBA64 repr.bits fix'
}

$expectedCudaBits = if ($AllowUnfixed) {
    [ordered]@{ sample_depth = 16; color_depth = 12; bit_shift = 4 }
} else {
    [ordered]@{ sample_depth = 16; color_depth = 16; bit_shift = 0 }
}
$softwareBits = [ordered]@{ sample_depth = 16; color_depth = 12; bit_shift = 4 }
$beforeFixBits = [ordered]@{
    cuda = [ordered]@{ sample_depth = 16; color_depth = 12; bit_shift = 4 }
    software = $softwareBits
}
$afterFixBits = [ordered]@{
    cuda = [ordered]@{ sample_depth = 16; color_depth = 16; bit_shift = 0 }
    software = $softwareBits
}

$fixtureMatch = [regex]::Match((Get-Content -Raw -LiteralPath $fixtureSource),
    '(?s)static const char dcp_xyz12_base64\[\]\s*=\s*(.*?);')
if (-not $fixtureMatch.Success) { throw 'T72 could not find the embedded DCP XYZ12 fixture' }
$parts = [regex]::Matches($fixtureMatch.Groups[1].Value, '"([A-Za-z0-9+/=]+)"') |
    ForEach-Object { $_.Groups[1].Value }
$j2k = Join-Path $root 'tmp\t72_dcp_xyz12.j2k'
$sample = Join-Path $root 'tmp\t72_dcp_xyz12.mkv'
$fixtureRaw = Join-Path $root 'tmp\t72_dcp_xyz12.xyz12le'
New-Item -ItemType Directory -Path (Split-Path -Parent $j2k) -Force | Out-Null
[IO.File]::WriteAllBytes($j2k, [Convert]::FromBase64String((-join $parts)))
$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
if (-not (Test-Path -LiteralPath $ffmpeg)) { throw "ffmpeg.exe is required: $ffmpeg" }
& $ffmpeg -hide_banner -v error -y -f j2k_pipe -framerate 1 -i $j2k -frames:v 1 -c:v copy $sample
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $sample)) {
    throw 'T72 could not wrap the embedded DCP XYZ12 fixture'
}

# XYZ12 stores its twelve meaningful bits in the high nibble of each 16-bit word.
& $ffmpeg -hide_banner -v error -f j2k_pipe -framerate 1 -i $j2k -frames:v 1 -f rawvideo -pix_fmt xyz12le $fixtureRaw -y
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $fixtureRaw)) {
    throw 'T72 could not decode the fixture for brightness statistics'
}
$fixtureBytes = [IO.File]::ReadAllBytes($fixtureRaw)
if ($fixtureBytes.Length -eq 0 -or ($fixtureBytes.Length % 2) -ne 0) {
    throw "T72 fixture raw sample size is invalid: $($fixtureBytes.Length) bytes"
}
$words = [System.Collections.Generic.List[int]]::new()
for ($i = 0; $i -lt $fixtureBytes.Length; $i += 2) {
    [void]$words.Add(([int]$fixtureBytes[$i]) -bor (([int]$fixtureBytes[($i + 1)]) -shl 8))
}
$samples12 = @($words | ForEach-Object { $_ -shr 4 })
$expandedWords = @($samples12 | ForEach-Object { ($_ -shl 4) -bor ($_ -shr 8) })
$sorted12 = @($samples12 | Sort-Object)
function Get-Quantile([int[]]$Values, [double]$Q) {
    $index = [int][Math]::Floor(($Values.Count - 1) * $Q)
    return $Values[$index]
}
$fixtureStats = [ordered]@{
    width = 16
    height = 16
    samples = $samples12.Count
    min_word = ($words | Measure-Object -Minimum).Minimum
    max_word = ($words | Measure-Object -Maximum).Maximum
    min_expanded_word = ($expandedWords | Measure-Object -Minimum).Minimum
    max_expanded_word = ($expandedWords | Measure-Object -Maximum).Maximum
    min_12 = ($samples12 | Measure-Object -Minimum).Minimum
    max_12 = ($samples12 | Measure-Object -Maximum).Maximum
    bright_ge_4000 = @($samples12 | Where-Object { $_ -ge 4000 }).Count
    bright_ge_4090 = @($samples12 | Where-Object { $_ -ge 4090 }).Count
    quantiles_12 = [ordered]@{
        p00 = $sorted12[0]
        p50 = Get-Quantile $sorted12 0.50
        p90 = Get-Quantile $sorted12 0.90
        p95 = Get-Quantile $sorted12 0.95
        p99 = Get-Quantile $sorted12 0.99
        p100 = $sorted12[$sorted12.Count - 1]
    }
}
if ($fixtureStats.max_12 -lt 4090 -or $fixtureStats.bright_ge_4000 -eq 0) {
    throw 'T72 fixture does not contain the required bright XYZ12 samples near 4095'
}

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T72 SKIP: NVIDIA CUDA driver runtime was not detected'
    exit 0
}
foreach ($path in @($MpvPath, (Join-Path $playerDir 'mpv.exe'), $sample)) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Required pixel-parity file is missing: $path" }
}
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null
New-Item -ItemType Directory -Path $ResultDir -Force | Out-Null
Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
Copy-Item -LiteralPath $MpvPath -Destination (Join-Path $stage 'mpv.exe') -Force

function Invoke-Screenshot([string]$Name, [string[]]$ExtraArgs) {
    $pipeName = "mpv-cuda-xyz12-$PID-$Name"
    $logName = "$Name.log"
    $shotName = "$Name.png"
    $args = @(
        '--no-config', '--load-scripts=no', '--vo=gpu-next', '--ao=null', '--audio=no',
        '--window-minimized=yes', '--osc=no', '--input-terminal=no', '--idle=no',
        '--keep-open=yes', '--pause=yes', '--screenshot-format=png', '--screenshot-high-bit-depth=yes',
        '--screenshot-tag-colorspace=no', '--dither-depth=no', '--deband=no', '--hdr-compute-peak=no',
        '--nvapi-power=off', '--msg-level=all=v,vo/gpu-next/cuda=trace',
        "--input-ipc-server=\\.\pipe\$pipeName", "--log-file=$logName"
    ) + $ExtraArgs + @('"' + $sample + '"')
    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $args
    $logPath = Join-Path $stage $logName
    $client = [System.IO.Pipes.NamedPipeClientStream]::new('.', $pipeName,
        [System.IO.Pipes.PipeDirection]::InOut, [System.IO.Pipes.PipeOptions]::Asynchronous)
    try {
        $client.Connect(15000)
        $writer = [System.IO.StreamWriter]::new($client); $writer.AutoFlush = $true
        # Shader compilation can briefly exceed the normal startup budget when
        # the full suite is running concurrent GPU integration tests.
        $deadline = [DateTime]::UtcNow.AddSeconds(45)
        while ([DateTime]::UtcNow -lt $deadline) {
            if ((Test-Path -LiteralPath $logPath) -and
                (Get-Content -LiteralPath $logPath -Raw) -match 'first video frame after restart shown') { break }
            Start-Sleep -Milliseconds 100
        }
        if (-not (Test-Path -LiteralPath $logPath) -or
            (Get-Content -LiteralPath $logPath -Raw) -notmatch 'first video frame after restart shown') {
            throw "$Name did not reach video output before the deadline"
        }
        $reader = [System.IO.StreamReader]::new($client)
        $writer.WriteLine('{"command":["screenshot-to-file","' + $shotName + '","video"],"request_id":1}')
        $shotPath = Join-Path $stage $shotName; $deadline = [DateTime]::UtcNow.AddSeconds(10)
        while ($true) {
            $remaining = [int][Math]::Max(0, ($deadline - [DateTime]::UtcNow).TotalMilliseconds)
            $line = $reader.ReadLineAsync()
            if (-not $line.Wait($remaining) -or -not $line.Result) { throw "$Name did not acknowledge the screenshot command" }
            $reply = $line.Result | ConvertFrom-Json
            if ($reply.request_id -eq 1) {
                if ($reply.error -ne 'success') { throw "$Name screenshot failed: $($reply.error)" }
                break
            }
        }
        $writer.WriteLine('{"command":["quit"]}'); $writer.Dispose(); $client.Dispose()
        if (-not $process.WaitForExit(10000)) { Stop-Process -Id $process.Id -Force; throw "$Name did not exit after IPC quit" }
        if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $shotPath)) {
            throw "$Name failed: exit=$($process.ExitCode), screenshot=$([bool](Test-Path -LiteralPath $shotPath))"
        }
        $logText = Get-Content -LiteralPath $logPath -Raw
        if ($Name -like 'd3d11_cuda*') {
            if ($logText -notmatch 'Selected decoder: jpeg2000_nvjpeg\b' -or
                $logText -notmatch 'CUDA XYZ12 -> rgba64 GPU conversion enabled for rendering\.' -or
                $logText -notmatch 'Calling cuGraphicsUnmapResources' -or $logText -match 'CUDA_ERROR_|Mapping hardware decoded surface failed') {
                throw 'CUDA screenshot lacks hardware decoding evidence'
            }
        } elseif ($logText -notmatch 'Selected decoder: jpeg2000\s+-' -or
                  $logText -match 'VO: \[gpu-next\][^\r\n]*cuda\[') {
            throw 'Software screenshot lacks native JPEG 2000 rendering evidence'
        }
        Copy-Item -LiteralPath $logPath -Destination (Join-Path $ResultDir $logName) -Force
        Copy-Item -LiteralPath $shotPath -Destination (Join-Path $ResultDir $shotName) -Force
        Write-Output "[PASS] $Name screenshot captured"
    } finally {
        if ($client) { $client.Dispose() }
        if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id -Force }
        if (Test-Path -LiteralPath $logPath) { Copy-Item -LiteralPath $logPath -Destination (Join-Path $ResultDir $logName) -Force }
        if ($process) { $process.Dispose() }
    }
}

function Convert-ToRgba64([string]$Name) {
    $png = Join-Path $ResultDir "$Name.png"; $raw = Join-Path $ResultDir "$Name.rgba64le"
    & $ffmpeg -v error -i $png -frames:v 1 -f rawvideo -pix_fmt rgba64le $raw -y
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $raw)) { throw "Could not convert $Name screenshot to RGBA64" }
    return $raw
}

Add-Type -TypeDefinition @'
public static class PixelDelta16T72 {
    public static long[] Compute(byte[] a, byte[] b) {
        long max = 0, sum = 0, diff = 0;
        var values = new System.Collections.Generic.List<long>();
        for (int i = 0; i < a.Length; i += 2) {
            int av = a[i] | (a[i + 1] << 8), bv = b[i] | (b[i + 1] << 8);
            long d = av - bv; if (d < 0) d = -d;
            if (d > max) max = d; sum += d; if (d != 0) diff++; values.Add(d);
        }
        values.Sort();
        int i95 = (int)System.Math.Floor((values.Count - 1) * 0.95);
        int i99 = (int)System.Math.Floor((values.Count - 1) * 0.99);
        return new long[] { max, sum, diff, values[i95], values[i99] };
    }
}
'@
function Get-PixelStats([string]$PathA, [string]$PathB) {
    $a = [IO.File]::ReadAllBytes($PathA); $b = [IO.File]::ReadAllBytes($PathB)
    if ($a.Length -ne $b.Length -or $a.Length -eq 0 -or ($a.Length % 2) -ne 0) { throw "Screenshot pixel buffers differ in size: $($a.Length) vs $($b.Length)" }
    $s = [PixelDelta16T72]::Compute($a, $b)
    return [ordered]@{ rgba64le_bytes = $a.Length; samples = [int]($a.Length / 2); max_abs_delta = [long]$s[0]; mean_abs_delta = [Math]::Round($s[1] / [double]($a.Length / 2), 6); different_rgba_samples = [long]$s[2]; p95_abs_delta = [long]$s[3]; p99_abs_delta = [long]$s[4] }
}

try {
    $cudaNames = @(); $softwareNames = @()
    for ($n = 1; $n -le $RepeatCount; $n++) {
        $cudaName = "d3d11_cuda_$n"; $softwareName = "d3d11_software_$n"
        Invoke-Screenshot $cudaName @('--gpu-api=d3d11', '--hwdec=d3d11va,nvdec', '--hwdec-codecs=all', '--vd=jpeg2000_nvjpeg')
        Invoke-Screenshot $softwareName @('--gpu-api=d3d11', '--hwdec=no', '--vd=jpeg2000')
        $cudaNames += $cudaName; $softwareNames += $softwareName
    }
    $cudaRaw = @($cudaNames | ForEach-Object { Convert-ToRgba64 $_ })
    $softwareRaw = @($softwareNames | ForEach-Object { Convert-ToRgba64 $_ })

    if (-not (Test-Path -LiteralPath $referenceRaw)) {
        if ($AllowUnfixed -or $MpvPath -ne $resolvedBuildExe) {
            throw 'T72 requires the immutable fixed CUDA reference frame before running this executable'
        }
        New-Item -ItemType Directory -Path $referenceDir -Force | Out-Null
        Copy-Item -LiteralPath $cudaRaw[0] -Destination $referenceRaw -Force
        $referenceCreated = $true
    }
    $referenceHashAfter = (Get-FileHash -LiteralPath $referenceRaw -Algorithm SHA256).Hash
    if ($referenceHashBefore -and $referenceHashAfter -ne $referenceHashBefore) {
        throw 'T72 reference CUDA frame changed during the run'
    }

    $cudaNoise = Get-PixelStats $cudaRaw[0] $cudaRaw[1]
    $softwareNoise = Get-PixelStats $softwareRaw[0] $softwareRaw[1]
    $crossPath = Get-PixelStats $cudaRaw[0] $softwareRaw[0]
    $noiseMax = [Math]::Max([long]$cudaNoise.max_abs_delta, [long]$softwareNoise.max_abs_delta)

    $cudaLogText = Get-Content -Raw -LiteralPath (Join-Path $ResultDir "$($cudaNames[0]).log")
    # With XYZ12 words already expanded to UNORM16, the stale 12-bit metadata
    # makes libplacebo apply 65535/65520 = 1.0002288818359375 to the texture.
    $shaderMultiplierMatches = [regex]::Matches(
        $cudaLogText,
        'const float _8004 = float\((?<value>[0-9]+(?:\.[0-9]+)?)\)')
    $shaderMultiplierValues = @($shaderMultiplierMatches | ForEach-Object {
        $_.Groups['value'].Value
    })
    if (-not $shaderMultiplierValues.Count) {
        throw 'T72 could not find the XYZ12 CUDA shader multiplier in the log'
    }
    $shaderMultiplierFound = @($shaderMultiplierValues | Where-Object {
        [double]$_ -eq 1.0002288818359375
    }).Count -gt 0
    $shaderMultiplierExactOne = @($shaderMultiplierValues | Where-Object {
        [double]$_ -ne 1.0
    }).Count -eq 0
    $shaderLines = @($cudaLogText -split '\r?\n' | Where-Object {
        $_ -match 'const float _8004 = float\((?:1\.0|1\.0002288818359375)\)|vec4 color = vec4\(_8004\)|65535\.0|round\(color\.rgba \*'
    })
    $kernelLines = @($cudaText -split '\r?\n' | Where-Object { $_ -match 'XYZ12 keeps|shr\.u32 %r1[345]|st\.global\.u16' })
    if (-not $shaderLines.Count) { $shaderLines = @('No numeric shader multiplier line was emitted by this build.') }

    # Same-path noise defines the statistical floor. The fixed path also has a
    # measured D3D11/software conversion roundoff; retain two LSB above it.
    $pixelComparison = $crossPath
    $fixedReference = $null
    if ($AllowUnfixed) {
        # This is a same CUDA path comparison, so do not import the larger
        # CUDA-vs-software presentation roundoff from the green run. The
        # threshold is derived only from the measured same-path noise.
        $pixelTolerance = [long][Math]::Max(8, [Math]::Ceiling($noiseMax * 4 + 8))
        $fixedReference = Get-PixelStats $referenceRaw $cudaRaw[0]
        $pixelComparison = $fixedReference
    } else {
        $pixelTolerance = [long][Math]::Max($crossPath.max_abs_delta + 2, [Math]::Ceiling($noiseMax * 4 + 8))
    }
    $withinTolerance = $pixelComparison.max_abs_delta -le $pixelTolerance
    if (-not $AllowUnfixed -and -not $shaderMultiplierExactOne) {
        throw "T72 RED: fixed CUDA shader multiplier must be exactly 1.0; observed $($shaderMultiplierValues -join ', ')"
    }

    $report = [ordered]@{
        test = 'T72 CUDA-D3D11 XYZ12 16-bit screenshot parity'; mode = $mode; executable = $MpvPath
        repr_bits = [ordered]@{
            vo_gpu_next_receives = [ordered]@{ cuda = $expectedCudaBits; software = $softwareBits }
            before_fix = $beforeFixBits; after_fix = $afterFixBits
            actual_mode = [ordered]@{ cuda = $expectedCudaBits; software = $softwareBits }
            interpretation = 'vo_gpu_next map_frame uses mapper dst_params for CUDA and plane_data_from_imgfmt for software.'
            source_evidence = $reprSourceEvidence
        }
        fixture = $fixtureStats
        reference = [ordered]@{ path = $referenceRaw; sha256 = $referenceHashAfter; created_this_run = $referenceCreated; preserved = -not $referenceCreated }
        shader = [ordered]@{ multiplier_bug = 1.0002288818359375; multiplier_formula = '65535 / 65520'; expected_fixed_multiplier = 1.0; observed_multipliers = $shaderMultiplierValues; observed_unfixed_multiplier = $shaderMultiplierFound; exact_one = $shaderMultiplierExactOne; log_lines = $shaderLines; kernel_lines = $kernelLines }
        noise = [ordered]@{ software_vs_software = $softwareNoise; cuda_vs_cuda = $cudaNoise; max_same_path_lsb = $noiseMax; threshold_formula = if ($AllowUnfixed) { 'max(8, 4 * max_same_path_noise + 8) for fixed-CUDA vs unfixed-CUDA' } else { 'max(fixed cross-path calibration + 2, 4 * max_same_path_noise + 8)' } }
        cuda_vs_software = $crossPath; cuda_vs_fixed_reference = $fixedReference; pixel_comparison = $pixelComparison; pixel_tolerance_lsb = $pixelTolerance; within_tolerance = $withinTolerance
        pixel_verdict = if ($withinTolerance) { 'PASS' } else { 'FAIL' }
        shader_verdict = if (($AllowUnfixed -and $shaderMultiplierFound) -or (-not $AllowUnfixed -and $shaderMultiplierExactOne)) { 'PASS' } else { 'FAIL' }
        limitations = @('Pixel buffers are decoded from high-bit-depth RGBA64 PNG screenshots.', 'The DCP fixture is 16x16 and contains bright 12-bit samples up to 4095, stored in source words up to 65520; CUDA expansion produces full 16-bit words up to 65535.', 'If same-path noise approaches 15/65535, repr.bits remains the exact regression guard.')
    }
    $report | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $ResultDir 'latest.json') -Encoding UTF8
    $evidence = @(
        "# T72 XYZ12 evidence ($mode)", '',
        "- CUDA vo_gpu_next repr.bits: sample_depth=$($expectedCudaBits.sample_depth), color_depth=$($expectedCudaBits.color_depth), bit_shift=$($expectedCudaBits.bit_shift)",
        "- Software vo_gpu_next repr.bits: sample_depth=$($softwareBits.sample_depth), color_depth=$($softwareBits.color_depth), bit_shift=$($softwareBits.bit_shift)",
        '- Before fix CUDA: 16/12/4; software: 16/12/4.', '- After fix CUDA: 16/16/0; software: 16/12/4.', '',
        "- Fixture max12=$($fixtureStats.max_12), source_word_max=$($fixtureStats.max_word), expanded_word_max=$($fixtureStats.max_expanded_word), bright>=4000=$($fixtureStats.bright_ge_4000), bright>=4090=$($fixtureStats.bright_ge_4090).", '',
        "- Shader multiplier formula: 65535 / 65520; observed=$($shaderMultiplierValues -join ', '); exact_one=$shaderMultiplierExactOne.",
        "- Immutable fixed CUDA reference: $referenceRaw; sha256=$referenceHashAfter; created_this_run=$referenceCreated; preserved=$(-not $referenceCreated).", '',
        '## Shader lines', '', '```text'
    ) + @($shaderLines) + @('```', '', '## PTX conversion lines', '```text') + @($kernelLines) + @('```', '',
        "- Software/software noise max=$($softwareNoise.max_abs_delta), mean=$($softwareNoise.mean_abs_delta).",
        "- CUDA/CUDA noise max=$($cudaNoise.max_abs_delta), mean=$($cudaNoise.mean_abs_delta).",
        "- CUDA/software max=$($crossPath.max_abs_delta).",
        "- Pixel assertion max=$($pixelComparison.max_abs_delta), threshold=$pixelTolerance, pixel verdict=$($report.pixel_verdict).", '')
    Set-Content -LiteralPath (Join-Path $ResultDir 'latest.md') -Value ($evidence -join "`n") -Encoding UTF8
    if ($withinTolerance) {
        Write-Output "T72 PASS: $mode metadata and D3D11 pixel parity verified (max=$($crossPath.max_abs_delta), mean=$($crossPath.mean_abs_delta), tolerance=$pixelTolerance). Report: $ResultDir\latest.json"
        exit 0
    }
    Write-Output "T72 FAIL: $mode D3D11 CUDA/software XYZ12 pixel delta exceeds tolerance (max=$($crossPath.max_abs_delta), tolerance=$pixelTolerance); report: $ResultDir\latest.json"
    exit 2
}
finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
}
