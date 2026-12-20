param(
    [switch]$VerifyRedGreen
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$python = 'R:\msys64\ucrt64\bin\python.exe'
$checker = Join-Path $projectRoot 'agent\test_t59_abi_vs_sdk.py'
$sdk = 'C:\Program Files\NVIDIA nvJPEG2K\v0.12\include\nvjpeg2k.h'
$loader = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h'
if (-not (Test-Path -LiteralPath $python -PathType Leaf)) {
    throw "T59 Python runtime not found: $python"
}

function Invoke-T59Comparison {
    param([string]$LoaderPath)
    $output = @(& $python $checker --sdk $sdk --loader $LoaderPath 2>&1)
    $code = $LASTEXITCODE
    [pscustomobject]@{
        ExitCode = $code
        Text = ($output | ForEach-Object { $_.ToString() }) -join "`n"
    }
}

$baseline = Invoke-T59Comparison -LoaderPath $loader
$baseline.Text | Write-Output
if ($baseline.ExitCode -eq 2) {
    Write-Output 'T59 SKIP: SDK header unavailable.'
    $global:LASTEXITCODE = 0
    return
}
if ($baseline.ExitCode -ne 0) {
    throw "T59 ABI/SDK comparison failed with exit code $($baseline.ExitCode)."
}

if ($VerifyRedGreen) {
    if (-not (Test-Path -LiteralPath $loader -PathType Leaf)) {
        throw "T59 loader header not found: $loader"
    }
    $resultRoot = Join-Path $projectRoot 'tests\results\abi_vs_sdk'
    $stamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ')
    $reportDirectory = Join-Path $resultRoot "red_green-$stamp"
    New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null

    $loaderText = [IO.File]::ReadAllText($loader)
    $ffmpegRoot = 'R:\src\ffmpeg-upstream'
    $git = (Get-Command 'git.exe' -ErrorAction Stop).Source
    $revisionOutput = @(& $git -C $ffmpegRoot rev-parse HEAD 2>&1)
    $revisionExit = $LASTEXITCODE
    if ($revisionExit -ne 0) { throw "T59 Red-Green could not read the FFmpeg baseline revision (exit $revisionExit)." }
    $preFixRevision = ($revisionOutput | ForEach-Object { $_.ToString() } | Select-Object -First 1).Trim()
    $preFixOutput = @(& $git -C $ffmpegRoot show 'HEAD:libavcodec/nvjpeg2k_loader.h' 2>&1)
    $preFixExit = $LASTEXITCODE
    if ($preFixExit -ne 0) { throw "T59 Red-Green could not read the baseline loader (exit $preFixExit)." }
    $preFixText = (($preFixOutput | ForEach-Object { $_.ToString() }) -join "`n") + "`n"
    if ($preFixText -match '(?m)^[ \t]*NVJPEG2K_STATUS_TILE_TOO_LARGE[ \t]*=') {
        throw "T59 Red-Green baseline $preFixRevision already contains TILE_TOO_LARGE; refusing to label it pre-fix."
    }
    $mutatedText = [regex]::Replace($loaderText,
        '(?m)^[ \t]*NVJPEG2K_STATUS_SUCCESS[ \t]*=[ \t]*0,[ \t]*\r?\n', '', 1)
    if ($mutatedText -ceq $loaderText) {
        throw 'T59 Red-Green setup could not remove the selected enum from the mutation copy.'
    }

    $preFixLoader = Join-Path $reportDirectory 'loader_pre_fix.h'
    $mutatedLoader = Join-Path $reportDirectory 'loader_enum_removed.h'
    $utf8NoBom = [Text.UTF8Encoding]::new($false)
    [IO.File]::WriteAllText($preFixLoader, $preFixText, $utf8NoBom)
    [IO.File]::WriteAllText($mutatedLoader, $mutatedText, $utf8NoBom)

    $preFix = Invoke-T59Comparison -LoaderPath $preFixLoader
    $preFix.Text | Set-Content -LiteralPath (Join-Path $reportDirectory 'pre_fix_missing_tile_too_large.log') -Encoding utf8
    $green = Invoke-T59Comparison -LoaderPath $loader
    $green.Text | Set-Content -LiteralPath (Join-Path $reportDirectory 'green_sdk_match.log') -Encoding utf8
    $enumMutation = Invoke-T59Comparison -LoaderPath $mutatedLoader
    $enumMutation.Text | Set-Content -LiteralPath (Join-Path $reportDirectory 'removed_enum_mutation.log') -Encoding utf8

    $preFixCaught = $preFix.ExitCode -eq 1 -and $preFix.Text.Contains('missing NVJPEG2K_STATUS_TILE_TOO_LARGE=10')
    $greenPassed = $green.ExitCode -eq 0 -and $green.Text.Contains('T59 PASS:')
    $mutationCaught = $enumMutation.ExitCode -eq 1 -and $enumMutation.Text.Contains('missing NVJPEG2K_STATUS_SUCCESS=0')
    $report = [pscustomobject]@{
        schema = 1
        test = 'T59 Red-Green'
        generated_utc = [DateTime]::UtcNow.ToString('o')
        sdk_header = $sdk
        active_loader = $loader
        active_loader_sha256 = (Get-FileHash -LiteralPath $loader -Algorithm SHA256).Hash.ToLowerInvariant()
        pre_fix_revision = $preFixRevision
        pre_fix_missing_tile_too_large = [pscustomobject]@{
            exit_code = $preFix.ExitCode; expected_failure = $preFixCaught
            loader_sha256 = (Get-FileHash -LiteralPath $preFixLoader -Algorithm SHA256).Hash.ToLowerInvariant()
            log = (Join-Path $reportDirectory 'pre_fix_missing_tile_too_large.log')
        }
        current_loader = [pscustomobject]@{
            exit_code = $green.ExitCode; expected_pass = $greenPassed
            log = (Join-Path $reportDirectory 'green_sdk_match.log')
        }
        removed_enum_mutation = [pscustomobject]@{
            enum = 'NVJPEG2K_STATUS_SUCCESS=0'; exit_code = $enumMutation.ExitCode
            expected_failure = $mutationCaught
            loader_sha256 = (Get-FileHash -LiteralPath $mutatedLoader -Algorithm SHA256).Hash.ToLowerInvariant()
            log = (Join-Path $reportDirectory 'removed_enum_mutation.log')
        }
        result = if ($preFixCaught -and $greenPassed -and $mutationCaught) { 'PASS' } else { 'FAIL' }
    }
    $jsonPath = Join-Path $reportDirectory 'report.json'
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $jsonPath -Encoding utf8
    Write-Output "T59 Red-Green: baseline HEAD $preFixRevision missing TILE_TOO_LARGE caught=$preFixCaught; current loader passed=$greenPassed; removed enum caught=$mutationCaught"
    Write-Output "T59 Red-Green report: $jsonPath"
    if ($report.result -ne 'PASS') {
        $global:LASTEXITCODE = 1
        throw 'T59 Red-Green verification failed; see report.json and logs.'
    }
}
$global:LASTEXITCODE = 0
