param(
    [ValidateSet('Ffmpeg', 'Player', 'Both')]
    [string]$Target = 'Both',
    [string]$Sample = 'R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv',
    [ValidateRange(1, 60)] [int]$EndSeconds = 2,
    [ValidateRange(1, 240)] [int]$Frames = 6,
    [switch]$NoBuild,
    [switch]$ForceRecompile,
    [switch]$PlayerGpu,
    [switch]$KeepLogs
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')
. (Join-Path $PSScriptRoot '..\tests\test_process.ps1')

$fastRebuild = Join-Path $PSScriptRoot 'fast_rebuild_nvjpeg.ps1'
$powershell = (Get-Command powershell.exe -ErrorAction Stop).Source
$samplePath = (Resolve-Path -LiteralPath $Sample -ErrorAction Stop).Path
$tempRoot = (Resolve-Path -LiteralPath 'R:\tmp').ProviderPath
$runRoot = Join-Path $tempRoot ('nvjpeg-iterate-' + [guid]::NewGuid().ToString('N'))
$ffmpeg = 'R:\install\bin\ffmpeg.exe'
$player = 'R:\MPV PLAYER AC-4\mpv.exe'
$results = [Collections.ArrayList]::new()
$completed = $false

function Add-Result {
    param(
        [string]$Name,
        [bool]$Passed,
        [double]$Seconds,
        [string]$Details
    )

    $status = if ($Passed) { 'PASS' } else { 'FAIL' }
    $color = if ($Passed) { 'Green' } else { 'Red' }
    [void]$script:results.Add([PSCustomObject]@{
        Name    = $Name
        Status  = $status
        Seconds = [math]::Round($Seconds, 2)
        Details = $Details
    })
    Write-Host ('[{0}] {1} ({2}s): {3}' -f $status, $Name, [math]::Round($Seconds, 2), $Details) -ForegroundColor $color
}

function Quote-ProcessArgument {
    param([string]$Value)
    if ($Value -match '[\s"]') {
        return '"' + $Value.Replace('"', '\"') + '"'
    }
    return $Value
}

function Invoke-FfmpegSmoke {
    $stdout = Join-Path $runRoot 'ffmpeg.stdout.log'
    $stderr = Join-Path $runRoot 'ffmpeg.stderr.log'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $arguments = @(
        '-hide_banner', '-nostdin', '-loglevel', 'verbose',
        '-c:v', 'jpeg2000_nvjpeg',
        '-i', (Quote-ProcessArgument $samplePath),
        '-frames:v', [string]$Frames,
        '-an', '-progress', 'pipe:1', '-f', 'null', '-'
    )
    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory 'R:\install\bin' `
        -Arguments $arguments -Stdout $stdout -Stderr $stderr
    $exitCode = Wait-TestExit $process 90
    $timer.Stop()
    $progress = if (Test-Path -LiteralPath $stdout) { Get-Content -LiteralPath $stdout -Raw } else { '' }
    $diagnostics = if (Test-Path -LiteralPath $stderr) { Get-Content -LiteralPath $stderr -Raw } else { '' }
    if ($exitCode -ne 0) {
        Add-Result 'FFmpeg decoder smoke' $false $timer.Elapsed.TotalSeconds "ffmpeg exit=$exitCode; see $stderr"
        throw "FFmpeg smoke failed with exit code $exitCode."
    }
    if ($progress -notmatch '(?m)^progress=end\s*$' -or
        $progress -notmatch ('(?m)^frame=' + [math]::Max(1, $Frames) + '\s*$')) {
        Add-Result 'FFmpeg decoder smoke' $false $timer.Elapsed.TotalSeconds "incomplete progress; see $stdout"
        throw 'FFmpeg smoke did not reach the requested frame count and progress=end.'
    }
    $decoderEvidence = if ($diagnostics -match 'jpeg2000_nvjpeg') { 'jpeg2000_nvjpeg selected' } else { 'decoder selected by explicit -c:v' }
    Add-Result 'FFmpeg decoder smoke' $true $timer.Elapsed.TotalSeconds "$decoderEvidence; $Frames frame(s)"
}

function Invoke-PlayerSmoke {
    $log = Join-Path $runRoot 'player.log'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $arguments = @(
        '--no-config', '--load-scripts=no',
        '--ao=null', '--audio=no', '--osc=no', '--input-terminal=no',
        '--keep-open=no', '--idle=no', '--vd=jpeg2000_nvjpeg',
        '--msg-level=all=v',
        ('--end=' + $EndSeconds),
        ('--log-file=' + (Quote-ProcessArgument $log)),
        (Quote-ProcessArgument $samplePath)
    )
    if ($PlayerGpu) {
        $arguments = @(
            '--vo=gpu-next', '--gpu-api=d3d11', '--gpu-context=d3d11',
            '--hwdec=nvdec,d3d11va', '--hwdec-codecs=all', '--window-minimized=yes'
        ) + $arguments
    } else {
        $arguments = @('--vo=null', '--hwdec=no') + $arguments
    }
    $process = Start-HiddenTestProcess -FilePath $player -WorkingDirectory 'R:\MPV PLAYER AC-4' `
        -Arguments $arguments
    $exitCode = Wait-TestExit $process 90
    $timer.Stop()
    $text = if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Raw } else { '' }
    if ($exitCode -ne 0) {
        Add-Result 'mpv player smoke' $false $timer.Elapsed.TotalSeconds "mpv exit=$exitCode; see $log"
        throw "mpv smoke failed with exit code $exitCode."
    }
    if ($text -notmatch 'Selected decoder: jpeg2000_nvjpeg' -or
        $text -notmatch 'finished playback, success' -or
        $text -match 'Error while decoding|Error decoding') {
        Add-Result 'mpv player smoke' $false $timer.Elapsed.TotalSeconds "decoder/completion evidence missing; see $log"
        throw 'mpv smoke did not prove decoder selection and successful completion.'
    }
    $mode = if ($PlayerGpu) { 'D3D11/GPU output' } else { 'null output' }
    Add-Result 'mpv player smoke' $true $timer.Elapsed.TotalSeconds "$mode; jpeg2000_nvjpeg selected and playback completed"
}

try {
    Write-Host '=== nvJPEG2000 iterate smoke ===' -ForegroundColor Cyan
    Write-Host ("Target: {0}; sample: {1}; frames: {2}; end: {3}s" -f $Target, $samplePath, $Frames, $EndSeconds)
    if (-not (Test-Path -LiteralPath $samplePath -PathType Leaf)) {
        throw "Sample is missing: $samplePath"
    }
    if ($Target -in @('Ffmpeg', 'Both') -and -not (Test-Path -LiteralPath $ffmpeg -PathType Leaf)) {
        throw "FFmpeg executable is missing: $ffmpeg"
    }
    if ($Target -in @('Player', 'Both') -and -not (Test-Path -LiteralPath $player -PathType Leaf)) {
        throw "Portable mpv executable is missing: $player"
    }

    New-Item -ItemType Directory -Path $runRoot -Force | Out-Null
    $env:PATH = "R:\MPV PLAYER AC-4;R:\install\bin;R:\msys64\ucrt64\bin;$env:PATH"

    if (-not $NoBuild) {
        $deployTarget = if ($Target -eq 'Ffmpeg') { 'Install' } elseif ($Target -eq 'Player') { 'Player' } else { 'Both' }
        $buildArguments = @('-DeployTarget', $deployTarget)
        if ($ForceRecompile) { $buildArguments += '-ForceRecompile' }
        & $powershell -NoProfile -ExecutionPolicy Bypass -File $fastRebuild @buildArguments
        if ($LASTEXITCODE -ne 0) {
            throw "Fast decoder rebuild failed with exit code $LASTEXITCODE."
        }
    } else {
        Write-Warning 'Build step was explicitly skipped; testing currently deployed binaries.'
    }

    if ($Target -in @('Ffmpeg', 'Both')) { Invoke-FfmpegSmoke }
    if ($Target -in @('Player', 'Both')) { Invoke-PlayerSmoke }
    $completed = $true
    Write-Host ("Smoke completed: {0}" -f (($results | ForEach-Object { "$($_.Name)=$($_.Status)" }) -join ', ')) -ForegroundColor Green
}
finally {
    if ($completed -and -not $KeepLogs -and (Test-Path -LiteralPath $runRoot)) {
        Remove-Item -LiteralPath $runRoot -Recurse -Force -ErrorAction SilentlyContinue
    } elseif (Test-Path -LiteralPath $runRoot) {
        Write-Host ("Logs preserved: {0}" -f $runRoot) -ForegroundColor Yellow
    }
}
