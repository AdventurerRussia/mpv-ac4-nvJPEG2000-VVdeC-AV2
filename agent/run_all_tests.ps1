param(
    [switch]$ForceRecompile,
    [switch]$IncludeLifecycle,
    [switch]$IncludeSoak,
    [switch]$IncludeBenchmark,
    [switch]$IncludePerformanceComparison,
    [switch]$IncludeVramSoak,
    [string]$Only = '',
    [ValidateRange(1, 1500000)] [int]$Fuzz = 200000,
    [string]$PerformanceInputPath = '',
    [string]$PerformanceBaselineVersion = '2.8.0',
    [string]$PerformanceCandidateVersion = '2.9.0',
    [ValidateRange(15, 3600)] [int]$SoakSeconds = 120,
    [ValidateRange(30, 3600)] [int]$VramSoakSeconds = 300,
    [switch]$CleanTestCache
)

$ErrorActionPreference = "Stop"
$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (Test-Path -LiteralPath $envScript) {
    . $envScript
}
if (-not (Test-Path -LiteralPath 'R:\tests')) {
    throw 'Test environment is not mounted: R:\tests is unavailable. The runner did not execute any tests.'
}
$runtimeBin = 'R:\install\bin'
if (-not (Test-Path -LiteralPath $runtimeBin)) {
    throw 'Test environment is incomplete: R:\install\bin is unavailable. The runner did not execute any tests.'
}
$runtimeDlls = @(Get-ChildItem -LiteralPath $runtimeBin -Filter '*.dll' -File)
if ($runtimeDlls.Count -eq 0) {
    throw 'Test environment is incomplete: R:\install\bin contains no DLLs. The runner did not execute any tests.'
}
. (Join-Path $PSScriptRoot '..\tests\test_process.ps1')
$env:PATH = "R:\install\bin;R:\msys64\ucrt64\bin;$env:PATH"

function Normalize-TestId {
    param([string]$Name)

    $value = $Name.Trim().ToUpperInvariant()
    if ($value -eq 'ALL') { return 'ALL' }
    if ($value -match '^(?:TEST_)?T?(\d{1,2})(?:[_-].*)?$') {
        return ('T{0:D2}' -f [int]$Matches[1])
    }
    return $null
}

$requestedIds = @()
if ($Only) {
    $selectors = @($Only -split '[,;\s]+' | Where-Object { $_ })
    foreach ($token in $selectors) {
        $normalized = Normalize-TestId $token
        if (-not $normalized) {
            throw "Invalid test selector '$token'. Use IDs such as T24,T45,T48 or full test names."
        }
        if ($normalized -eq 'ALL') {
            if ($selectors.Count -ne 1) {
                throw 'The ALL selector cannot be combined with individual test selectors.'
            }
            $requestedIds = @()
            break
        }
        if ($requestedIds -notcontains $normalized) {
            $requestedIds += $normalized
        }
    }
}
$targeted = $requestedIds.Count -gt 0

$allTestFiles = @(Get-ChildItem "R:\tests\test_t*.c" -File |
    Where-Object { $_.BaseName -notin @('test_t71_cuda_d3d11_defects', 'test_t86_cuda_d3d11_audit_330') } |
    Sort-Object Name)
$seen = @{}
foreach ($src in $allTestFiles) {
    if ($src.BaseName -notmatch '^test_t(\d{2})_\w+$') { throw "Invalid test source name: $($src.Name)" }
    $id = [int]$Matches[1]
    if ($seen.ContainsKey($id)) { throw "Duplicate C test T$id" }
    $seen[$id] = $src
}
$requiredIds = @(1..8) + @(12, 13) + @(16..24) + @(28, 34, 36, 37, 40, 44, 45, 49, 50, 51, 52, 53, 56)
$missing = @($requiredIds | Where-Object { -not $seen.ContainsKey($_) })
if (-not $targeted -and $missing.Count) { throw "Required C tests are missing: $($missing -join ', ')" }

$testFiles = if ($targeted) {
    @($allTestFiles | Where-Object {
        $id = [int]$_.BaseName.Substring(6, 2)
        $requestedIds -contains ('T{0:D2}' -f $id)
    })
} else {
    $allTestFiles
}

$integrationMap = @{
    'T14' = 'test_t14_zero_copy'
    'T15' = 'test_t15_differential'
    'T25' = 'test_t25_cuda_d3d11_interop'
    'T26' = 'test_t26_d3d11va_fallback'
    'T27' = 'test_t27_mpvs_patch_chain'
    'T29' = 'test_t29_nonwindows_options'
    'T30' = 'test_t30_codec_matrix'
    'T31' = 'test_t31_cuda_d3d11_audit'
    'T32' = 'test_t32_cuda_d3d11_lifecycle'
    'T33' = 'test_t33_cuda_d3d11_pixel_parity'
    'T46' = 'test_t46_vram_soak'
    'T47' = 'test_t47_gbrp_zero_copy'
    'T54' = 'test_t54_nvjpeg2k_frame_threads'
    'T57' = 'test_t57_frame_concurrency'
    'T58' = 'test_t58_performance_ab'
    'T59' = 'test_t59_abi_vs_sdk'
    'T60' = 'test_t60_parser_fuzz'
    'T61' = 'test_t61_fault_injection'
    'T62' = 'test_t62_rgb_bt709_auto'
    'T67' = 'test_t67_ffmpeg_patch_chain'
    'T68' = 'test_t68_release_guards'
    'T71' = 'test_t71_cuda_d3d11_defects'
    'T72' = 'test_t72_cuda_d3d11_xyz12'
    'T73' = 'test_t73_av2_patch_separation'
    'T74' = 'test_t74_patch_separation'
    'T78' = 'test_t78_sysmem_pinned_planes'
    'T79' = 'test_t79_sysmem_pinned_perf'
    'T81' = 'test_t81_avx512_decoder_perf'
    'T82' = 'test_t82_decoder_close_error'
    'T86' = 'test_t86_cuda_d3d11_audit_330'
    'T77' = 'test_t77_threaded_sysmem_sync'
    'T88' = 'test_t88_hwdec_profile'
    'T89' = 'test_t89_hwdec_profile_runtime'
    'T90' = 'test_t90_dav1d_av1_benchmark'
}
$integrationIdsByName = @{}
foreach ($entry in $integrationMap.GetEnumerator()) {
    $integrationIdsByName[$entry.Value] = $entry.Key
}
$extendedIds = @('T35', 'T38', 'T39', 'T41', 'T42', 'T43', 'T64', 'T65', 'T66')
$knownIds = @(
    @($seen.Keys | ForEach-Object { 'T{0:D2}' -f [int]$_ }) +
    @($integrationMap.Keys) + $extendedIds + @('T48')
)
if ($targeted) {
    $unknown = @($requestedIds | Where-Object { $knownIds -notcontains $_ })
    if ($unknown.Count) { throw "Unknown test selector(s): $($unknown -join ', ')" }
    if ($testFiles.Count -eq 0 -and @($requestedIds | Where-Object {
        $integrationMap.ContainsKey($_) -or $extendedIds -contains $_ -or $_ -eq 'T48'
    }).Count -eq 0) {
        throw "None of the selected C tests exist: $($requestedIds -join ', ')"
    }
    Write-Host ("Targeted selection: {0}" -f ($requestedIds -join ', ')) -ForegroundColor Yellow
}

$totalPassed = 0
$totalFailed = 0
$totalSkipped = 0
$apiTests = @(34, 36, 37, 40, 44, 45, 49, 50, 51, 52, 53, 55, 56, 63)
$codecTests = @(12, 19, 24)
$skipAllowed = @(13, 34, 36, 44, 51, 52, 53, 56, 63)
$stageRoot = (Resolve-Path -LiteralPath $env:TEMP).ProviderPath
$stage = Join-Path $stageRoot ("nvjpeg2k-test-" + [guid]::NewGuid().ToString('N'))
$binCache = Join-Path $stageRoot 'test-bin-cache'
if ($CleanTestCache -and (Test-Path -LiteralPath $binCache -PathType Container)) {
    Remove-Item -LiteralPath $binCache -Recurse -Force
}
if (-not (Test-Path -LiteralPath $binCache -PathType Container)) {
    New-Item -ItemType Directory -Path $binCache | Out-Null
}
$msys = 'R:\agent\msys.ps1'
$suiteTimer = [Diagnostics.Stopwatch]::StartNew()
$cPhaseTimer = [Diagnostics.Stopwatch]::StartNew()

Write-Host '=== NVJPEG2000 & FFmpeg test runner ===' -ForegroundColor Cyan
try {
    New-Item -ItemType Directory -Path $stage | Out-Null
    Copy-Item -LiteralPath $runtimeDlls.FullName -Destination $stage
    $icc = Join-Path $env:WINDIR 'System32\spool\drivers\color\sRGB Color Space Profile.icm'
    Copy-Item -LiteralPath $icc -Destination (Join-Path $stage 'test_t45_srgb.icm')

    foreach ($src in $testFiles) {
        $baseName = $src.BaseName
        $id = [int]$baseName.Substring(6, 2)
        $exeName = Join-Path $binCache "$baseName.exe"
        $testExe = Join-Path $stage "$baseName.exe"
        $stdout = Join-Path $stage "$baseName.out"
        $stderr = Join-Path $stage "$baseName.err"
        $timer = [Diagnostics.Stopwatch]::StartNew()
        try {
            $dependencies = @($src.FullName)
            if ($id -in $apiTests) { $dependencies += 'R:\tests\jpeg2000_api_helpers.h' }
            if ($id -in @(5, 6, 7, 12, 16, 17, 22, 49, 51, 52, 53, 69)) {
                $dependencies += 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h'
            }
            if ($id -eq 23) { $dependencies += 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_pack.h' }
            $newestInput = (Get-Item -LiteralPath $dependencies | Measure-Object -Property LastWriteTimeUtc -Maximum).Maximum
            if ($ForceRecompile -or -not (Test-Path -LiteralPath $exeName -PathType Leaf) -or
                $newestInput -gt (Get-Item -LiteralPath $exeName).LastWriteTimeUtc) {
                Write-Host "Compiling $baseName..."
                $buildPath = "/r/tmp/$([IO.Path]::GetFileName($stage))/$baseName.exe"
                $flags = '-I/r/src/ffmpeg-upstream'
                $libraries = ''
                if ($id -in $apiTests) {
                    $flags = '-I/r/install/include'
                if ($id -in @(49, 51, 52, 53)) { $flags += ' -I/r/src/ffmpeg-upstream/libavcodec' }
                    $libraries = '-L/r/install/lib -lavformat -lavcodec -lavutil'
                } elseif ($id -in $codecTests) {
                    $flags += ' -I/r/install/include'
                    $libraries = '-L/r/install/lib -lavcodec -lavutil'
                } elseif ($id -in @(23, 80)) {
                    $libraries = '-L/r/install/lib -lavutil'
                } elseif ($id -eq 69) {
                    $flags += ' -I/r/install/include'
                    $libraries = '-L/r/install/lib -lavutil'
                } elseif ($id -eq 70) {
                    $flags += ' -I/r/src/ffmpeg-upstream/libavcodec'
                }
                $compileCmd = "gcc -O2 -UNDEBUG $flags /r/tests/$($src.Name) $libraries -o $buildPath"
                $compileArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $msys, ('"' + $compileCmd + '"'))
                $compiler = Start-HiddenTestProcess -FilePath (Get-Command powershell.exe).Source -WorkingDirectory 'R:\' -Arguments $compileArgs -Stdout $stdout -Stderr $stderr
                $compileExit = Wait-TestExit $compiler 90
                if ($compileExit -ne 0 -or -not (Test-Path -LiteralPath $testExe -PathType Leaf)) {
                    throw "Compilation failed with exit code $compileExit."
                }
                Copy-Item -LiteralPath $testExe -Destination $exeName -Force
            } else {
                Copy-Item -LiteralPath $exeName -Destination $testExe
            }
            $process = Start-HiddenTestProcess -FilePath $testExe -WorkingDirectory $stage -Stdout $stdout -Stderr $stderr
            $exitCode = Wait-TestExit $process 60
            $elapsed = [math]::Round($timer.Elapsed.TotalSeconds, 2)
            if ($exitCode -eq 77 -and $id -in $skipAllowed) {
                Write-Host "  [SKIP] $baseName (CUDA unavailable, exit=77)" -ForegroundColor Yellow
                $totalSkipped++
            } elseif ($exitCode -eq 0) {
                Write-Host "  [PASS] $baseName ($($elapsed)s, exit=0, staged FFmpeg DLLs)" -ForegroundColor Green
                $totalPassed++
            } else {
                throw "Test exited with code $exitCode (staged FFmpeg DLLs)."
            }
        } catch {
            Write-Host "  [FAIL] $($baseName): $($_.Exception.Message)" -ForegroundColor Red
            foreach ($log in @($stdout, $stderr)) {
                if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 8 | Write-Host }
            }
            $totalFailed++
        }
    }
} finally {
    if (Test-Path -LiteralPath $stage -PathType Container) {
        $resolved = (Resolve-Path -LiteralPath $stage).ProviderPath
        if ([IO.Path]::GetDirectoryName($resolved) -eq $stageRoot) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}

$cPhaseTimer.Stop()
$cPhaseSeconds = [math]::Round($cPhaseTimer.Elapsed.TotalSeconds, 2)
Write-Host "==========================================================" -ForegroundColor Cyan
if ($testFiles.Count -gt 0) {
    Write-Host "Summary: $totalPassed PASSED, $totalFailed FAILED, $totalSkipped SKIPPED out of $($testFiles.Count) C/API tests (${cPhaseSeconds}s)." -ForegroundColor $(if ($totalFailed -eq 0) { "Green" } else { "Red" })
} else {
    Write-Host 'C/API test phase: no C/API tests selected; continuing with the selected integration and extended tests.' -ForegroundColor DarkCyan
}
Write-Host "==========================================================" -ForegroundColor Cyan

# Execute each integration script in the current mounted environment and record
# its own exit status. Missing scripts and terminating errors are failures.
# When running the full suite, independent CPU-only suites run concurrently in
# a background lane while the foreground runs GPU/player and remaining suites.
$cpuParallelTests = @(
    'test_t67_ffmpeg_patch_chain', 'test_t68_release_guards',
    'test_t60_parser_fuzz', 'test_t27_mpvs_patch_chain',
    'test_t59_abi_vs_sdk', 'test_t29_nonwindows_options', 'test_t73_av2_patch_separation',
    'test_t74_patch_separation',
    'test_t88_hwdec_profile',
    'test_t31_cuda_d3d11_audit',
    'test_t86_cuda_d3d11_audit_330'
)
$integrationTests = @(
    'test_t14_zero_copy', 'test_t15_differential',
    'test_t47_gbrp_zero_copy',
    'test_t59_abi_vs_sdk', 'test_t62_rgb_bt709_auto', 'test_t67_ffmpeg_patch_chain', 'test_t68_release_guards',
    'test_t60_parser_fuzz',
    'test_t25_cuda_d3d11_interop', 'test_t26_d3d11va_fallback',
    'test_t89_hwdec_profile_runtime',
    'test_t27_mpvs_patch_chain', 'test_t29_nonwindows_options',
    'test_t31_cuda_d3d11_audit', 'test_t33_cuda_d3d11_pixel_parity',
    'test_t30_codec_matrix', 'test_t71_cuda_d3d11_defects', 'test_t72_cuda_d3d11_xyz12',
    'test_t73_av2_patch_separation', 'test_t74_patch_separation',
    'test_t88_hwdec_profile',
    'test_t78_sysmem_pinned_planes',
    'test_t77_threaded_sysmem_sync',
    'test_t86_cuda_d3d11_audit_330'
)
$bgRuns = @()
if ($targeted) {
    $integrationTests = @($integrationTests | Where-Object {
        $integrationIdsByName.ContainsKey($_) -and $requestedIds -contains $integrationIdsByName[$_]
    })
    if ($requestedIds -contains 'T32') { $integrationTests += $integrationMap['T32'] }
    if ($requestedIds -contains 'T46') { $integrationTests += $integrationMap['T46'] }
    if ($requestedIds -contains 'T54') { $integrationTests += $integrationMap['T54'] }
    if ($requestedIds -contains 'T57') { $integrationTests += $integrationMap['T57'] }
    if ($requestedIds -contains 'T58') { $integrationTests += $integrationMap['T58'] }
    if ($requestedIds -contains 'T61') { $integrationTests += $integrationMap['T61'] }
    if ($requestedIds -contains 'T79') { $integrationTests += $integrationMap['T79'] }
    if ($requestedIds -contains 'T81') { $integrationTests += $integrationMap['T81'] }
    if ($requestedIds -contains 'T82') { $integrationTests += $integrationMap['T82'] }
    if ($requestedIds -contains 'T90') { $integrationTests += $integrationMap['T90'] }
} else {
    $psExe = (Get-Command powershell.exe).Source
    foreach ($bgName in $cpuParallelTests) {
        $bgPath = Join-Path $PSScriptRoot "..\tests\$bgName.ps1"
        if (-not (Test-Path -LiteralPath $bgPath)) { continue }
        $bgOut = Join-Path $stageRoot ("runall-$bgName-" + [guid]::NewGuid().ToString('N') + '.out')
        $bgErr = Join-Path $stageRoot ("runall-$bgName-" + [guid]::NewGuid().ToString('N') + '.err')
        $bgArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $bgPath + '"'))
        if ($bgName -eq 'test_t60_parser_fuzz') { $bgArgs += @('-Fuzz', "$Fuzz") }
        $bgProc = Start-HiddenTestProcess -FilePath $psExe -WorkingDirectory 'R:\' -Arguments $bgArgs -Stdout $bgOut -Stderr $bgErr
        $bgRuns += [pscustomobject]@{ Name = $bgName; Process = $bgProc; Out = $bgOut; Err = $bgErr }
    }
    $integrationTests = @($integrationTests | Where-Object { $cpuParallelTests -notcontains $_ })
    if ($IncludeLifecycle) { $integrationTests += 'test_t32_cuda_d3d11_lifecycle' }
    if ($IncludeVramSoak) { $integrationTests += 'test_t46_vram_soak' }
    if ($IncludePerformanceComparison) { $integrationTests += $integrationMap['T58'] }
}
foreach ($testName in $integrationTests) {
    $testPath = Join-Path $PSScriptRoot "..\tests\$testName.ps1"
    $exitCode = 1
    $output = @()
    try {
        if (-not (Test-Path -LiteralPath $testPath)) { throw "Missing test: $testPath" }
        $global:LASTEXITCODE = 0
        if ($testName -eq 'test_t46_vram_soak') {
            $output = @(& $testPath -Seconds $VramSoakSeconds)
        } elseif ($testName -eq 'test_t58_performance_ab') {
            $performanceArguments = @{
                BaselineVersion = $PerformanceBaselineVersion
                CandidateVersion = $PerformanceCandidateVersion
            }
            if ($PerformanceInputPath) {
                $performanceArguments.InputPath = $PerformanceInputPath
            }
            $output = @(& $testPath @performanceArguments)
        } elseif ($testName -eq 'test_t60_parser_fuzz') {
            $fuzzArguments = @{ Fuzz = $Fuzz }
            $output = @(& $testPath @fuzzArguments)
        } elseif ($testName -eq 'test_t62_rgb_bt709_auto') {
            $output = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $testPath)
        } elseif ($testName -eq 'test_t90_dav1d_av1_benchmark') {
            $output = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $testPath)
        } else {
            $output = @(& $testPath)
        }
        $exitCode = $LASTEXITCODE
    } catch {
        Write-Host "  $($_.Exception.Message)" -ForegroundColor Red
    }
    $output | ForEach-Object { Write-Host $_ }
    if ($exitCode -eq 0 -and ($output -match '^T\d+ SKIP:')) {
        Write-Host "  [SKIP] $testName" -ForegroundColor Yellow
        $totalSkipped++
    } elseif ($exitCode -eq 0) {
        Write-Host "  [PASS] $testName" -ForegroundColor Green
        $totalPassed++
    } else {
        Write-Host "  [FAIL] $testName (exit=$exitCode)" -ForegroundColor Red
        $totalFailed++
    }
}
    $extendedTests = @('35', '39', '41', '42')
    if ($targeted) {
        $extendedTests = @($extendedTests | Where-Object { $requestedIds -contains ('T{0}' -f $_) })
        if ($requestedIds -contains 'T38') { $extendedTests += '38' }
        if ($requestedIds -contains 'T43') { $extendedTests += '43' }
    } else {
        if ($IncludeSoak) { $extendedTests += '38' }
        if ($IncludeBenchmark) { $extendedTests += '43' }
    }
foreach ($id in $extendedTests) {
    Write-Host "Running T$id..."
    & 'R:\msys64\ucrt64\bin\python.exe' 'R:\tests\jpeg2000_extended.py' $id --seconds $SoakSeconds
    if ($LASTEXITCODE -eq 0) { $totalPassed++ }
    else { $totalFailed++ }
}
$additionalPythonTests = @{
    'T64' = 'test_jpeg2000_low_precision_range.py'
    'T65' = 'test_jpeg2000_yuv_hint.py'
    'T66' = 'test_jpeg2000_color_precision.py'
}
foreach ($id in @('T64', 'T65', 'T66')) {
    if (-not $targeted -or $requestedIds -contains $id) {
        Write-Host "Running $id..."
        & 'R:\msys64\ucrt64\bin\python.exe' (Join-Path 'R:\tests' $additionalPythonTests[$id])
        if ($LASTEXITCODE -eq 0) { $totalPassed++ }
        else { $totalFailed++ }
    }
}
if (-not $targeted -or $requestedIds -contains 'T48') {
    Write-Host 'Running T48 CUDA format matrix...'
    & 'R:\msys64\ucrt64\bin\python.exe' 'R:\tests\test_t48_cuda_format_matrix.py'
    if ($LASTEXITCODE -eq 0) { $totalPassed++ }
    else { $totalFailed++ }
}
foreach ($bgRun in $bgRuns) {
    $bgExit = 1
    $bgOutput = @()
    try {
        $bgExit = Wait-TestExit $bgRun.Process 180
        if (Test-Path -LiteralPath $bgRun.Out) {
            $bgOutput = @(Get-Content -LiteralPath $bgRun.Out)
        }
        if ($bgExit -ne 0 -and (Test-Path -LiteralPath $bgRun.Err)) {
            $bgOutput += @(Get-Content -LiteralPath $bgRun.Err)
        }
    } catch {
        Write-Host "  $($_.Exception.Message)" -ForegroundColor Red
    } finally {
        Remove-Item -LiteralPath $bgRun.Out, $bgRun.Err -Force -ErrorAction SilentlyContinue
    }
    $bgOutput | ForEach-Object { Write-Host $_ }
    if ($bgExit -eq 0 -and ($bgOutput -match '^T\d+ SKIP:')) {
        Write-Host "  [SKIP] $($bgRun.Name)" -ForegroundColor Yellow
        $totalSkipped++
    } elseif ($bgExit -eq 0) {
        Write-Host "  [PASS] $($bgRun.Name) (parallel)" -ForegroundColor Green
        $totalPassed++
    } else {
        Write-Host "  [FAIL] $($bgRun.Name) (exit=$bgExit, parallel)" -ForegroundColor Red
        $totalFailed++
    }
}
if ($targeted -and ($totalPassed + $totalFailed + $totalSkipped) -eq 0) {
    throw "No tests matched the requested selector(s): $($requestedIds -join ', ')."
}
$suiteTimer.Stop()
$suiteSeconds = [math]::Round($suiteTimer.Elapsed.TotalSeconds, 2)
Write-Host "Final summary: $totalPassed PASSED, $totalFailed FAILED, $totalSkipped SKIPPED (${suiteSeconds}s total)." -ForegroundColor $(if ($totalFailed -eq 0) { 'Green' } else { 'Red' })
exit ([int]($totalFailed -ne 0))
