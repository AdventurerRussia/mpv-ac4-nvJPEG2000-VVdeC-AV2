param(
    [string]$ProjectRoot = ''
)

$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot -ErrorAction Stop).Path

$testsDir = Join-Path $ProjectRoot 'tests'
$runnerPath = Join-Path $ProjectRoot 'agent\run_all_tests.ps1'
$t68Path = Join-Path $ProjectRoot 'tests\test_t68_release_guards.ps1'
$geminiPath = Join-Path $ProjectRoot 'GEMINI.md'

foreach ($required in @($testsDir, $runnerPath, $t68Path, $geminiPath)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Test registry guard input is missing: $required"
    }
}

$runnerText = [IO.File]::ReadAllText($runnerPath, [Text.Encoding]::UTF8)
$t68Text = [IO.File]::ReadAllText($t68Path, [Text.Encoding]::UTF8)
$geminiText = [IO.File]::ReadAllText($geminiPath, [Text.Encoding]::UTF8)

# Standalone helper/infrastructure files in tests/ that are intentionally not
# numbered test_tNN suites inside run_all_tests.ps1.
$helperAllowlist = @(
    'test_process.ps1',
    'test_environment_guards.ps1',
    'test_msys_stage_concurrency.ps1',
    'test_msys_stage_stub.c',
    'test_nvapi_drs.c',
    'test_cuda_d3d11_faults.c',
    'test_cuda_d3d11_faults.ps1'
)

$allTestFiles = @(Get-ChildItem -LiteralPath $testsDir -File |
    Where-Object { $_.Name -match '^test_.*\.(c|ps1|py)$' } |
    Sort-Object Name)

# Extract the explicit exclusion array from run_all_tests.ps1 (C files driven by .ps1 wrappers).
$excludedC = @()
if ($runnerText -match '\$_.BaseName\s+-notin\s+@\(([^)]*)\)') {
    $excludedC = @([regex]::Matches($Matches[1], "'([^']+)'") | ForEach-Object { $_.Groups[1].Value })
}

$missingFromRunner = @()
$missingFromGemini = @()

foreach ($file in $allTestFiles) {
    $name = $file.Name
    $base = $file.BaseName
    $ext = $file.Extension

    if ($name -in $helperAllowlist) {
        continue
    }

    $inRunner = $false
    if ($name -match '^test_t\d+_') {
        if ($ext -eq '.c') {
            if ($base -notin $excludedC) {
                # Auto-discovered by run_all_tests.ps1 (test_t*.c).
                $inRunner = $true
            } elseif ($runnerText -match ("'T\d+'\s*=\s*'" + [regex]::Escape($base) + "'")) {
                # Paired with a registered .ps1 wrapper in $integrationMap.
                $inRunner = $true
            }
        } elseif ($ext -eq '.ps1') {
            $mapMatch = [regex]::Match($runnerText, ("'(T\d+)'\s*=\s*'" + [regex]::Escape($base) + "'"))
            if ($mapMatch.Success) {
                $testId = $mapMatch.Groups[1].Value
                $inDefault = $runnerText -match ("(?s)\`$integrationTests\s*=\s*@\(.*?'" + [regex]::Escape($base) + "'")
                $inTargeted = $runnerText -match ("\`$integrationMap\['" + [regex]::Escape($testId) + "'\]")
                if ($inDefault -or $inTargeted) {
                    $inRunner = $true
                }
            }
        } elseif ($ext -eq '.py') {
            if ($runnerText -match [regex]::Escape($name)) {
                $inRunner = $true
            }
        }

        if ($geminiText -notmatch [regex]::Escape($name)) {
            $missingFromGemini += $name
        }
    } else {
        # Non-numbered test_* files must be invoked by run_all_tests.ps1 or test_t68_release_guards.ps1.
        if (($runnerText -match [regex]::Escape($name)) -or ($t68Text -match [regex]::Escape($name))) {
            $inRunner = $true
        }
    }

    if (-not $inRunner) {
        $missingFromRunner += $name
    }
}

if ($missingFromRunner.Count -gt 0 -or $missingFromGemini.Count -gt 0) {
    Write-Host '=== Test registry guard FAILED ===' -ForegroundColor Red
    if ($missingFromRunner.Count -gt 0) {
        Write-Host 'New/unregistered test(s) not wired into agent/run_all_tests.ps1 (or test_t68_release_guards.ps1):' -ForegroundColor Red
        foreach ($item in $missingFromRunner) {
            Write-Host "  - $item" -ForegroundColor Yellow
        }
        Write-Host 'Action required: decide whether each test belongs in the default suite or behind an explicit -Only/-Include* switch in agent/run_all_tests.ps1.' -ForegroundColor Red
    }
    if ($missingFromGemini.Count -gt 0) {
        Write-Host 'Test(s) not documented in GEMINI.md:' -ForegroundColor Red
        foreach ($item in $missingFromGemini) {
            Write-Host "  - $item" -ForegroundColor Yellow
        }
        Write-Host 'Action required: add each new test to GEMINI.md describing whether it runs by default or with an explicit flag.' -ForegroundColor Red
    }
    exit 1
}

$checkedCount = @($allTestFiles | Where-Object { $_.Name -notin $helperAllowlist }).Count
Write-Host ("PASS: test registry guard verified {0} test file(s) across run_all_tests.ps1 and GEMINI.md." -f $checkedCount) -ForegroundColor Green
exit 0
