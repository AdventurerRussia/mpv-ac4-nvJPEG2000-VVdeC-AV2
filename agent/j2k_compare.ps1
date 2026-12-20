param(
    [Parameter(Mandatory = $true)] [string]$InputPath,
    [ValidateRange(1, 100000)] [int]$Frames = 24,
    [ValidateSet('Sysmem', 'Cuda')] [string[]]$Paths = @('Sysmem', 'Cuda'),
    [ValidateRange(0, 200)] [double]$PsnrMin = 50,
    [ValidateSet('auto', 'container', 'rgb')] [string]$Jp2YuvHint = 'auto',
    [string]$Report = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\tests\test_process.ps1')
. (Join-Path $PSScriptRoot 'env.ps1')
$root = Split-Path -Parent $PSScriptRoot
$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$ffprobe = Join-Path $root 'install\bin\ffprobe.exe'
$python = 'R:\msys64\ucrt64\bin\python.exe'
$j2kTools = Join-Path $PSScriptRoot 'j2k_tools.py'
$sourcePath = (Resolve-Path -LiteralPath $InputPath).Path
$timestamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ')
if (-not $Report) {
    $Report = Join-Path $root "tests\results\j2k_compare\$timestamp"
}
New-Item -ItemType Directory -Path $Report -Force | Out-Null
$work = Join-Path $Report 'work'
New-Item -ItemType Directory -Path $work -Force | Out-Null

foreach ($required in @($ffmpeg, $ffprobe, $python, $j2kTools)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "j2k_compare required tool is missing: $required"
    }
}
if (-not (Test-Path -LiteralPath $sourcePath -PathType Leaf)) {
    throw "j2k_compare input file is missing: $sourcePath"
}

function Invoke-LoggedProcess {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$Name,
        [int]$TimeoutSeconds = 120
    )
    $stdout = Join-Path $Report "$Name.stdout.log"
    $stderr = Join-Path $Report "$Name.stderr.log"
    $proc = Start-HiddenTestProcess -FilePath $FilePath -WorkingDirectory $Report `
        -Arguments $Arguments -Stdout $stdout -Stderr $stderr
    $exit = Wait-TestExit $proc $TimeoutSeconds
    $outText = if (Test-Path $stdout) { Get-Content -LiteralPath $stdout -Raw } else { '' }
    $errText = if (Test-Path $stderr) { Get-Content -LiteralPath $stderr -Raw } else { '' }
    [PSCustomObject]@{
        ExitCode = $exit
        Stdout = $outText
        Stderr = $errText
        Combined = $outText + "`n" + $errText
        StdoutPath = $stdout
        StderrPath = $stderr
    }
}

function Get-StreamMetadata {
    param([string]$Codec, [switch]$Cuda, [string]$Name)
    # ffprobe reports stream metadata without running hardware decoders. Use it
    # for color tags and dimensions, then prove the CUDA path with a real FFmpeg
    # decode because ffprobe has no -hwaccel option.
    $ffArgs = @('-hide_banner', '-v', 'error', '-c:v', $Codec)
    if ($Codec -eq 'jpeg2000_nvjpeg') { $ffArgs += @('-jp2_yuv_hint', $Jp2YuvHint) }
    $ffArgs += @('-i', $sourcePath, '-select_streams', 'v:0', '-show_entries',
        'stream=codec_name,width,height,pix_fmt,color_space,color_range,color_primaries,color_transfer,bits_per_raw_sample',
        '-of', 'json')
    $result = Invoke-LoggedProcess $ffprobe $ffArgs "$Name.ffprobe" 45
    if ($result.ExitCode -ne 0) {
        return [PSCustomObject]@{ ExitCode = $result.ExitCode; Stream = $null; Log = $result.Combined }
    }
    try {
        $json = $result.Stdout | ConvertFrom-Json
        $stream = @($json.streams)[0]
        $log = $result.Combined
        if ($Cuda) {
            Add-Member -InputObject $stream -NotePropertyName sw_pix_fmt -NotePropertyValue $stream.pix_fmt -Force
            $decodeArgs = @('-hide_banner', '-nostdin', '-nostats', '-loglevel', 'debug',
                '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda', '-c:v', $Codec,
                '-i', $sourcePath, '-map', '0:v:0', '-frames:v', '1', '-f', 'null', '-')
            if ($Codec -eq 'jpeg2000_nvjpeg') {
                $decodeArgs = @('-hide_banner', '-nostdin', '-nostats', '-loglevel', 'debug',
                    '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda', '-c:v', $Codec,
                    '-jp2_yuv_hint', $Jp2YuvHint, '-i', $sourcePath, '-map', '0:v:0',
                    '-frames:v', '1', '-f', 'null', '-')
            }
            $decode = Invoke-LoggedProcess $ffmpeg $decodeArgs "$Name.cuda_probe" 90
            $log += "`n" + $decode.Combined
            if ($decode.ExitCode -ne 0 -or $decode.Combined -notmatch 'pixfmt:cuda|Video:.*\bcuda\b') {
                return [PSCustomObject]@{ ExitCode = $decode.ExitCode; Stream = $null; Log = $log }
            }
            $stream.pix_fmt = 'cuda'
        }
        return [PSCustomObject]@{ ExitCode = 0; Stream = $stream; Log = $log }
    } catch {
        return [PSCustomObject]@{ ExitCode = 1; Stream = $null; Log = ($result.Combined + "`nInvalid ffprobe JSON: $_") }
    }
}

function Get-FrameHashes {
    param([string]$Codec, [string]$Name, [string]$SoftwareFormat, [switch]$Cuda)
    $outFile = Join-Path $work "$Name.framemd5"
    $ffArgs = @('-hide_banner', '-nostdin', '-nostats', '-loglevel', 'debug')
    if ($Cuda) { $ffArgs += @('-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda') }
    $ffArgs += @('-c:v', $Codec)
    if ($Codec -eq 'jpeg2000_nvjpeg') { $ffArgs += @('-jp2_yuv_hint', $Jp2YuvHint) }
    $ffArgs += @('-i', $sourcePath, '-map', '0:v:0', '-frames:v', "$Frames", '-an')
    if ($Cuda) { $ffArgs += @('-vf', "hwdownload,format=$SoftwareFormat") }
    $ffArgs += @('-f', 'framemd5', '-hash', 'md5', $outFile)
    $result = Invoke-LoggedProcess $ffmpeg $ffArgs "$Name.framemd5" 180
    $hashes = @()
    if (Test-Path -LiteralPath $outFile) {
        $hashes = @(Get-Content -LiteralPath $outFile | Where-Object { $_ -match '^\s*\d+,\s*\d+,' } |
            ForEach-Object { ($_ -split ',')[-1].Trim() })
    }
    $counter = [PSCustomObject]@{ DtoHCalls = 0L; DtoHBytes = 0L; PackCalls = 0L; PackBytes = 0L }
    $counterMatch = [regex]::Match($result.Combined,
        'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+)')
    if ($counterMatch.Success) {
        $counter = [PSCustomObject]@{
            DtoHCalls = [long]$counterMatch.Groups[1].Value
            DtoHBytes = [long]$counterMatch.Groups[2].Value
            PackCalls = [long]$counterMatch.Groups[3].Value
            PackBytes = [long]$counterMatch.Groups[4].Value
        }
    }
    $digest = if ($hashes.Count) {
        $bytes = [Text.Encoding]::ASCII.GetBytes(($hashes -join "`n"))
        $sha = [Security.Cryptography.SHA256]::Create()
        try {
            ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-', '').ToLowerInvariant()
        } finally { $sha.Dispose() }
    } else { $null }
    [PSCustomObject]@{
        Name = $Name
        Codec = $Codec
        Cuda = [bool]$Cuda
        ExitCode = $result.ExitCode
        Hashes = $hashes
        HashCount = $hashes.Count
        HashDigest = $digest
        Counters = $counter
        Log = $result.Combined
    }
}

function Get-LosslessStatus {
    $codestreamPath = Join-Path $work 'first_frame.j2k'
    $extract = Invoke-LoggedProcess $ffmpeg @('-y', '-hide_banner', '-v', 'error', '-i', $sourcePath,
        '-map', '0:v:0', '-frames:v', '1', '-c:v', 'copy', '-f', 'image2', $codestreamPath) 'lossless_probe.extract' 60
    if ($extract.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $codestreamPath)) { return $null }
    $json = & $python $j2kTools info $codestreamPath --json 2>&1
    if ($LASTEXITCODE -ne 0) { return $null }
    try {
        $parsed = ($json -join "`n") | ConvertFrom-Json
        return [bool](@($parsed.codestream.cod.wavelet_transform) -contains 1)
    } catch { return $null }
}

function Get-RawPixels {
    param([string]$Codec, [string]$Name, [string]$SoftwareFormat, [switch]$Cuda)
    $rawPath = Join-Path $work "$Name.rgb48le"
    $ffArgs = @('-y', '-hide_banner', '-nostdin', '-nostats', '-loglevel', 'error')
    if ($Cuda) { $ffArgs += @('-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda') }
    $ffArgs += @('-c:v', $Codec)
    if ($Codec -eq 'jpeg2000_nvjpeg') { $ffArgs += @('-jp2_yuv_hint', $Jp2YuvHint) }
    $ffArgs += @('-i', $sourcePath, '-map', '0:v:0', '-frames:v', "$Frames", '-an')
    $filters = @()
    if ($Cuda) { $filters += @('hwdownload', "format=$SoftwareFormat") }
    $filters += @('setparams=colorspace=unknown:range=unknown', 'format=rgb48le')
    $ffArgs += @('-vf', ($filters -join ','), '-pix_fmt', 'rgb48le', '-f', 'rawvideo', $rawPath)
    $result = Invoke-LoggedProcess $ffmpeg $ffArgs "$Name.raw" 180
    [PSCustomObject]@{ ExitCode = $result.ExitCode; Path = $rawPath; Log = $result.Combined }
}

function Compare-RawPixels {
    param([string]$ReferencePath, [string]$CandidatePath)
    if (-not (Test-Path -LiteralPath $ReferencePath) -or -not (Test-Path -LiteralPath $CandidatePath)) {
        return [PSCustomObject]@{ Valid = $false; MaxError = $null; Psnr = $null; Samples = 0 }
    }
    $reference = [IO.File]::ReadAllBytes($ReferencePath)
    $candidate = [IO.File]::ReadAllBytes($CandidatePath)
    if ($reference.Length -ne $candidate.Length -or ($reference.Length % 2) -ne 0) {
        return [PSCustomObject]@{ Valid = $false; MaxError = $null; Psnr = $null; Samples = 0 }
    }
    [long]$sumSquares = 0
    [int]$maxError = 0
    for ($i = 0; $i -lt $reference.Length; $i += 2) {
        $a = [int]$reference[$i] -bor ([int]$reference[$i + 1] -shl 8)
        $b = [int]$candidate[$i] -bor ([int]$candidate[$i + 1] -shl 8)
        $delta = [Math]::Abs($a - $b)
        if ($delta -gt $maxError) { $maxError = $delta }
        $sumSquares += [long]$delta * [long]$delta
    }
    $samples = [int]($reference.Length / 2)
    if ($sumSquares -eq 0) { $psnr = [double]::PositiveInfinity }
    else {
        $mse = [double]$sumSquares / [double]$samples
        $psnr = 20.0 * [Math]::Log10(65535.0 / [Math]::Sqrt($mse))
    }
    [PSCustomObject]@{ Valid = $true; MaxError = $maxError; Psnr = $psnr; Samples = $samples }
}

$isLossless = Get-LosslessStatus
$reportData = [ordered]@{
    input = $sourcePath
    frames_requested = $Frames
    paths_requested = @($Paths)
    psnr_min_db = $PsnrMin
    jp2_yuv_hint = $Jp2YuvHint
    lossless = $isLossless
    generated_utc = [DateTime]::UtcNow.ToString('o')
    results = @()
}
$failed = $false
$nativeMeta = Get-StreamMetadata 'jpeg2000' -Name 'native'
$nativeHash = Get-FrameHashes 'jpeg2000' 'native' $(if ($nativeMeta.Stream) { $nativeMeta.Stream.pix_fmt })
$nativeSoftwareFormat = if ($nativeMeta.Stream) { [string]$nativeMeta.Stream.pix_fmt } else { '' }
$nativeRaw = if ($nativeMeta.Stream -and $nativeMeta.Stream.pix_fmt -ne 'cuda') {
    Get-RawPixels 'jpeg2000' 'native' $nativeSoftwareFormat
} else { [PSCustomObject]@{ ExitCode = 1; Path = ''; Log = 'Native metadata probe failed.' } }
if ($nativeHash.ExitCode -ne 0 -or $nativeHash.HashCount -eq 0) { $failed = $true }

foreach ($route in $Paths) {
    $routeName = $route.ToLowerInvariant()
    if ($route -eq 'Cuda' -and -not (Test-Path -LiteralPath (Join-Path $env:SystemRoot 'System32\nvcuda.dll'))) {
        Write-Output "CUDA SKIP: NVIDIA CUDA driver is not available."
        $reportData.results += [PSCustomObject]@{ path = $route; status = 'SKIPPED'; reason = 'NVIDIA CUDA driver unavailable' }
        continue
    }
    $useCuda = $route -eq 'Cuda'
    $nvMeta = Get-StreamMetadata 'jpeg2000_nvjpeg' -Cuda:$useCuda -Name "nvjpeg_$routeName"
    $swFormat = if ($nvMeta.Stream -and $nvMeta.Stream.sw_pix_fmt) {
        [string]$nvMeta.Stream.sw_pix_fmt
    } elseif ($nativeMeta.Stream) { [string]$nativeMeta.Stream.pix_fmt } else { '' }
    if (-not $swFormat -or $swFormat -eq 'cuda') {
        $nvMeta.Stream = $null
    }
    $nvHash = if ($nvMeta.Stream) { Get-FrameHashes 'jpeg2000_nvjpeg' "nvjpeg_$routeName" $swFormat -Cuda:$useCuda } else {
        [PSCustomObject]@{ Name = "nvjpeg_$routeName"; Codec = 'jpeg2000_nvjpeg'; Cuda = $useCuda; ExitCode = 1; Hashes = @(); HashCount = 0; HashDigest = $null; Counters = $null; Log = $nvMeta.Log }
    }
    $hashEqual = $nativeHash.HashCount -eq $nvHash.HashCount -and $nativeHash.HashCount -gt 0 -and
        (($nativeHash.Hashes -join ',') -ceq ($nvHash.Hashes -join ','))
    $nvRaw = if ($nvMeta.ExitCode -eq 0 -and $nativeMeta.ExitCode -eq 0) {
        Get-RawPixels 'jpeg2000_nvjpeg' "nvjpeg_$routeName" $swFormat -Cuda:$useCuda
    } else { [PSCustomObject]@{ ExitCode = 1; Path = ''; Log = 'Metadata probe failed; raw decode not run.' } }
    $pixelDiff = if ($nativeRaw.ExitCode -eq 0 -and $nvRaw.ExitCode -eq 0) {
        Compare-RawPixels $nativeRaw.Path $nvRaw.Path
    } else { [PSCustomObject]@{ Valid = $false; MaxError = $null; Psnr = $null; Samples = 0 } }
    $pixFmtNative = if ($nativeMeta.Stream) { $nativeMeta.Stream.pix_fmt } else { 'unknown' }
    $pixFmtNv = if ($nvMeta.Stream) { $nvMeta.Stream.pix_fmt } else { 'unknown' }
    $comparisonPass = $false
    if ($pixelDiff.Valid -and $null -ne $pixelDiff.Psnr) {
        if ($isLossless -eq $true) {
            $comparisonPass = ($hashEqual -or $pixelDiff.MaxError -le 1)
        } elseif ($isLossless -eq $false) {
            $comparisonPass = $pixelDiff.Psnr -ge $PsnrMin
        }
    }
    $routePass = $nativeHash.ExitCode -eq 0 -and $nvHash.ExitCode -eq 0 -and $nvMeta.ExitCode -eq 0 -and $nativeRaw.ExitCode -eq 0 -and $nvRaw.ExitCode -eq 0 -and $comparisonPass
    if (-not $routePass) { $failed = $true }
    Write-Output ("{0}: native={1} nvjpeg={2}; hashes {3}; PSNR={4}; max error={5}; {6}" -f `
        $route, $pixFmtNative, $pixFmtNv, $(if ($hashEqual) { 'equal' } else { 'different' }),
        $pixelDiff.Psnr, $pixelDiff.MaxError, $(if ($routePass) { 'PASS' } else { 'FAIL' }))
    $reportData.results += [PSCustomObject]@{
        path = $route
        status = if ($routePass) { 'PASS' } else { 'FAIL' }
        native = [PSCustomObject]@{ exit = $nativeHash.ExitCode; metadata = $nativeMeta.Stream; frame_count = $nativeHash.HashCount; framemd5_sha256 = $nativeHash.HashDigest }
        nvjpeg = [PSCustomObject]@{ exit = $nvHash.ExitCode; metadata = $nvMeta.Stream; frame_count = $nvHash.HashCount; framemd5_sha256 = $nvHash.HashDigest; dtoh_calls = $nvHash.Counters.DtoHCalls; dtoh_bytes = $nvHash.Counters.DtoHBytes; pack_calls = $nvHash.Counters.PackCalls; pack_bytes = $nvHash.Counters.PackBytes }
        framemd5_equal = $hashEqual
        raw_exit = [PSCustomObject]@{ native = $nativeRaw.ExitCode; nvjpeg = $nvRaw.ExitCode }
        psnr_average_db = if ($pixelDiff.Psnr -is [double] -and [double]::IsInfinity($pixelDiff.Psnr)) { 'inf' } else { $pixelDiff.Psnr }
        max_error = $pixelDiff.MaxError
        compared_samples = $pixelDiff.Samples
        comparison_pass = $comparisonPass
    }
}

$jsonPath = Join-Path $Report 'report.json'
$mdPath = Join-Path $Report 'report.md'
[IO.File]::WriteAllText($jsonPath, (($reportData | ConvertTo-Json -Depth 10) + "`n"), [Text.UTF8Encoding]::new($false))
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add('# JPEG 2000 Decoder Comparison')
$lines.Add('')
$lines.Add("- Input: ``$sourcePath``")
$lines.Add("- Frames requested: $Frames")
$lines.Add("- Lossless stream: $isLossless")
$lines.Add("- PSNR threshold for lossy input: $PsnrMin dB")
$lines.Add("- nvJPEG2000 raw color hint: $Jp2YuvHint")
$lines.Add('')
$lines.Add('| Path | Status | Native pix_fmt | nvJPEG pix_fmt | framemd5 | PSNR avg | Max error | DtoH calls | CPU pack calls |')
$lines.Add('|---|---|---|---|---|---:|---:|---:|---:|')
foreach ($item in $reportData.results) {
    if ($item.status -eq 'SKIPPED') {
        $lines.Add('| {0} | SKIPPED | - | - | - | - | - | - | - |' -f $item.path)
        continue
    }
    $avg = if ($item.psnr_average_db -eq 'inf') { 'inf' } else { $item.psnr_average_db }
    $values = @($item.path, $item.status, $item.native.metadata.pix_fmt, $item.nvjpeg.metadata.pix_fmt,
        $item.framemd5_equal, $avg, $item.max_error, $item.nvjpeg.dtoh_calls, $item.nvjpeg.pack_calls)
    $lines.Add(('| {0} | {1} | {2} | {3} | {4} | {5} | {6} | {7} | {8} |' -f $values))
}
$lines.Add('')
$lines.Add("Raw decoder logs and per frame hashes are in ``$Report``.")
[IO.File]::WriteAllText($mdPath, (($lines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
Write-Output "j2k_compare reports: $mdPath"
Write-Output "j2k_compare JSON: $jsonPath"
if ($failed) { exit 1 } else { exit 0 }
