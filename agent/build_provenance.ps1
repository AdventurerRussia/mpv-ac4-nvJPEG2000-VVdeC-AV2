param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Record', 'Verify')]
    [string]$Mode,
    [string]$ProjectRoot = '',
    [string]$ExpectedFfmpegHead = '',
    [string]$ExpectedMpvHead = ''
)

$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$ffmpegRoot = Join-Path $ProjectRoot 'src\ffmpeg-upstream'
$mpvRoot = Join-Path $ProjectRoot 'src\mpv'
$manifest = Join-Path $ProjectRoot 'tests\results\build_provenance\latest.json'
$artifacts = @(
    'install/bin/ffmpeg.exe', 'install/bin/ffprobe.exe',
    'install/bin/avcodec-63.dll', 'install/bin/avdevice-63.dll',
    'install/bin/avfilter-12.dll', 'install/bin/avformat-63.dll',
    'install/bin/avutil-61.dll', 'install/bin/swresample-7.dll',
    'install/bin/swscale-10.dll', 'mpv-build-cuda-short/mpv.exe',
    'mpv-build-cuda-short/libmpv-2.dll'
)

function Get-CleanHead([string]$Path) {
    if (-not (Test-Path -LiteralPath (Join-Path $Path '.git'))) {
        throw "Source repository is missing: $Path"
    }
    $safe = "safe.directory=$Path"
    $hidden = @(& git -c $safe -C $Path ls-files -v)
    if ($LASTEXITCODE -ne 0) { throw "Cannot inspect source index flags: $Path" }
    if (@($hidden | Where-Object { $_ -cmatch '^([a-z]|S) ' }).Count) {
        throw "Source index hides changes through assume-unchanged or skip-worktree: $Path"
    }
    $status = @(& git -c $safe -C $Path status --porcelain=v1 --untracked-files=all)
    if ($LASTEXITCODE -ne 0) { throw "Cannot check source status: $Path" }
    if ($status.Count) { throw "Uncommitted source changes in $Path. Commit or resolve them before release." }
    $heads = @(& git -c $safe -C $Path rev-parse HEAD)
    $gitExit = $LASTEXITCODE
    $head = if ($heads.Count -eq 1) { ([string]$heads[0]).Trim() } else { '' }
    if ($gitExit -ne 0 -or $head -notmatch '^[0-9a-f]{40}$') {
        throw "Cannot resolve source commit: $Path (git exit $gitExit)"
    }
    return $head.Trim()
}

function Get-ArtifactHash([string]$Path) {
    $stream = [IO.File]::OpenRead($Path)
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '').ToLowerInvariant() }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

function Get-BinaryVersion([string]$Path, [string]$Arguments) {
    # mpv.exe is a Windows GUI executable. PowerShell 5 may return immediately
    # without collecting its redirected output; explicitly wait for the child.
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Path
    $start.Arguments = $Arguments
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $start
    try {
        if (-not $process.Start()) { throw "Could not start version check: $Path" }
        $stdoutTask = $process.StandardOutput.ReadToEndAsync()
        $stderrTask = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) {
            $process.Kill()
            throw "Version check timed out: $Path"
        }
        $stdout = $stdoutTask.GetAwaiter().GetResult()
        $stderr = $stderrTask.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0) { throw "Version check failed for $Path (exit $($process.ExitCode)): $stderr" }
        return @(($stdout -split "`r?`n") | Where-Object { $_ })
    } finally { $process.Dispose() }
}

$ffmpegHead = Get-CleanHead $ffmpegRoot
$mpvHead = Get-CleanHead $mpvRoot
if ($Mode -eq 'Record') {
    if ($ExpectedFfmpegHead -notmatch '^[0-9a-f]{40}$' -or
        $ExpectedMpvHead -notmatch '^[0-9a-f]{40}$' -or
        $ffmpegHead -ne $ExpectedFfmpegHead -or $mpvHead -ne $ExpectedMpvHead) {
        throw 'Source commits changed during the build or the initial clean-source snapshot is missing.'
    }
    $describeOutput = @(& git -c "safe.directory=$ffmpegRoot" -C $ffmpegRoot describe --tags --always)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot determine FFmpeg build version.' }
    $ffmpegDescribe = [string]$describeOutput[0]
    $ffmpegExe = Join-Path $ProjectRoot 'install\bin\ffmpeg.exe'
    $ffprobeExe = Join-Path $ProjectRoot 'install\bin\ffprobe.exe'
    $mpvExe = Join-Path $ProjectRoot 'mpv-build-cuda-short\mpv.exe'
    $oldPath = $env:PATH
    try {
        $env:PATH = (Join-Path $ProjectRoot 'install\bin') + ';' + (Join-Path $ProjectRoot 'msys64\ucrt64\bin') + ';' + $oldPath
        $ffmpegVersion = @(Get-BinaryVersion $ffmpegExe '-hide_banner -version')
        if ("$($ffmpegVersion[0])" -notmatch ('^ffmpeg version ' + [regex]::Escape($ffmpegDescribe) + '(\s|$)')) {
            throw "FFmpeg binary version does not identify current source $ffmpegDescribe. Rebuild before recording provenance."
        }
        $ffprobeVersion = @(Get-BinaryVersion $ffprobeExe '-hide_banner -version')
        if ("$($ffprobeVersion[0])" -notmatch ('^ffprobe version ' + [regex]::Escape($ffmpegDescribe) + '(\s|$)')) {
            throw "FFprobe binary version does not identify current source $ffmpegDescribe."
        }
        $mpvVersion = @(Get-BinaryVersion $mpvExe '--version')
        $mpvShort = $mpvHead.Substring(0, 9)
        if ("$($mpvVersion[0])" -notmatch ('^mpv\s+\S*g' + [regex]::Escape($mpvShort) + '(\s|$)')) {
            throw "mpv binary version does not identify current source $mpvShort (first line '$($mpvVersion[0])')."
        }
    } finally { $env:PATH = $oldPath }
    $hashes = [ordered]@{}
    foreach ($relative in $artifacts) {
        $path = Join-Path $ProjectRoot $relative
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing build artifact: $path" }
        $hashes[$relative] = Get-ArtifactHash $path
    }
    $data = [ordered]@{ schema = 1; ffmpeg_head = $ffmpegHead; mpv_head = $mpvHead; artifacts = $hashes }
    New-Item -ItemType Directory -Path (Split-Path -Parent $manifest) -Force | Out-Null
    $temporary = $manifest + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::WriteAllText($temporary, ($data | ConvertTo-Json -Depth 5), (New-Object Text.UTF8Encoding($false)))
        Move-Item -LiteralPath $temporary -Destination $manifest -Force
    } finally {
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force }
    }
    Write-Host "PASS: recorded build provenance for FFmpeg $ffmpegHead and mpv $mpvHead."
    exit 0
}

if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) {
    throw 'Build provenance is missing. Run agent/build_and_test.ps1 -Target All -BuildOnly with clean source repositories.'
}
$data = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
if ($data.schema -ne 1 -or $data.ffmpeg_head -ne $ffmpegHead -or $data.mpv_head -ne $mpvHead) {
    throw 'Build provenance does not match the current source commits; rebuild all release artifacts.'
}
foreach ($relative in $artifacts) {
    $path = Join-Path $ProjectRoot $relative
    $expected = $data.artifacts.$relative
    if (-not $expected -or -not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Build provenance is incomplete: $relative"
    }
    $actual = Get-ArtifactHash $path
    if ($actual -ne $expected) { throw "Build artifact differs from recorded provenance: $relative" }
}
Write-Host "PASS: build provenance matches clean FFmpeg $ffmpegHead and mpv $mpvHead."
